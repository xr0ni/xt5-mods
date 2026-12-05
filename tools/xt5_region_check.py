"""Check candidate 16 KiB-aligned mod regions inside APP_A zero runs: all bytes zero in the stock image,
and no ADRP/ADR (inside known functions) or 64-bit pointer value from the loader, APP_A, APP_B or the
decoded lazy stream lands in [region - 32 KiB, region end).
usage (clone root): python3 xt5_region_check.py STREAM_BIN LOW:HIGH ..."""
import bisect
import csv
import sys

import numpy as np

sys.path.insert(0, '.')
from tools.bringup.locators.corpus import Corpus

CANDIDATES = [(int(a, 16), int(b, 16)) for a, b in (x.split(":") for x in sys.argv[2:])]
c = Corpus('xt5-431')
rows = list(csv.DictReader(open('firmware/x-t5/4.31/function-bounds.generated.tsv'), delimiter='\t'))
spans = sorted((int(r['entry'], 16), int(r['end'], 16)) for r in rows)
entries = [a for a, _ in spans]


def in_code(at):
    i = bisect.bisect_right(entries, at) - 1
    return i >= 0 and spans[i][0] <= at <= spans[i][1]


blobs = []
for base in [0x40000, 0x1101000] + list(range(0x1200000, 0x4E00000, 0x100000)):
    size = 0x100000 - (base & 0xFFFFF) if base & 0xFFFFF else 0x100000
    try:
        blobs.append((base, c.read(base, size), True))
    except ValueError:
        pass
blobs.append((0x4E70000, open(sys.argv[1], 'rb').read(), False))
for low, high in CANDIDATES:
    zero = c.read(low, high - low) == bytes(high - low)
    hits = []
    for base, raw, mapped in blobs:
        w = np.frombuffer(raw[:len(raw) // 4 * 4], dtype='<u4').astype(np.int64)
        pcs = base + np.arange(len(w), dtype=np.int64) * 4
        imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
        imm -= (imm & 0x100000) << 1
        adrp = (w & 0x9F000000) == 0x90000000
        pages = (pcs & ~0xFFF) + (imm << 12)
        sel = adrp & (pages >= low - 0x8000) & (pages < high)
        adr = (w & 0x9F000000) == 0x10000000
        tgt = pcs + imm
        sel2 = adr & (tgt >= low - 0x8000) & (tgt < high)
        for p in np.concatenate([pcs[sel], pcs[sel2]]):
            if not mapped or in_code(int(p)):
                hits.append(('code', int(p)))
        for shift in (0, 4):
            q = np.frombuffer(raw[shift:shift + (len(raw) - shift) // 8 * 8], dtype='<u8')
            idx = np.nonzero((q >= low - 0x8000) & (q < high))[0]
            hits += [('ptr', base + shift + int(i) * 8) for i in idx]
    code = [h for h in hits if h[0] == 'code']
    ptrs = [h for h in hits if h[0] == 'ptr']
    print(f'{low:#x}..{high:#x} ({(high - low) // 1024} KiB): zero={zero}, code refs={len(code)} '
          f'{[hex(a) for _, a in code[:4]]}, pointer values={len(ptrs)} {[hex(a) for _, a in ptrs[:4]]}')
