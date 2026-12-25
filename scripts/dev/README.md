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

## ModemManager interference (udev rule)

On enumeration ModemManager probes each new `ttyACM*` with AT commands:
it briefly holds the port (`EBUSY` on open for the first seconds) and
injects probe bytes into the stream (`xfer.py` drains stale replies via
its PING sync, but shell opens can still race the probe).  Exclude the
gadget from ModemManager by VID/PID/serial — the serial is the
`serialnumber` string set in `bare_acm_configfs`
(`components/nexus5/bare_init.c`), `0643efdc` for this device:

```udev
# /etc/udev/rules.d/99-embedded-gadget.rules
ACTION=="add", SUBSYSTEM=="usb", \
  ATTR{idVendor}=="1d6b", ATTR{idProduct}=="0104", \
  ATTR{serial}=="0643efdc", \
  ENV{ID_MM_DEVICE_IGNORE}="1"
```

Install with your unit's serial in place of `0643efdc` (copies of this
rule floating around use the placeholder `YOUR_DEVICE_SERIAL` — replace
it), then `sudo udevadm control --reload-rules` and replug the device
so the gadget re-enumerates under the new rule.
