#!/usr/bin/env python3
"""Grab the Nexus 5 framebuffer over the dedicated ACM xfer endpoint.

Uses scripts/dev/xfer.py's framed protocol on /dev/ttyACM1
(FBINFO/FB commands, gzip streams): no shell multiplexing, no
base64, no prompt/marker matching on a spam-interleaved console.
Converts host-side to PNG (half resolution unless --full).  The
visible page is one of the saved PNGs (the others are stale buffers
the display manager flips between).

Usage: python3 scripts/dev/screen-grab.py [--outdir DIR] [--full]
       [--dev /dev/ttyACM1] [--timeout SECONDS]
"""

import argparse
import hashlib
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xfer import Xfer, XferError

try:
    import numpy as np
    from PIL import Image
except ImportError as err:  # pragma: no cover
    raise SystemExit(f"screen-grab needs numpy+Pillow: {err}")


def main():
    sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dev", default="/dev/ttyACM1",
                    help="xfer serial device (default %(default)s)")
    ap.add_argument("--outdir",
                    default=os.path.join(
                        os.environ.get(
                            "GOLDFISH_NEXUS_TESTS",
                            os.path.join(
                                os.environ.get("GOLDFISH_NEXUS_TMP", "/tmp/goldfish-nexus"),
                                "artifacts",
                                "tests")),
                        "shots"))
    ap.add_argument("--full", action="store_true",
                    help="keep native resolution instead of halving")
    ap.add_argument("--raw", action="store_true",
                    help="save raw framebuffer pages instead of PNG")
    ap.add_argument("--timeout", type=int, default=180,
                    help="per-page transfer timeout seconds")
    args = ap.parse_args()

    try:
        xf = Xfer(args.dev, timeout=args.timeout)
        xf.ping()
        info = xf.fbinfo()
    except (OSError, XferError) as err:
        raise SystemExit(
            f"cannot reach xfer endpoint on {args.dev}: {err}\n"
            "Is the device booted into goldfish-nexus dev image with ACM up? "
            "(endpoint map: shell=ttyACM0, xfer=ttyACM1, log=ttyACM2)")

    width, page_h = info["xres"], info["yres"]
    stride, pages, bpp = info["stride"], info["pages"], info["bpp"]
    print(f"fb0: {width}x{page_h * pages} stride={stride} bpp={bpp} "
          f"page_h={page_h} pages={pages}")

    os.makedirs(args.outdir, exist_ok=True)
    expected = stride * page_h
    try:
        for page in range(pages):
            t0 = time.time()
            try:
                raw = xf.fb(page)
            except XferError as err:
                print(f"page {page}: transfer failed: {err}")
                continue
            if len(raw) < expected:
                print(f"page {page}: short read {len(raw)}/{expected}")
                continue
            if args.raw:
                out = os.path.join(args.outdir, f"screen-page{page}.raw")
                open(out, "wb").write(raw[:expected])
                print(f"page {page}: {len(raw)} bytes in {time.time()-t0:.1f}s "
                      f"md5={hashlib.md5(raw).hexdigest()} -> {out}")
                continue
            arr = np.frombuffer(raw[:expected], dtype=np.uint8)
            arr = arr.reshape(page_h, stride)[:, : width * 4]
            # Mainline fbdev is XRGB8888, which is BGRX in memory
            # (first byte = blue; see bsp_nexus5.c: flush copies LVGL
            # verbatim once s_msmfb_gone).  Reorder to RGB for PNG.
            arr = arr.reshape(page_h, width, 4)[:, :, [2, 1, 0]]
            img = Image.fromarray(np.ascontiguousarray(arr), "RGB")
            if not args.full:
                img = img.resize((width // 2, page_h // 2), Image.LANCZOS)
            out = os.path.join(args.outdir, f"screen-page{page}.png")
            img.save(out)
            print(f"page {page}: {len(raw)} bytes in {time.time()-t0:.1f}s "
                  f"md5={hashlib.md5(raw).hexdigest()} -> {out}")
    finally:
        xf.close()


if __name__ == "__main__":
    main()
