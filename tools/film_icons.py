#!/usr/bin/env python3
"""LUT FILMS icons: the stock ETERNA film-frame icon with the LUT's first letter in place of its "E".

    python tools/film_icons.py generate RAM_IMAGE FONT.ttf      # writes mod/xt5-setup-category/film_icons.generated.h
    python tools/film_icons.py preview RAM_IMAGE OUT_DIR [LETTERS]   # PNGs (needs x70view's tools/gvff.py renderer)

RAM_IMAGE is a stock X-T5 4.31 or 4.32 RAM image (the icon table 0x58c930 and its GVFF resources are the
same on both). The font is Source Sans 3 Bold (SIL Open Font License 1.1); only its outlines go into the
generated table. The camera (filmicon.c) does what build() below does, with the same integer arithmetic,
so the emulator compares its icons byte for byte with this file's.

A GVFF here: a 0x100-byte head (header, three paints, the white back path) and one path record: 13 words
([11] segment count, [12] coordinate bytes), the OpenVG segments (2 MOVE, 4 LINE, 12 CUBIC, 0 CLOSE), 1..4
padding bytes, then float coordinates, y up. The plate, the sprocket holes and the letter are contours of
that one path, filled non-zero: the letter is a hole because it winds against the plate.
"""
import os
import struct
import sys

ICON_TABLE, ICON_ROWS = 0x58C930, 0x111A
HEAD, PATH_WORDS = 0x100, 13
COORDS = {0: 0, 2: 2, 4: 2, 12: 6}
CHARS = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789'
CAP = 1000                                  # glyph units: cap height
# The ETERNA icon in the three sizes the LUT rows use: FILM SIMULATION's caption, the list icon, the Q tile.
TEMPLATES = (('caption', 0xBB3), ('list', 0x969), ('q', 0xA55))
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'mod', 'xt5-setup-category',
                   'film_icons.generated.h')


def fnv(b):
    h = 0x811C9DC5
    for c in b:
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def resource(ram, icon):
    w, h, kind, p = struct.unpack_from('<HHIQ', ram, ICON_TABLE + 16 * icon)
    end = ram.find(b'GVFF', p + 4)
    return w, h, p, bytes(ram[p:end])


def path_of(g):
    """(record words, segments, coordinate words) of the head's glyph path."""
    rec = list(struct.unpack_from('<13I', g, HEAD))
    n, cb = rec[11], rec[12]
    segs = g[HEAD + 52:HEAD + 52 + n]
    at = HEAD + 52 + n + (4 - n % 4)
    coords = list(struct.unpack_from('<%dI' % (cb // 4), g, at))
    return rec, segs, coords


def f32(w):
    return struct.unpack('<f', struct.pack('<I', w))[0]


def contours(segs, coords):
    """[(first segment, end segment, first coord, end coord)] split at MOVEs."""
    out, ci, start = [], 0, None
    for i, s in enumerate(segs):
        if s == 2:
            if start is not None:
                out.append((start[0], i, start[1], ci))
            start = (i, ci)
        ci += COORDS[s]
    out.append((start[0], len(segs), start[1], ci))
    return out


def bbox(coords):
    xs, ys = [f32(v) for v in coords[0::2]], [f32(v) for v in coords[1::2]]
    return min(xs), min(ys), max(xs), max(ys)


def area(points):
    return sum(x0 * y1 - x1 * y0 for (x0, y0), (x1, y1) in zip(points, points[1:] + points[:1])) / 2


def analyse(ram, icon):
    """The template's letter contour, its box, and the room between the sprocket columns."""
    w, h, at, g = resource(ram, icon)
    assert g[:4] == b'GVFF' and struct.unpack_from('<4I', g, 0x14)[:3] == (2, 3, 0), hex(icon)
    rec, segs, coords = path_of(g)
    cs = contours(segs, coords)
    boxes = [bbox(coords[c0:c1]) for _, _, c0, c1 in cs]
    sizes = [(b[2] - b[0]) * (b[3] - b[1]) for b in boxes]
    order = sorted(range(len(cs)), key=lambda i: -sizes[i])
    plate, letter = order[0], order[1]       # the plate is the biggest contour, the letter the next
    x0, y0, x1, y1 = boxes[letter]
    cx = (x0 + x1) / 2
    holes = [b for i, b in enumerate(boxes) if i not in (plate, letter)]
    left = max([b[2] for b in holes if b[2] <= x0] or [boxes[plate][0]])
    right = min([b[0] for b in holes if b[0] >= x1] or [boxes[plate][2]])
    gap = min(x0 - left, right - x1)
    room = (right - left) - 2 * gap           # keep the E's own distance to the sprockets
    pts = [(f32(coords[c]), f32(coords[c + 1])) for c in range(cs[letter][2], cs[letter][3], 2)]
    return dict(icon=icon, width=w, height=h, bytes=len(g), hash=fnv(g), letter=letter,
                cx=cx, base=y0, cap=y1 - y0, room=room, sign=1 if area(pts) > 0 else -1)


# ---- glyphs ------------------------------------------------------------------------------------------
def glyphs(font_path):
    from fontTools.ttLib import TTFont
    from fontTools.pens.basePen import BasePen
    font = TTFont(font_path)
    cap = font['OS/2'].sCapHeight
    gs = font.getGlyphSet()
    cmap = font.getBestCmap()

    class Pen(BasePen):
        def __init__(self):
            super().__init__(gs)
            self.contours, self.cur = [], None

        def _moveTo(self, p):
            self.cur = [p, []]

        def _lineTo(self, p):
            self.cur[1].append((4, [p]))

        def _curveToOne(self, a, b, c):
            self.cur[1].append((12, [a, b, c]))

        def _qCurveToOne(self, a, b):
            p0 = self._getCurrentPoint()
            c1 = (p0[0] + 2 / 3 * (a[0] - p0[0]), p0[1] + 2 / 3 * (a[1] - p0[1]))
            c2 = (b[0] + 2 / 3 * (a[0] - b[0]), b[1] + 2 / 3 * (a[1] - b[1]))
            self.cur[1].append((12, [c1, c2, b]))

        def _closePath(self):
            start, segs = self.cur
            if segs and segs[-1][0] == 4 and segs[-1][1][0] == start:
                segs.pop()                     # the CLOSE draws that line
            self.contours.append(self.cur)
            self.cur = None

        _endPath = _closePath

    out = {}
    for ch in CHARS:
        pen = Pen()
        gs[cmap[ord(ch)]].draw(pen)
        pts = [p for start, segs in pen.contours for p in [start] + [q for _, s in segs for q in s]]
        xmin = min(p[0] for p in pts)
        xmax = max(p[0] for p in pts)
        k = CAP / cap
        norm = lambda p: (round((p[0] - xmin) * k), round(p[1] * k))
        cs = [(norm(start), [(t, [norm(q) for q in s]) for t, s in segs]) for start, segs in pen.contours]
        out[ch] = dict(width=round((xmax - xmin) * k), contours=cs)
    return out


def reverse(contour):
    start, segs = contour
    points = [start]
    for _, s in segs:
        points.append(s[-1])
    out = []
    for i in range(len(segs) - 1, -1, -1):
        t, s = segs[i]
        frm = points[i]
        out.append((t, [s[1], s[0], frm] if t == 12 else [frm]))
    end = points[-1]
    return end, out


def outer_sign(g):
    """Winding of the glyph's biggest contour (its outline)."""
    best = max(g['contours'], key=lambda c: abs(area([c[0]] + [s[-1] for _, s in c[1]])))
    return 1 if area([best[0]] + [s[-1] for _, s in best[1]]) > 0 else -1


def flatten(g, sign):
    """Segments and int16 points of glyph g, wound like the template's letter (sign)."""
    cs = g['contours'] if outer_sign(g) == sign else [reverse(c) for c in g['contours']]
    segs, xy = [], []
    for start, s in cs:
        segs.append(2)
        xy += start
        for t, pts in s:
            segs.append(t)
            for p in pts:
                xy += p
        segs.append(0)
    return segs, xy


# ---- the camera's arithmetic (filmicon.c) --------------------------------------------------------------
def q16(v):
    return int(round(v * 65536))


def f2q(f):
    e = (f >> 23) & 0xFF
    if not e:
        return 0
    m = (f & 0x7FFFFF) | 0x800000
    sh = e - 134
    q = m << sh if sh >= 0 else ((m + (1 << (-sh - 1))) >> -sh if sh > -40 else 0)
    return -q if f >> 31 else q


def q2f(q):
    sign = 0
    if q < 0:
        sign, q = 0x80000000, -q
    if not q:
        return 0
    top = q.bit_length() - 1
    sh = top - 23
    m = (q + (1 << (sh - 1))) >> sh if sh > 0 else q << -sh
    if m >> 24:
        m >>= 1
        top += 1
    return sign | (top - 16 + 127) << 23 | (m & 0x7FFFFF)


def place(t, width):
    """Q16 scale x, scale y, left x for a glyph width units wide (filmicon.c place())."""
    sy = t['cap_q'] // CAP
    sx = sy
    if width * sx > t['room_q']:
        sx = t['room_q'] // width
    return sx, sy, t['cx_q'] - (width * sx) // 2


def build(g, t, glyph_segs, glyph_xy, width):
    """The icon: template g with its letter contour replaced by the glyph."""
    rec, segs, coords = path_of(g)
    cs = contours(segs, coords)
    l0, l1, c0, c1 = cs[t['letter']]
    keep_s = segs[:l0] + segs[l1:]
    keep_c = coords[:c0] + coords[c1:]
    sx, sy, left = place(t, width)
    new_c = []
    for i in range(0, len(glyph_xy), 2):
        new_c.append(q2f(left + glyph_xy[i] * sx))
        new_c.append(q2f(t['base_q'] + glyph_xy[i + 1] * sy))
    out_s = bytes(keep_s) + bytes(glyph_segs)
    out_c = keep_c + new_c
    rec = rec[:11] + [len(out_s), 4 * len(out_c)]
    pad = 4 - len(out_s) % 4
    return (g[:HEAD] + struct.pack('<13I', *rec) + out_s + bytes(pad) +
            struct.pack('<%dI' % len(out_c), *out_c))


def layouts(ram):
    out = []
    for name, icon in TEMPLATES:
        a = analyse(ram, icon)
        a.update(name=name, cx_q=q16(a['cx']), base_q=q16(a['base']), cap_q=q16(a['cap']), room_q=q16(a['room']))
        out.append(a)
    signs = {a['sign'] for a in out}
    assert len(signs) == 1, 'the three letters wind differently'
    return out


def parse_header(path=OUT):
    """The generated table back, for previews and the emulator: (layouts, glyph dict)."""
    import re
    text = open(path).read()
    lay = [dict(zip(('icon', 'bytes', 'hash', 'letter', 'cx_q', 'base_q', 'cap_q', 'room_q'),
                    [int(v, 0) for v in m.split(',')]))
           for m in re.findall(r'\{(0x[0-9a-f]+(?:, *-?(?:0x)?[0-9a-f]+){7})\}', text)]
    segs = [int(v) for v in re.search(r'film_glyph_seg\[\] = \{([^}]*)\}', text).group(1).split(',') if v.strip()]
    xy = [int(v) for v in re.search(r'film_glyph_xy\[\] = \{([^}]*)\}', text).group(1).split(',') if v.strip()]
    idx = [tuple(int(v) for v in m.split(','))
           for m in re.findall(r'\{(\d+, *\d+, *\d+, *\d+, *\d+)\}', text)]
    gl = {}
    for ch, (s0, ns, x0, nx, w) in zip(CHARS, idx):
        gl[ch] = (segs[s0:s0 + ns], xy[x0:x0 + nx], w)
    return lay, gl


def generate(ram, font):
    lay = layouts(ram)
    gl = glyphs(font)
    segs, xy, idx = [], [], []
    for ch in CHARS:
        s, p = flatten(gl[ch], lay[0]['sign'])
        idx.append((len(segs), len(s), len(xy), len(p), gl[ch]['width']))
        segs += s
        xy += p
    assert max(abs(v) for v in xy) < 32768 and len(segs) < 65536 and len(xy) < 65536
    lines = ['/* GENERATED by tools/film_icons.py -- do not edit. LUT FILMS icons (filmicon.c).',
             ' * Templates: the stock ETERNA icons (FNV-checked on the camera); glyphs: Source Sans 3 Bold',
             ' * (Adobe, SIL Open Font License 1.1), outlines only, cap height %d, y up. */' % CAP,
             '#define FILM_GLYPH_CHARS "%s"' % CHARS,
             'struct film_template { uint32_t icon, bytes, hash, letter; int32_t cx, base, cap, room; };',
             'static const struct film_template film_templates[%d] = {   /* %s */'
             % (len(lay), ', '.join('%s %dx%d' % (a['name'], a['width'], a['height']) for a in lay))]
    for a in lay:
        lines.append('    {0x%x, %d, 0x%08x, %d, %d, %d, %d, %d},' %
                     (a['icon'], a['bytes'], a['hash'], a['letter'], a['cx_q'], a['base_q'], a['cap_q'], a['room_q']))
    lines.append('};')
    lines.append('struct film_glyph { uint16_t seg, nseg, xy, nxy, width; };')
    lines.append('static const struct film_glyph film_glyphs[%d] = {' % len(CHARS))
    for ch, i in zip(CHARS, idx):
        lines.append('    {%d, %d, %d, %d, %d},   /* %s */' % (i + (ch,)))
    lines.append('};')
    lines.append('static const uint8_t film_glyph_seg[] = {')
    for i in range(0, len(segs), 32):
        lines.append('    ' + ', '.join(str(v) for v in segs[i:i + 32]) + ',')
    lines.append('};')
    lines.append('static const int16_t film_glyph_xy[] = {')
    for i in range(0, len(xy), 20):
        lines.append('    ' + ', '.join(str(v) for v in xy[i:i + 20]) + ',')
    lines.append('};')
    open(OUT, 'w').write('\n'.join(lines) + '\n')
    print(f'{OUT}: {len(CHARS)} glyphs, {len(segs)} segments, {len(xy) // 2} points; templates',
          ', '.join(f"{a['name']} letter contour {a['letter']} room {a['room']:.1f}" for a in lay))


def icon(ram, which, ch, header=OUT):
    """The icon the camera builds for template `which` (0..2) and character ch."""
    lay, gl = parse_header(header)
    t = lay[which]
    _, _, _, g = resource(ram, t['icon'])
    assert fnv(g) == t['hash']
    s, xy, w = gl[ch]
    return build(g, t, s, xy, w)


def preview(ram, out, letters):
    sys.path.insert(0, os.path.expanduser('~/x70view'))
    from tools.gvff import GVFF, render
    from PIL import Image
    os.makedirs(out, exist_ok=True)
    rows = []
    for which in range(3):
        ims = [render(GVFF.parse(icon(ram, which, ch)), scale=3, background=(255, 255, 255, 255)) for ch in letters]
        rows.append(ims)
    W = max(sum(im.width + 12 for im in r) for r in rows)
    H = sum(max(im.height for im in r) + 12 for r in rows)
    sheet = Image.new('RGB', (W, H), (60, 60, 60))
    y = 0
    for r in rows:
        x = 0
        for im in r:
            sheet.paste(im, (x, y))
            x += im.width + 12
        y += max(im.height for im in r) + 12
    path = os.path.join(out, 'film-icons.png')
    sheet.save(path)
    print(path)


if __name__ == '__main__':
    cmd = sys.argv[1]
    ram = open(sys.argv[2], 'rb').read()
    if cmd == 'generate':
        generate(ram, sys.argv[3])
    elif cmd == 'preview':
        preview(ram, sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else 'RTKAM29E')
    else:
        sys.exit(__doc__)
