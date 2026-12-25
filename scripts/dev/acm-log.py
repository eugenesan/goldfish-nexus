#!/usr/bin/env python3
"""Capture the kernel log from the dedicated ACM log endpoint.

The dev image mirrors /dev/kmsg to /dev/ttyGS2 (host: ttyACM2), so
logs are available even without the UART adapter.  Endpoint map:
ttyACM0 = shell, ttyACM1 = xfer, ttyACM2 = this log stream.

Usage: acm-log.py [SECONDS] [--dev /dev/ttyACM2] [--out FILE]
SECONDS=0 means until interrupted (default 30).
"""

import argparse
import os
import select
import sys
import time
import tty


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("seconds", nargs="?", type=float, default=30)
    ap.add_argument("--dev", default="/dev/ttyACM2")
    ap.add_argument("--out", help="write to file instead of stdout")
    args = ap.parse_args()

    try:
        fd = os.open(args.dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    except OSError as err:
        raise SystemExit(f"cannot open {args.dev}: {err}")
    tty.setraw(fd)
    out = open(args.out, "wb") if args.out else sys.stdout.buffer
    deadline = time.time() + args.seconds if args.seconds > 0 else None
    try:
        while deadline is None or time.time() < deadline:
            r, _, _ = select.select([fd], [], [], 0.5)
            if not r:
                continue
            try:
                data = os.read(fd, 65536)
            except OSError:
                break
            if not data:
                break
            out.write(data)
            out.flush()
    except KeyboardInterrupt:
        pass
    finally:
        os.close(fd)
        if args.out:
            out.close()
        print(f"acm-log: done -> {args.out or 'stdout'}", file=sys.stderr)


if __name__ == "__main__":
    main()
