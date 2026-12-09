#!/usr/bin/env python3
"""LUT FILM files for the X-T5's own colour pipeline (mod/xt5-setup-category/lutfilm.c).

The LUT row (lut.c) grades the finished JPEG in software. LUT FILM instead puts the LUT into the camera's
hardware 3D colour table, the one NOSTALGIC NEG uses: with LUT FILM on and NOSTALGIC NEG picked as the film
simulation, the look is in live view, the JPEG and in-camera RAW conversion, at no cost per shot. Method:
sawdsawd's X-T5 4.31 research (x70view research/xt5-431/film-lut, film_lut module), camera-proven there.

With a LUT film on, the camera develops NOSTALGIC NEG's slot neutrally (its colour selectors point at a zero
key) through the three tone curves 27/28/29, which then hold a log encoding E(x) = log2(1 + 128x) / log2(129)
of camera linear. Table 2 receives that. At each of its 17^3 nodes t (Adobe RGB working space, 12-bit):

    x   = E^-1(t)                                       camera linear, Adobe RGB primaries
    lin = clip(M(Adobe -> BT.709) x, 0) * 0.18 / x_grey  metered grey at 18%
    y   = BT.709 OETF(lin)                              plain Rec.709: FILM0.BIN, the REC.709 choice
    y   = LUT(y)                                        the .cube, as made for Rec.709/sRGB images
    out = Adobe RGB encode(M(sRGB -> Adobe) sRGB decode(y))  undoes the camera's output step

x_grey = 0.16865: the camera-linear input that stock PROVIA (curve 1) renders as sRGB 118 (middle grey).

File FUJIMOD/LUTS/FILM<n>.BIN (little endian), 46,912 bytes:
    0    "XFLM", u32 version 1, u32 sum, u32 table bytes (0xb640)
    16   the three 76-byte tone records 27, 28, 29 (u32 id, u8 exponents[10], u16 points[31])
    244  12 zero bytes
    256  table: 18^3 quads of u16 [b][g][r] (R fastest) {R, G, B, 0}; the 18th plane and the pad are 0
    sum = 32-bit sum of the u32 words from offset 16 to the end.

    python tools/lut/film.py /Volumes/CARD            FILM0.BIN, and FILM<n>.BIN for each LUT<n>.BIN that has
                                                      none yet (--force: all; a .cube gives a closer FILM file)
    python tools/lut/film.py MyLook.cube 3 /Volumes/CARD   FILM3.BIN from a .cube (cube_to_xlut.py does this too)

Pure Python 3, no packages.
"""
import argparse
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xlut  # noqa: E402

MAGIC, VERSION = b"XFLM", 1
GRID, ARR = 17, 18
TABLE_BYTES = ARR ** 3 * 8                      # 0xb640
HEADER, CURVES_AT, TABLE_AT = 16, 16, 256
FILE_BYTES = TABLE_AT + TABLE_BYTES
SLOTS = 7

# Tone records 27/28/29: ten Bezier pieces of width 2^exp, 31 u14 points, fitted to E(x) (max error 0.089%
# of range; sawdsawd's flog2_base.fit_record, K = 128). Constant, so stored here.
CURVE_EXP = (3, 3, 4, 5, 6, 6, 6, 7, 6, 6)
CURVE_POINTS = (0, 2134, 2882, 3713, 4436, 4978, 5426, 6317, 6900, 7409, 8393, 9012, 9554, 10592, 11233, 11788,
                12329, 12752, 13120, 13486, 13795, 14073, 14624, 15050, 15422, 15607, 15778, 15937, 16096, 16244,
                16383)
K = 128.0
X_GREY = 0.16865316206377776
ADOBE_GAMMA = 563 / 256

ADOBE_TO_XYZ = ((0.5767309, 0.1855540, 0.1881852), (0.2973769, 0.6273491, 0.0752741),
                (0.0270343, 0.0706872, 0.9911085))
SRGB_TO_XYZ = ((0.4124564, 0.3575761, 0.1804375), (0.2126729, 0.7151522, 0.0721750),
               (0.0193339, 0.1191920, 0.9503041))


def _inv(m):
    (a, b, c), (d, e, f), (g, h, i) = m
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return ((e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det), \
           ((f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det), \
           ((d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det)


def _mul(m, n):
    return tuple(tuple(sum(m[r][k] * n[k][c] for k in range(3)) for c in range(3)) for r in range(3))


def _apply(m, v):
    return [m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2] for r in range(3)]


A2S = _mul(_inv(SRGB_TO_XYZ), ADOBE_TO_XYZ)
S2A = _inv(A2S)


def dec(t):
    return (2.0 ** (min(max(t, 0.0), 1.0) * math.log2(1 + K)) - 1) / K


def oetf709(v):
    v = min(max(v, 0.0), 1.0)
    return 4.5 * v if v < 0.018 else 1.099 * v ** 0.45 - 0.099


def srgb_decode(v):
    v = min(max(v, 0.0), 1.0)
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


def curve_records():
    out = b""
    for cid in (27, 28, 29):
        out += struct.pack("<I10B31H", cid, *CURVE_EXP, *CURVE_POINTS)
    assert len(out) == 3 * 76
    return out


def cube_fn(cube):
    """A .cube as an RGB 0..1 -> RGB function (its DOMAIN honoured, as xlut.build_nodes does)."""
    lo, hi = cube.lo, cube.hi

    def fn(rgb):
        out = cube(*[lo[k] + rgb[k] * (hi[k] - lo[k]) for k in range(3)])
        return [(out[k] - lo[k]) / (hi[k] - lo[k]) if hi[k] > lo[k] else 0.0 for k in range(3)]
    return fn


def xlut_fn(nodes):
    """A LUT<n>.BIN (17^3 nodes over full-range BT.601 YCbCr) as an RGB 0..1 -> RGB function: the colour
    the LUT row gives that RGB value (trilinear in the YCbCr grid)."""
    grid = [[((w >> (21 * k)) & xlut.LANE) / 16.0 - 128 for k in range(3)] for w in nodes]
    n = GRID - 1

    def fn(rgb):
        ycc = xlut.rgb_to_ycc(*[c * 255.0 for c in rgb])
        idx, frac = [], []
        for v in ycc:
            p = min(max(v / 255.0 * n, 0.0), float(n))
            i = min(int(p), n - 1)
            idx.append(i)
            frac.append(p - i)
        out = [0.0, 0.0, 0.0]
        for dy in (0, 1):
            wy = frac[0] if dy else 1 - frac[0]
            for db in (0, 1):
                wb = frac[1] if db else 1 - frac[1]
                for dr in (0, 1):
                    w = wy * wb * (frac[2] if dr else 1 - frac[2])
                    if w:
                        e = grid[((idx[0] + dy) * GRID + idx[1] + db) * GRID + idx[2] + dr]
                        out[0] += w * e[0]
                        out[1] += w * e[1]
                        out[2] += w * e[2]
        return [c / 255.0 for c in xlut.ycc_to_rgb(*out)]
    return fn


def build_table(look=None, x_grey=X_GREY):
    """The 0xb640-byte table 2: plain Rec.709 (look None) or Rec.709 through look (RGB 0..1 -> RGB)."""
    k = [dec(min(i * 256, 4095) / 4095.0) for i in range(GRID)]
    scale = 0.18 / x_grey
    out = bytearray(TABLE_BYTES)
    for b in range(GRID):
        for g in range(GRID):
            for r in range(GRID):
                lin = _apply(A2S, (k[r], k[g], k[b]))
                y = [oetf709(max(c, 0.0) * scale) for c in lin]
                if look:
                    y = look([min(max(c, 0.0), 1.0) for c in y])
                a = _apply(S2A, [srgb_decode(c) for c in y])
                v = [int(math.floor(min(max(c, 0.0), 1.0) ** (1 / ADOBE_GAMMA) * 4095 + 0.5)) for c in a]
                struct.pack_into("<3H", out, ((b * ARR + g) * ARR + r) * 8, *v)
    return bytes(out)


def pack(table):
    assert len(table) == TABLE_BYTES
    body = curve_records() + bytes(TABLE_AT - CURVES_AT - 3 * 76) + table
    total = sum(struct.unpack(f"<{len(body) // 4}I", body)) & 0xFFFFFFFF
    return MAGIC + struct.pack("<III", VERSION, total, TABLE_BYTES) + body


def unpack(blob):
    assert len(blob) == FILE_BYTES and blob[:4] == MAGIC, "not a FILM file"
    version, total, size = struct.unpack_from("<III", blob, 4)
    assert (version, size) == (VERSION, TABLE_BYTES)
    assert sum(struct.unpack_from(f"<{(FILE_BYTES - HEADER) // 4}I", blob, HEADER)) & 0xFFFFFFFF == total, "sum"
    return blob[TABLE_AT:]


def write(card, slot, table):
    folder = os.path.join(card, "FUJIMOD", "LUTS")
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, f"FILM{slot}.BIN")
    with open(path, "wb") as f:
        f.write(pack(table))
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("args", nargs="+", metavar="CARD | LUT SLOT CARD")
    ap.add_argument("--force", action="store_true", help="CARD: remake FILM<n>.BIN files that exist")
    a = ap.parse_args()
    if len(a.args) == 1:
        card = a.args[0]
        print(write(card, 0, build_table()), "REC.709")
        for s in range(1, SLOTS + 1):
            src = os.path.join(card, "FUJIMOD", "LUTS", f"LUT{s}.BIN")
            if os.path.exists(os.path.join(card, "FUJIMOD", "LUTS", f"FILM{s}.BIN")) and not a.force:
                print(f"FILM{s}.BIN kept")
            elif os.path.exists(src):
                nodes, title = xlut.unpack(open(src, "rb").read())
                print(write(card, s, build_table(xlut_fn(nodes))), f"from LUT{s}.BIN '{title}'")
    elif len(a.args) == 3:
        src, slot, card = a.args
        if not 1 <= int(slot) <= SLOTS:
            ap.error("SLOT is 1..7")
        if src.startswith("sample:"):
            look = cube_fn(xlut.make_cube(33, xlut.SAMPLES[src[7:]], src[7:]))
        elif open(src, "rb").read(4) == xlut.MAGIC:
            look = xlut_fn(xlut.unpack(open(src, "rb").read())[0])
        else:
            look = cube_fn(xlut.read_cube(src))
        print(write(card, int(slot), build_table(look)))
    else:
        ap.error("give CARD, or LUT SLOT CARD")


if __name__ == "__main__":
    main()
