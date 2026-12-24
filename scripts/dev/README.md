# scripts/dev — Nexus 5 device development helpers

Tracked helpers borrowed from kern-nexus and adapted for goldfish-nexus
(`GOLDFISH_NEXUS_*` build roots and image names).  They drive the serial
console(s) exposed by the bare dev image:

| script | purpose |
|---|---|
| `uart_exec.py` | Run busybox commands over a serial shell (`uart_exec.py DEV CMD...`; `DEV` is `/dev/ttyUSB0` UART or `/dev/ttyACM0` ACM). Resyncs native shell -> busybox `sh`, prints `[rc=N]`. |
| `uart_capture.py` | Capture the UART console (`/dev/ttyUSB0`) for N seconds to a log file. |
| `serial-cmd.py` | Send one-shot commands to the native UART shell (115200 8N1). |
| `screen-grab.py` | Grab `/dev/fb0` pages over serial (UART or ACM) to PNG (`--full`, `--raw`, `--dev`, `--outdir`). Prefer UART `/dev/ttyUSB0`; ACM can wedge busybox sh after an interrupted grab. |
| `reboot-fastboot.sh` | Clear the armed RAM-wipe marker via the dev shell, reboot, and return the device to fastboot (adb fallback when Android boots). |
| `deploy.sh` | `fastboot`: RAM-boot a built dev image; `recovery`: flash a release image to the recovery partition (asks). Never flashes `boot`. |
| `ymodem-transfer.py` | YMODEM-1K send/recv over UART/ACM (device busybox `rx`/`sx` applets). |

The bare dev image exposes UART on `/dev/ttyUSB0` (ttyMSM0) and an ACM
gadget on `/dev/ttyACM0` (ttyGS0).  `screen-grab.py` defaults to the UART
because it is more reliable; for large framebuffer grabs the custom
`grab_fb.py`-style host-side zlib/base64 reader over ACM is faster.
