# scripts/dev — Nexus 5 device development helpers

Tracked helpers borrowed from kern-nexus and adapted for goldfish-nexus
(`GOLDFISH_NEXUS_*` build roots and image names).  The dev image exposes
dedicated serial endpoints instead of multiplexing everything over one
shell tty (multiplexed shell+transfer over ACM/UART wedged reliably):

| endpoint | role |
|---|---|
| UART `/dev/ttyUSB0` + ACM0 `/dev/ttyACM0` | native bare-sh shell (busybox `sh` inside) |
| ACM1 `/dev/ttyACM1` | transfer: `xfer.py` line protocol (PING/FBINFO/FB/GET/PUT/PUTGZ, gzip streams) |
| ACM2 `/dev/ttyACM2` | kernel log mirror (`/dev/kmsg`) |

Helpers:

| script | purpose |
|---|---|
| `uart_exec.py` | Run busybox commands over a serial shell (`uart_exec.py DEV CMD...`; `DEV` is `/dev/ttyUSB0` UART or `/dev/ttyACM0` ACM). Resyncs native shell -> busybox `sh`, prints `[rc=N]`. |
| `uart_capture.py` | Capture the UART console (`/dev/ttyUSB0`) for N seconds to a log file. |
| `serial-cmd.py` | Send one-shot commands to the native UART shell (115200 8N1). |
| `screen-grab.py` | Grab `/dev/fb0` pages over the xfer endpoint (`--full`, `--raw`, `--dev`, `--outdir`) to PNG. |
| `xfer.py` | Transfer client for the xfer endpoint: `ping`, `fbinfo`, `fb <page> <out>`, `get`, `put [--gz]`. |
| `acm-log.py` | Capture the kernel log mirror from ACM2 (`SECONDS`, `--out`). |
| `reboot-fastboot.sh` | Clear the armed RAM-wipe marker via the dev shell, reboot, and return the device to fastboot (adb fallback when Android boots). |
| `deploy.sh` | `fastboot`: RAM-boot a built dev image; `recovery`: flash a release image to the recovery partition (asks). Never flashes `boot`. |
| `ymodem-transfer.py` | YMODEM-1K send/recv over UART/ACM (device busybox `rx`/`sx` applets). |

The bare dev image exposes UART on `/dev/ttyUSB0` (ttyMSM0) and a
three-function ACM gadget (`ttyGS0` shell, `ttyGS1` xfer, `ttyGS2` log;
host usually enumerates them as `ttyACM0/1/2`).  Bulk transfers never go
through the shell tty anymore; `ymodem-transfer.py` remains as the UART
fallback.

## Driving the UI on the device

The dev image (not release) has a command FIFO consumed by the app's LVGL loop:
write one command line to `/tmp/goldfish/ui_cmd` from the busybox shell, then
read results from `/tmp/goldfish/ui_out` (written by `screen`/`scanstats`).
This is how hardware UI tests and screenshots are driven without touching the
panel.  Example with `/dev/ttyUSB0` (or `/dev/ttyACM0`):

```sh
echo "screen" > /tmp/goldfish/ui_cmd
sleep 0.2; cat /tmp/goldfish/ui_out          # screen=0 saver=0
echo "goto 57" > /tmp/goldfish/ui_cmd        # About screen
echo "scroll 600" > /tmp/goldfish/ui_cmd
```

Command hooks in `components/goldfish/main_goldfish.cpp`:

| command | action |
|---|---|
| `screen` | report current screen id / saver state to `ui_out` |
| `goto N` | switch to `UiScreen` enum value N |
| `short` / `long` | power-button short/long press (`ui_power_button_*`) |
| `confirm 0\|1` | answer the current modal confirm |
| `nextout` | advance output flow (e.g. signed QR next part) |
| `sign` | perform the slide-to-sign action |
| `sk_hub_begin` | go to SeedKeeper maintenance hub |
| `sk_hub_identify` / `sk_hub_info` / `sk_hub_list` | start the corresponding SeedKeeper action |
| `sk_hub_setup` / `sk_hub_change_pin` / `sk_hub_reset` | start SeedKeeper setup / Change PIN / Factory reset (confirmations via `confirm 1`) |
| `sk_begin_new` / `sk_begin_load` / `sk_begin_save` | start SeedKeeper new/load/save flow |
| `pin 123456` | type a numeric PIN into the PIN screen and press OK (digit hook only; use touch/keyboard for letters) |
| `sk_send_pin` | press **Send PIN** on the SeedKeeper Check card screen |
| `sk_cancel` | press Cancel on the SeedKeeper busy screen |
| `label TEXT` / `label default` | enter a SeedKeeper save label |
| `backup_options`, `backup_loaded`, `seed_entry M [W]` | open backup/seed-entry helpers |
| `screensaver 0\|1`, `scanstats`, `preview MS`, `scroll DY` | dev diagnostics |

SeedKeeper device flow example (with a real card on the phone's NFC antenna):

```sh
echo "sk_hub_identify" > /tmp/goldfish/ui_cmd; sleep 4   # Card fingerprint screen
echo "sk_hub_begin" > /tmp/goldfish/ui_cmd; sleep 1
echo "sk_hub_info" > /tmp/goldfish/ui_cmd; sleep 1
echo "pin 123456" > /tmp/goldfish/ui_cmd; sleep 3        # Check card screen on first use
echo "sk_send_pin" > /tmp/goldfish/ui_cmd; sleep 2       # Card info screen
echo "sk_hub_begin" > /tmp/goldfish/ui_cmd; sleep 1
echo "sk_hub_list" > /tmp/goldfish/ui_cmd; sleep 1
echo "pin 123456" > /tmp/goldfish/ui_cmd; sleep 3        # Secrets list
```

Grab the visible framebuffer page as PNG over ACM1 (BGRX converted to RGB):

```sh
python3 scripts/dev/screen-grab.py --outdir /tmp/gf-shot --dev /dev/ttyACM1
tesseract /tmp/gf-shot/screen-page0.png stdout   # optional OCR of labels
```

The `/tmp/goldfish/ui_out` file is overwritten by each `screen` command, so
send `screen` before reading it.  Do not delete secrets on a real card unless
they are disposable; return the device to fastboot with
`bash scripts/dev/reboot-fastboot.sh /dev/ttyACM0` when done.

## ModemManager interference (udev rule)

On enumeration ModemManager probes each new `ttyACM*` with AT commands:
it briefly holds the port (`EBUSY` on open for the first seconds) and
injects probe bytes into the stream (`xfer.py` drains stale replies via
its PING sync, but shell opens can still race the probe).  Exclude the
gadget from ModemManager by VID/PID — `1d6b:0104` is the gadget ID set
in `bare_acm_configfs` (`components/nexus5/bare_init.c`); the rule
intentionally has no `ATTR{serial}` match, i.e. it covers any
`1d6b:0104` gadget on the host (add a serial match if other gadgets
with this ID ever show up):

```udev
# /etc/udev/rules.d/99-embedded-gadget.rules
ACTION=="add", SUBSYSTEM=="usb", \
  ATTR{idVendor}=="1d6b", ATTR{idProduct}=="0104", \
  ENV{ID_MM_DEVICE_IGNORE}="1"
```

Then `sudo udevadm control --reload-rules` and replug the device so
the gadget re-enumerates under the new rule.
