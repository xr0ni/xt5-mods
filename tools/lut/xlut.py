"""LUT for the X-T5 still plane: .cube -> FUJIMOD/LUTS/LUT<n>.BIN (mod/xt5-setup-category/lut.c).

The camera grades the developed main plane, packed Y0 Y1 Cb Cr (full-range BT.601, 8-bit, 4:2:2). This
converter does all of the colour work offline. Each of the 17 x 17 x 17 nodes is a point of that YCbCr cube;
its value is the node itself plus the change the .cube makes to the node's RGB colour:

    node(Y, Cb, Cr) = (Y, Cb, Cr) + ycc(cube(rgb_clamped)) - ycc(rgb_clamped)

so an identity .cube gives exactly the identity on the camera, and YCbCr points outside the RGB gamut take
the change of the nearest in-gamut colour instead of a clamped colour. The .cube is applied to the
gamma-encoded RGB of the JPEG, as editors apply a "look" LUT to a Rec.709/sRGB image. A log-input LUT
(F-Log -> Rec.709) expects log footage and gives the wrong result on a JPEG.

File (little endian): "XLUT", u16 version 1, u16 grid 17, u32 nodes 4913, u32 sum, char title[32],
u64 node[4913] with node index (y * 17 + cb) * 17 + cr and lanes Y | Cb << 21 | Cr << 42, each
(value + 128) * 16 rounded, clamped to 0..8176. sum = 32-bit sum of every node's low and high halves.

`camera_row` is a bit-exact Python copy of lut.c's kernel (the emulator check holds the two equal).
"""
import math
import struct

GRID, STEP = 17, 128
NODES = GRID ** 3
MAGIC, VERSION = b"XLUT", 1
LANE = (1 << 21) - 1
MAX_LANE = 8176


# ---- .cube ---------------------------------------------------------------------------------------------
class Cube:
    def __init__(self, size, table, lo=(0.0, 0.0, 0.0), hi=(1.0, 1.0, 1.0), title=""):
        self.size, self.table, self.lo, self.hi, self.title = size, table, lo, hi, title

    def __call__(self, r, g, b):
        """Trilinear lookup, input and output in the cube's own units (normally 0..1)."""
        n = self.size - 1
        idx, frac = [], []
        for v, lo, hi in zip((r, g, b), self.lo, self.hi):
            p = (v - lo) / (hi - lo) * n if hi > lo else 0.0
            p = min(max(p, 0.0), float(n))
            i = min(int(p), n - 1)
            idx.append(i)
            frac.append(p - i)
        (ri, gi, bi), (fr, fg, fb) = idx, frac
        out = [0.0, 0.0, 0.0]
        for dr in (0, 1):
            wr = fr if dr else 1 - fr
            for dg in (0, 1):
                wg = fg if dg else 1 - fg
                for db in (0, 1):
                    w = wr * wg * (fb if db else 1 - fb)
                    if w:
                        e = self.table[(ri + dr) + (gi + dg) * self.size + (bi + db) * self.size * self.size]
                        out[0] += w * e[0]
                        out[1] += w * e[1]
                        out[2] += w * e[2]
        return out


def read_cube(path):
    size, lo, hi, title, rows = None, (0.0,) * 3, (1.0,) * 3, "", []
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            word = line.split()
            key = word[0].upper()
            if key == "TITLE":
                title = line[5:].strip().strip('"')
            elif key == "LUT_3D_SIZE":
                size = int(word[1])
            elif key == "LUT_1D_SIZE":
                raise ValueError(f"{path}: a 1D LUT; only 3D .cube files are supported")
            elif key == "DOMAIN_MIN":
                lo = tuple(float(x) for x in word[1:4])
            elif key == "DOMAIN_MAX":
                hi = tuple(float(x) for x in word[1:4])
            elif key in ("LUT_3D_INPUT_RANGE",):
                lo, hi = (float(word[1]),) * 3, (float(word[2]),) * 3
            elif key[0].isdigit() or key[0] in "-+.":
                rows.append(tuple(float(x) for x in word[:3]))
    if not size:
        raise ValueError(f"{path}: no LUT_3D_SIZE")
    if len(rows) != size ** 3:
        raise ValueError(f"{path}: {len(rows)} rows for LUT_3D_SIZE {size} (want {size ** 3})")
    return Cube(size, rows, lo, hi, title)


def write_cube(path, cube, title):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'TITLE "{title}"\nLUT_3D_SIZE {cube.size}\n')
        for r in cube.table:
            f.write("%.6f %.6f %.6f\n" % r)


def make_cube(size, fn, title):
    rows = []
    n = size - 1
    for b in range(size):
        for g in range(size):
            for r in range(size):
                rows.append(tuple(min(max(c, 0.0), 1.0) for c in fn(r / n, g / n, b / n)))
    return Cube(size, rows, title=title)


# ---- colour (JFIF full-range BT.601, the plane the JPEG encoder is given) -----------------------------------
def ycc_to_rgb(y, cb, cr):
    return (y + 1.402 * (cr - 128), y - 0.344136 * (cb - 128) - 0.714136 * (cr - 128), y + 1.772 * (cb - 128))


def rgb_to_ycc(r, g, b):
    return (0.299 * r + 0.587 * g + 0.114 * b,
            128 - 0.168736 * r - 0.331264 * g + 0.5 * b,
            128 + 0.5 * r - 0.418688 * g - 0.081312 * b)


def node_position(i):
    return i * 255.0 / (GRID - 1)


def build_nodes(cube):
    lo, hi = cube.lo, cube.hi
    nodes = []
    for iy in range(GRID):
        for ib in range(GRID):
            for ir in range(GRID):
                ycc = (node_position(iy), node_position(ib), node_position(ir))
                rgb = [min(max(c, 0.0), 255.0) for c in ycc_to_rgb(*ycc)]
                src = [lo[k] + rgb[k] / 255.0 * (hi[k] - lo[k]) for k in range(3)]
                dst = cube(*src)
                out = [(dst[k] - lo[k]) / (hi[k] - lo[k]) * 255.0 if hi[k] > lo[k] else 0.0 for k in range(3)]
                before, after = rgb_to_ycc(*rgb), rgb_to_ycc(*out)
                word = 0
                for k in range(3):
                    v = ycc[k] + after[k] - before[k]
                    lane = min(max(int(math.floor((v + 128) * 16 + 0.5)), 0), MAX_LANE)
                    word |= lane << (21 * k)
                nodes.append(word)
    return nodes


def clean_title(t):
    """Tidy a LUT pack's name: "Presetpro - Kodachrome 64.jpg" -> "Kodachrome 64" (a brand before the
    first " - ", an image/.cube extension at the end). The camera menu (lut.c) applies the same rule."""
    i = t.find(" - ")
    if i > 0 and t[i + 3:].strip():
        t = t[i + 3:]
    for e in (".jpg", ".jpeg", ".png", ".tif", ".tiff", ".cube"):
        if t.lower().endswith(e) and len(t) > len(e):
            t = t[:-len(e)]
            break
    return t.strip()


def pack(nodes, title=""):
    assert len(nodes) == NODES
    total = sum((w & 0xFFFFFFFF) + (w >> 32) for w in nodes) & 0xFFFFFFFF
    t = title.encode("ascii", "replace")[:31].ljust(32, b"\0")
    return MAGIC + struct.pack("<HHII", VERSION, GRID, NODES, total) + t + struct.pack(f"<{NODES}Q", *nodes)


def unpack(blob):
    assert blob[:4] == MAGIC, "not an XLUT file"
    version, grid, nodes, total = struct.unpack_from("<HHII", blob, 4)
    assert (version, grid, nodes) == (VERSION, GRID, NODES), (version, grid, nodes)
    words = list(struct.unpack_from(f"<{NODES}Q", blob, 48))
    assert sum((w & 0xFFFFFFFF) + (w >> 32) for w in words) & 0xFFFFFFFF == total, "checksum"
    return words, blob[16:48].rstrip(b"\0").decode("ascii", "replace")


# ---- the camera kernel (lut.c), bit-exact -----------------------------------------------------------------
def _place():
    out = []
    for v in range(256):
        pos = (v * (GRID - 1) * STEP * 2 + 255) // (255 * 2)
        cell, weight = divmod(pos, STEP)
        if cell >= GRID - 1:
            cell, weight = GRID - 2, STEP
        out.append((cell, weight))
    return out


PLACE = _place()
S_Y, S_CB, S_CR = GRID * GRID, GRID, 1


def _lookup(nodes, y, cb, cr):
    """(lanes, luma slope per weight unit), as lut.c's lookup()."""
    (cy, fy), (cb_, fb), (cr_, fr) = PLACE[y], PLACE[cb], PLACE[cr]
    base = cy * S_Y + cb_ * S_CB + cr_
    order = sorted(((fy, S_Y), (fb, S_CB), (fr, S_CR)), key=lambda p: -p[0])   # stable, like the swaps
    (f1, s1), (f2, s2), (f3, _) = order
    n0, na, nb, nc = nodes[base], nodes[base + s1], nodes[base + s1 + s2], nodes[base + S_Y + S_CB + S_CR]
    lo, hi = (n0, na) if s1 == S_Y else (na, nb) if s2 == S_Y else (nb, nc)
    gy = (hi & LANE) - (lo & LANE)
    return (n0 * (STEP - f1) + na * (f1 - f2) + nb * (f2 - f3) + nc * f3) & (2 ** 64 - 1), gy


def _lin(v):
    cell, w = PLACE[v]
    return cell * STEP + w


def _clamp8(v):
    return 0 if v < 0 else 255 if v > 255 else v


def camera_row(nodes, row):
    """Grade bytes Y0 Y1 Cb Cr ... exactly as lut.c's lut_row does (one lookup a pair, at its mean luma)."""
    out = bytearray(row)
    last_in = last_out = None
    for k in range(0, len(row) - len(row) % 4, 4):
        quad = bytes(row[k:k + 4])
        if quad == last_in:
            out[k:k + 4] = last_out
            continue
        y0, y1, cb, cr = quad
        m = (y0 + y1 + 1) >> 1
        o, gy = _lookup(nodes, m, cb, cr)
        ym, lm = o & LANE, _lin(m)
        q = bytes([_clamp8(((ym + gy * (_lin(y0) - lm) + 1024) >> 11) - 128),
                   _clamp8(((ym + gy * (_lin(y1) - lm) + 1024) >> 11) - 128),
                   _clamp8((((o >> 21 & LANE) + 1024) >> 11) - 128),
                   _clamp8((((o >> 42 & LANE) + 1024) >> 11) - 128)])
        out[k:k + 4] = q
        last_in, last_out = quad, q
    return bytes(out)


# ---- sample looks (ours, no third-party LUT needed for a camera test) -------------------------------------
def _sat(r, g, b, s):
    l = 0.299 * r + 0.587 * g + 0.114 * b
    return l + (r - l) * s, l + (g - l) * s, l + (b - l) * s


def _smooth(x):
    x = min(max(x, 0.0), 1.0)
    return x * x * (3 - 2 * x)


SAMPLES = {
    # Obvious on purpose, so a camera test can't mistake it: shadows teal, highlights orange, lifted blacks.
    "teal-orange": lambda r, g, b: (
        lambda l: (0.06 + 0.9 * r + 0.10 * _smooth(l) - 0.06 * (1 - l),
                   0.06 + 0.9 * g + 0.02 * _smooth(l),
                   0.06 + 0.9 * b - 0.10 * _smooth(l) + 0.08 * (1 - l)))(0.299 * r + 0.587 * g + 0.114 * b),
    # Bleach bypass: low saturation, harder contrast.
    "bleach": lambda r, g, b: tuple(_smooth(0.5 + (c - 0.5) * 1.15) for c in _sat(r, g, b, 0.45)),
    # Black and white through a red filter (skies dark).
    "mono-red": lambda r, g, b: (lambda l: (l, l, l))(min(max(0.6 * r + 0.35 * g + 0.05 * b, 0.0), 1.0)),
    "identity": lambda r, g, b: (r, g, b),
}
