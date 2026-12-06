#!/usr/bin/env python3
"""Decode FUJIMOD/HANG.BIN, the camera state the mods save to the card when the camera looks frozen
(mod/xt5-setup-category/hangdump.c, docs/HANG_TRACE.md).

  python tools/trace/fmhang.py /Volumes/64GB/FUJIMOD/HANG.BIN
  python tools/trace/fmhang.py HANG.BIN --stacks ui,reccont     # stacks of these tasks only
  python tools/trace/fmhang.py HANG.BIN --stacks all

Prints the trace report (as read_trace.py), the stock UI words, the card slots, every ThreadX task with its
state, and for the tasks asked for, the return addresses on the stack (named from firmware symbols.tsv).
Idle tasks show their message loop (fuji_receive). Careful: a stack also holds STALE return addresses from
earlier, deeper calls, so a long list does not by itself mean a task is blocked inside a call (camera run 10:
the `ui` task looked blocked in set_osd_screen but was idle at the top of its event loop 0x29777f0; several
symbols.tsv names in that area are wrong). Trust the innermost one or two frames. Return addresses are checked
against the firmware image when it is found (--image).
"""
import argparse
import bisect
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fmtrace

REPO = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')
SYMBOLS = os.path.join(REPO, 'firmware', 'xt5-431', 'symbols.tsv')
IMAGE = os.path.join(REPO, '..', 'xt5-sd-mod-pipeline', 'ffboot.bin')
REGION = struct.Struct('<QII')
HEADER = struct.Struct('<8sIIQQQ')
TAGS = {0: 'header', 1: 'trace', 2: 'memory', 3: 'thread', 4: 'name', 5: 'stack'}
TX_CREATED_PTR, TX_CREATED_COUNT, BOX_TABLE, MEDIA_TABLE = 0x5f338, 0x5f348, 0x630b0, 0x2528000
STATES = {0: 'READY', 1: 'DONE', 2: 'TERM', 3: 'SUSP', 4: 'SLEEP', 5: 'QUEUE', 6: 'SEMA', 7: 'EVENT',
          8: 'BLOCK', 9: 'BYTE', 10: 'IO', 13: 'MUTEX'}
DEFAULT_STACKS = ('ui', 'uiSYST', 'reccont', 'recbmedia', 'rmbMedia', 'rmbDisp', 'wtcache1', 'filecont1',
                  'syscont', 'playcont', 'graphic', 'lcdevf')


class Dump:
    """The regions of a hang dump as a sparse memory: read(address, n) from whichever region holds it."""

    def __init__(self, blob):
        self.regions, self.header, at = [], None, 0
        while at + REGION.size <= len(blob):
            address, length, tag = REGION.unpack_from(blob, at)
            data = blob[at + REGION.size:at + REGION.size + length]
            at += REGION.size + length
            if tag == 0:
                self.header = HEADER.unpack_from(data)
            else:
                self.regions.append((address, data, tag))
        self.truncated = at != len(blob)
        if not self.header or not self.header[0].startswith(b'FMHANG'):
            raise SystemExit('not a hang dump (no FMHANG header)')

    def read(self, address, n):
        for base, data, _ in self.regions:
            if base <= address and address + n <= base + len(data):
                return data[address - base:address - base + n]
        return None

    def u64(self, a):
        b = self.read(a, 8)
        return struct.unpack('<Q', b)[0] if b else None

    def u32(self, a):
        b = self.read(a, 4)
        return struct.unpack('<I', b)[0] if b else None

    def threads(self):
        head, count = self.u64(TX_CREATED_PTR), self.u32(TX_CREATED_COUNT) or 0
        out, t = [], head
        for _ in range(min(count, 300)):
            b = self.read(t, 0x158) if t else None
            if not b:
                break
            name_at = struct.unpack_from('<Q', b, 64)[0]
            raw = self.read(name_at, 24) or b'?'
            out.append({'address': t, 'name': raw.split(b'\0')[0].decode('latin1').strip(),
                        'sp': struct.unpack_from('<Q', b, 8)[0], 'end': struct.unpack_from('<Q', b, 24)[0],
                        'priority': struct.unpack_from('<I', b, 72)[0], 'state': struct.unpack_from('<I', b, 76)[0]})
            t = struct.unpack_from('<Q', b, 240)[0]
            if t == head:
                break
        return out


class Symbols:
    def __init__(self, path, image):
        self.syms = []
        if os.path.exists(path):
            for line in open(path):
                p = line.split('\t')
                try:
                    self.syms.append((int(p[0], 16), p[2]))
                except (ValueError, IndexError):
                    pass
        self.syms.sort()
        self.keys = [a for a, _ in self.syms]
        self.image = open(image, 'rb').read() if image and os.path.exists(image) else None

    def name(self, a):
        i = bisect.bisect_right(self.keys, a) - 1
        return f'{self.syms[i][1]}+{a - self.syms[i][0]:#x}' if i >= 0 and a - self.syms[i][0] < 0x4000 else ''

    def is_return(self, a):
        """A code address whose previous word is a BL or BLR (needs the image; without it, a range check)."""
        if not 0x40000 <= a < 0x6000000 or a & 3:
            return False
        if self.image is None:
            return True
        w = struct.unpack_from('<I', self.image, a - 4)[0]
        return w >> 26 == 0x25 or (w & 0xfffffc1f) == 0xd63f0000


def report(dump, symbols, stacks, out=print, trace=True):
    magic, version, reason, ticks, hz, trace_at = dump.header
    why = {1: 'a stock screen change pending over 15 s', 2: 'BACK pressed 5 times'}.get(reason, f'reason {reason}')
    out(f'HANG.BIN v{version}: saved because of {why}; {len(dump.regions)} regions'
        + (' (TRUNCATED)' if dump.truncated else ''))
    if trace and dump.read(trace_at, fmtrace.HEADER.size):
        full = next((d for a, d, t in dump.regions if t == 1), None)
        h, rows = fmtrace.parse(full)
        fmtrace.report(h, rows)
    ui = dump.read(0x25f4f00, 0x40)
    if ui:
        mode, prev, pending = (struct.unpack_from('<I', ui, o)[0] for o in (0x18, 0x1c, 0x24))
        line = f'\nstock UI: ui_mode {mode} (3 REC, 4 PLAY), previous {prev}, pending request {pending} (0 none)'
        target = dump.u32(0x25f4f2c)
        if target is not None:
            line += f', target {target}'
        flag = dump.u32(0x378046c)
        if flag is not None:
            line += f'; commit flag 0x378046c = {flag}'
        out(line)
        code = dump.u32(0x25e3760)
        if code is not None:
            out(f'last ui message {code:#x}')
        # docs/research-freeze-and-effect-timing.md: a screen change commits only on the ui's own 0xa005,
        # handled as machine 0's default event (75) in the state the machine is in.
        m0, ev0, defer, post = dump.read(0x3ae1988, 2), dump.read(0x3b3e808, 2), dump.read(0x25e8fb4, 1), dump.u32(0x2602ae8)
        if m0 and ev0 and defer and post is not None:
            out(f'ui machine 0: state {struct.unpack("<H", m0)[0]}, last event {struct.unpack("<H", ev0)[0]}; '
                f'defer-mode byte {defer[0]}; last 0xa005 post status {post:#x} (0 ok)')
    media = dump.read(MEDIA_TABLE, 0xd0)
    if media:
        for s in range(2):
            r = media[s * 0x68:(s + 1) * 0x68]
            state, letter, sectors = (struct.unpack_from('<I', r, 0x48)[0], struct.unpack_from('<I', r, 0x4c)[0],
                                      struct.unpack_from('<I', r, 0x60)[0])
            size = f'{sectors * 512 / 1e9:.1f} GB' if sectors else 'no size'
            out(f'card slot {s + 1}: drive {chr(letter) if 0x41 <= letter <= 0x5a else "?"} state {state} ({size})')
    threads = dump.threads()
    out(f'\n{len(threads)} tasks (state: ThreadX; most firmware waits show as SUSP):')
    for t in threads:
        out(f'  {t["address"]:#010x} {t["name"]:<12} prio {t["priority"]:3} {STATES.get(t["state"], t["state"])}')
    want = None if stacks == 'all' else set(stacks.split(','))
    out('\nStacks (return addresses, innermost first):')
    for t in threads:
        if want is not None and t['name'] not in want:
            continue
        data = next((d for a, d, tag in dump.regions if tag == 5 and a == t['sp']), None)
        if not data:
            continue
        rets = []
        for o in range(0, len(data) - 7, 8):
            v = struct.unpack_from('<Q', data, o)[0]
            if symbols.is_return(v):
                rets.append(f'{v:#x} {symbols.name(v)}')
        stale = ' -- READY/running when the dump was made (ui runs our input hook): this stack is from its last switch, not now' \
            if t['state'] == 0 else ''
        out(f'== {t["name"]} (sp {t["sp"]:#x}, {len(rets)} return addresses){stale}')
        for r in rets[:14]:
            out('    ' + r)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('file')
    ap.add_argument('--stacks', default=','.join(DEFAULT_STACKS), help="task names, comma separated, or 'all'")
    ap.add_argument('--symbols', default=SYMBOLS)
    ap.add_argument('--image', default=IMAGE, help='stock ffboot.bin (checks return addresses)')
    args = ap.parse_args()
    report(Dump(open(args.file, 'rb').read()), Symbols(args.symbols, args.image), args.stacks)


if __name__ == '__main__':
    main()
