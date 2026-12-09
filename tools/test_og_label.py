"""Re-derive the [4K]3:2 icon build from ffboot.bin and compare with FujiMod's built sizes.

Mirrors og_label.c build_icon()/take() exactly: same contour slicing, same Q16 fixed-point
transform, same size formula. Expected: 2252 B (0x8d0) shooting screen, 2236 B (0x8c0) Q tile.
"""
import struct, sys

import sys as _sys
FF = _sys.argv[1] if len(_sys.argv) > 1 else 'ffboot.bin'   # usage: test_og_label.py STOCK/ffboot.bin
ICON_TABLE = 0x0058C930
GVFF_HEAD = 0x100
PATH_WORDS = 13


def Q16(v):
    return int(v * 65536.0 + (-0.5 if v < 0 else 0.5))


def f2q(f):
    e = (f >> 23) & 0xFF
    if not e:
        return 0
    m = (f & 0x7FFFFF) | 0x800000
    sh = e - 134
    q = (m << sh) if sh >= 0 else ((m + (1 << (-sh - 1))) >> -sh if sh > -40 else 0)
    return -q if f >> 31 else q


def q2f(q):
    sign = 0
    if q < 0:
        sign, q = 0x80000000, -q
    if not q:
        return 0
    top = q.bit_length() - 1
    sh = top - 23
    m = ((q + (1 << (sh - 1))) >> sh) if sh > 0 else (q << -sh)
    if m >> 24:
        m >>= 1
        top += 1
    return sign | ((top - 16 + 127) << 23) | (m & 0x7FFFFF)


def coords_of(seg):
    return 6 if seg == 12 else (2 if seg in (2, 4) else 0)


d = open(FF, 'rb').read()
ONE = 0x10000

OG_SHOOT = [
    (0x20F, 3, 15, ONE, ONE, 0, 0),
    (0x222, 7, 8, Q16(0.70), Q16(1.0129651), Q16(32.3973633), Q16(16.3435764)),
    (0x222, 0, 1, ONE, Q16(1.0129651), Q16(21.5945313), Q16(18.6935764)),
    (0x222, 0, 1, ONE, Q16(1.0129651), Q16(21.5945313), Q16(22.6037801)),
    (0x222, 6, 7, Q16(0.70), Q16(1.0129651), Q16(57.0541992), Q16(16.3435764)),
]
OG_Q = [
    (0xAC7, 0, 15, ONE, ONE, 0, 0),
    (0xAC5, 0, 2, ONE, ONE, Q16(-3.0), Q16(3.0)),
    (0xAC5, 16, 18, ONE, ONE, Q16(-3.0), Q16(3.0)),
]

OG_Q6K = [
    (0x20B, 0, 14, ONE, ONE, 0, 0),
    (0x222, 7, 8, Q16(0.79310345), Q16(0.79310345), Q16(276.9000), Q16(551.0172)),
    (0x222, 0, 1, Q16(0.79310345), Q16(0.79310345), Q16(276.5328), Q16(552.8572)),
    (0x222, 0, 1, Q16(0.79310345), Q16(0.79310345), Q16(276.5328), Q16(555.9192)),
    (0x222, 6, 7, Q16(0.79310345), Q16(0.79310345), Q16(303.4463), Q16(551.0172)),
]

STOCK = {0x20F: (0x640, 0x38533969), 0x222: (0x9BC, 0xA75FFC7B),
         0xAC5: (0xA34, 0x89E6F1CA), 0xAC7: (0x984, 0x4BE8E89D),
         0x20B: (0x73C, 0xF5576D08)}


def gvff_of(icon):
    at = struct.unpack_from('<Q', d, ICON_TABLE + icon * 16 + 8)[0]
    assert at >> 32 == 0, 'high word'
    return at


def fnv(b):
    h = 0x811C9DC5
    for x in b:
        h = ((h ^ x) * 0x01000193) & 0xFFFFFFFF
    return h


print('stock icon check (FNV over his sizes):')
ok = True
for icon, (size, want) in STOCK.items():
    at = gvff_of(icon)
    got = fnv(d[at:at + size])
    print('  0x%03x at 0x%06x size 0x%03x  fnv 0x%08x  %s' % (icon, at, size, got, 'OK' if got == want else 'MISMATCH'))
    ok &= got == want
print()


def parse(icon):
    at = gvff_of(icon)
    n = struct.unpack_from('<I', d, at + GVFF_HEAD + 11 * 4)[0]
    s = at + GVFF_HEAD + PATH_WORDS * 4
    segs = d[s:s + n]
    cbase = s + n + (4 - n % 4)
    return at, segs, cbase


def take(t, write=False):
    icon, frm, to, sx, sy, tx, ty = t
    at, segs, cbase = parse(icon)
    contour = -1
    out_segs, out_coords = [], []
    ci = 0
    for seg in segs:
        k = coords_of(seg)
        if seg == 2:
            contour += 1
        vals = list(struct.unpack_from('<%dI' % k, d, cbase + ci * 4)) if k else []
        if frm <= contour < to:
            out_segs.append(seg)
            for j, v in enumerate(vals):
                if sx != ONE or sy != ONE or tx or ty:
                    y = j & 1
                    v = q2f(((f2q(v) * (sy if y else sx)) >> 16) + (ty if y else tx))
                out_coords.append(v)
        ci += k
    return out_segs, out_coords


def build(takes):
    nseg = ncoord = 0
    for t in takes:
        s, c = take(t)
        nseg += len(s)
        ncoord += len(c)
    pad = 4 - nseg % 4
    size = GVFF_HEAD + PATH_WORDS * 4 + nseg + pad + ncoord * 4
    return size, nseg, ncoord


for name, takes, want in (('shoot', OG_SHOOT, 2252), ('q', OG_Q, 2236), ('62k', OG_Q6K, 3112)):
    size, nseg, ncoord = build(takes)
    print('%s: %d B (0x%x), %d segments, %d coords  -> %s' %
          (name, size, size, nseg, ncoord, 'MATCH' if size == want else 'MISMATCH (want 0x%x)' % want))

print()
print('overall:', 'PASS' if ok else 'FAIL')
sys.exit(0 if ok else 1)
