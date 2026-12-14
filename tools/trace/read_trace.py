#!/usr/bin/env python3
"""Read the XMOD hang trace off a running (or frozen) X-T5 over USB, and decode it.

The mods keep a ring of timestamped events in RAM (mod/xt5-setup-category/trace.h). After a freeze, plug
the USB cable in and run this: it reads the ring with the camera's FF80 ReadMemory command and prints the
events, how long ago the display and the keys last showed signs of life, and the steps that began but
never ended (where a task is stuck).

  python tools/trace/read_trace.py                       # camera over USB, symbols from the default build
  python tools/trace/read_trace.py --save trace.bin      # also keep the raw bytes
  python tools/trace/read_trace.py --dump trace.bin      # decode saved bytes, no camera

Setup (once per card): put a file named USBDEBUG.TXT (any content, e.g. "1") in the card's FUJIMOD folder.
On the shooting screen the mods then set byte 0xf7 of the live config block, which turns on the stock
debug memory read (x70view research/xt5-431/ff80-f7-live-read.md). It is a RAM write, cleared at power-off;
nothing is saved to flash. While it is on, the camera shows up on USB as 04cb:ff80 instead of its normal
identity. Turn Auto Power Off off, or the camera may sleep mid-read.

Read-only: only ReadMemory (function 2) is sent. Needs `pip install pyusb libusb-package`.
The symbol file must be from the build that is on the card (the magic and version are checked).
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fmtrace

REPO = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
DEFAULT_SYM = os.path.join(REPO, 'build', 'mod-sd', 'xt5-setup-category', 'mods.sym.txt')
VID, PID = 0x04CB, 0xFF80
CHUNK = 240                 # the X-T5 answers at most 248 data bytes per ReadMemory (camera, 2026-12-05)


def symbol(path, name):
    for line in open(path):
        parts = line.split()
        if len(parts) == 4 and parts[3] == name:
            return int(parts[0], 16), int(parts[1], 16)
    raise SystemExit(f'{name} not in {path}: build the mods with the trace (tools/build.sh) first')


class FF80:
    """The FF80 diagnostic protocol, ReadMemory only. Each command is a 12-byte envelope sent as a vendor
    control transfer (kind, big-endian size at 6, big-endian session at 10), then its payload on the bulk
    endpoints."""

    def __init__(self):
        try:
            import usb.core
            import usb.util
            import libusb_package
        except ImportError:
            raise SystemExit('needs pyusb and libusb-package: pip install pyusb libusb-package')
        self.usb = usb
        dev = usb.core.find(idVendor=VID, idProduct=PID, backend=libusb_package.get_libusb1_backend())
        if dev is None:
            raise SystemExit('camera not found as 04cb:ff80. Check: USBDEBUG.TXT in the card\'s FUJIMOD folder, '
                             'the camera booted with the mods and showed the shooting screen once, USB cable in.')
        try:
            dev.set_configuration()
        except usb.core.USBError:
            pass                                  # already configured
        intf = next(i for i in dev.get_active_configuration() if i.bInterfaceClass == 0xFF)
        out = usb.util.ENDPOINT_OUT
        self.ep_out = next(e for e in intf if usb.util.endpoint_direction(e.bEndpointAddress) == out)
        self.ep_in = next(e for e in intf if usb.util.endpoint_direction(e.bEndpointAddress) != out)
        self.dev = dev
        self._envelope(0xC0, 8, 0)                # OPEN
        self.session = int.from_bytes(self._bulk_in(8)[0:2], 'little')

    def _envelope(self, kind, size, session):
        e = bytearray(12)
        e[0] = kind
        struct.pack_into('>I', e, 6, size)
        struct.pack_into('>H', e, 10, session)
        self.dev.ctrl_transfer(0x43, 0, 0, 0, bytes(e))

    def _bulk_in(self, n, timeout=3000):
        return bytes(self.dev.read(self.ep_in.bEndpointAddress, n, timeout=timeout))

    def read(self, address, length):
        data = b''
        while len(data) < length:
            n = min(CHUNK, length - len(data))
            req = bytearray(36)
            struct.pack_into('<I', req, 0, 0x200001)        # ReadMemory
            struct.pack_into('<I', req, 16, 2)              # function 2: read
            struct.pack_into('<I', req, 28, address + len(data))
            struct.pack_into('<I', req, 32, n)
            self._envelope(0xD0, 36, self.session)          # WriteCommand
            self.ep_out.write(bytes(req))
            self._envelope(0xD1, 36 + n, self.session)      # ReadCommand
            reply = self._bulk_in(36 + n)
            if len(reply) <= 36:                            # a short reply is fine: ask again from where it ended
                raise SystemExit(f'no data at {address + len(data):#x}: {len(reply)} of {36 + n} bytes')
            data += reply[36:36 + n]
        return data

    def close(self):
        try:
            self._envelope(0xC4, 2, self.session)
            self._bulk_in(2, timeout=1000)
        except self.usb.core.USBError:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sym', default=DEFAULT_SYM, help='mods.sym.txt of the build on the card')
    ap.add_argument('--dump', help='decode these saved bytes instead of reading the camera')
    ap.add_argument('--save', help='write the raw bytes read from the camera here')
    args = ap.parse_args()

    if args.dump:
        blob = open(args.dump, 'rb').read()
    else:
        address, size = symbol(args.sym, 'fm_trace_log')
        cam = FF80()
        try:
            head = cam.read(address, fmtrace.HEADER.size)
            if head[:8] != fmtrace.MAGIC:
                raise SystemExit(f'no trace at {address:#x} (read {head[:8]!r}): is {args.sym} from the build on the card?')
            blob = head + cam.read(address + fmtrace.HEADER.size, size - fmtrace.HEADER.size)
        finally:
            cam.close()
        if args.save:
            open(args.save, 'wb').write(blob)
            print(f'saved {len(blob)} bytes to {args.save}')
    h, rows = fmtrace.parse(blob)
    fmtrace.report(h, rows)


if __name__ == '__main__':
    main()
