#!/usr/bin/env python3
"""File/framebuffer transfer over the dedicated ACM xfer endpoint.

Protocol (line commands on /dev/ttyGS1, host sees it as a ttyACM*):
  PING                -> "PONG goldfish-xfer-1"
  FBINFO              -> "OK <xres> <yres> <stride> <pages> <bpp>"
  FB <page>           -> "OKGZ <n>" + gzip(framebuffer page)
  GET <path>          -> "OKGZ <n>" + gzip(file)
  PUT <path> <n>      -> <n> raw bytes, then "OK"
  PUTGZ <path> <n>    -> <n> gzip bytes, then "OK"
Errors reply "ERR <detail>".  The endpoint is a raw tty: no prompts,
no echo, no kernel spam, so transfers are just length-prefixed byte
streams.  Endpoint map (gadget order): ttyACM0/ttyGS0 = shell,
ttyACM1/ttyGS1 = this transfer endpoint, ttyACM2/ttyGS2 = kmsg log.

Usage:
  xfer.py [--dev /dev/ttyACM1] ping
  xfer.py [--dev /dev/ttyACM1] fbinfo
  xfer.py [--dev /dev/ttyACM1] fb <page> <out.raw>
  xfer.py [--dev /dev/ttyACM1] get <remote> <local>
  xfer.py [--dev /dev/ttyACM1] put <local> <remote> [--gz]
"""

import argparse
import gzip
import hashlib
import os
import select
import sys
import time
import tty

PROTOCOL = "goldfish-xfer-1"


class XferError(RuntimeError):
    pass


class Xfer:
    def __init__(self, dev, timeout=180):
        self.dev = dev
        self.timeout = timeout
        self.fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd)
        self.buf = bytearray()
        self._synced = False

    def close(self):
        os.close(self.fd)

    def _fill(self, deadline):
        remain = deadline - time.time()
        if remain <= 0:
            raise XferError(f"timeout waiting for data from {self.dev}")
        r, _, _ = select.select([self.fd], [], [], remain)
        if not r:
            raise XferError(f"timeout waiting for data from {self.dev}")
        try:
            data = os.read(self.fd, 262144)
        except BlockingIOError:
            return
        if not data:
            raise XferError(f"{self.dev}: EOF (endpoint closed?)")
        self.buf += data

    def readline(self, timeout=None):
        deadline = time.time() + (timeout or self.timeout)
        while True:
            i = self.buf.find(b"\n")
            if i >= 0:
                line = bytes(self.buf[:i]).rstrip(b"\r")
                del self.buf[: i + 1]
                return line.decode("utf-8", "replace")
            self._fill(deadline)

    def read_exact(self, n, timeout=None):
        deadline = time.time() + (timeout or self.timeout)
        while len(self.buf) < n:
            self._fill(deadline)
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def write_all(self, data):
        view = memoryview(data)
        while view:
            try:
                n = os.write(self.fd, view)
            except BlockingIOError:
                select.select([], [self.fd], [], self.timeout)
                continue
            view = view[n:]

    def command(self, line):
        self.write_all(line.encode() + b"\n")
        return self.readline()

    def _sync(self):
        # Drain any stale replies (e.g. ERR answers to ModemManager
        # probe bytes that arrived before we opened the port) until
        # our PING is answered, which also identifies the endpoint.
        if self._synced:
            return "PONG " + PROTOCOL
        self.write_all(b"PING\n")
        deadline = time.time() + min(self.timeout, 30)
        got = []
        while time.time() < deadline:
            try:
                line = self.readline(timeout=3)
            except XferError:
                continue
            got.append(line)
            if line.startswith(f"PONG {PROTOCOL}"):
                self._synced = True
                return line
        raise XferError(
            f"{self.dev}: no PONG {PROTOCOL} (got {got[:3]!r}); "
            "is this the xfer endpoint? (shell=ACM0, xfer=ACM1, log=ACM2)")

    def ping(self):
        return self._sync()

    def fbinfo(self):
        self._sync()
        reply = self.command("FBINFO")
        parts = reply.split()
        if len(parts) != 6 or parts[0] != "OK":
            raise XferError(f"FBINFO failed: {reply!r}")
        xres, yres, stride, pages, bpp = (int(p) for p in parts[1:])
        return {"xres": xres, "yres": yres, "stride": stride,
                "pages": pages, "bpp": bpp}

    def _okgz(self, reply):
        parts = reply.split()
        if len(parts) != 2 or parts[0] != "OKGZ":
            raise XferError(f"transfer refused: {reply!r}")
        return int(parts[1])

    def fb(self, page):
        self._sync()
        reply = self.command(f"FB {page}")
        n = self._okgz(reply)
        return gzip.decompress(self.read_exact(n))

    def get(self, path):
        self._sync()
        reply = self.command(f"GET {path}")
        n = self._okgz(reply)
        return gzip.decompress(self.read_exact(n))

    def put(self, path, data, gz=False):
        self._sync()
        payload = gzip.compress(data, 9) if gz else data
        verb = "PUTGZ" if gz else "PUT"
        self.write_all(f"{verb} {path} {len(payload)}\n".encode())
        self.write_all(payload)
        reply = self.readline()
        if reply != "OK":
            raise XferError(f"put {path} failed: {reply!r}")
        return len(payload)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dev", default="/dev/ttyACM1",
                    help="xfer serial device (default %(default)s)")
    ap.add_argument("--timeout", type=int, default=180)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    sub.add_parser("fbinfo")
    p = sub.add_parser("fb")
    p.add_argument("page", type=int)
    p.add_argument("out")
    p = sub.add_parser("get")
    p.add_argument("remote")
    p.add_argument("local")
    p = sub.add_parser("put")
    p.add_argument("local")
    p.add_argument("remote")
    p.add_argument("--gz", action="store_true", help="gzip the payload")
    args = ap.parse_args()

    try:
        xf = Xfer(args.dev, timeout=args.timeout)
    except OSError as err:
        raise SystemExit(
            f"cannot open {args.dev}: {err}\n"
            "Is the device booted into goldfish-nexus dev image with ACM up?")
    try:
        if args.cmd == "ping":
            print(xf.ping())
        elif args.cmd == "fbinfo":
            print(xf.fbinfo())
        elif args.cmd == "fb":
            data = xf.fb(args.page)
            open(args.out, "wb").write(data)
            print(f"page {args.page}: {len(data)} bytes "
                  f"md5={hashlib.md5(data).hexdigest()} -> {args.out}")
        elif args.cmd == "get":
            data = xf.get(args.remote)
            open(args.local, "wb").write(data)
            print(f"{args.remote}: {len(data)} bytes "
                  f"md5={hashlib.md5(data).hexdigest()} -> {args.local}")
        elif args.cmd == "put":
            data = open(args.local, "rb").read()
            sent = xf.put(args.remote, data, gz=args.gz)
            print(f"{args.local}: {len(data)} bytes ({sent} sent) -> {args.remote}")
    except XferError as err:
        raise SystemExit(f"xfer: {err}")
    finally:
        xf.close()


if __name__ == "__main__":
    main()
