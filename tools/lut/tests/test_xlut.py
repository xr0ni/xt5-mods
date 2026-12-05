"""Host checks for the LUT pipeline (tools/lut/xlut.py; the camera kernel mirror is held bit-exact to lut.c
by builder/emu_ports.py). Run: python tools/lut/tests/test_xlut.py"""
import os
import random
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import xlut  # noqa: E402


def direct(cube, y, cb, cr):
    """The .cube applied to one pixel in floating point: the result the camera approximates."""
    rgb = [min(max(c, 0.0), 255.0) for c in xlut.ycc_to_rgb(y, cb, cr)]
    out = cube(*(c / 255.0 for c in rgb))
    before, after = xlut.rgb_to_ycc(*rgb), xlut.rgb_to_ycc(*(c * 255.0 for c in out))
    return [min(max(round(v + a - b), 0), 255) for v, a, b in zip((y, cb, cr), after, before)]


def main():
    rnd = random.Random(7)
    # 1. identity .cube -> byte-identical plane, every Y/Cb/Cr combination on a coarse lattice plus random pairs
    ident = xlut.build_nodes(xlut.make_cube(33, xlut.SAMPLES["identity"], "identity"))
    row = bytearray()
    for y in range(0, 256, 5):
        for cb in range(0, 256, 15):
            for cr in range(0, 256, 15):
                row += bytes([y, min(255, y + 3), cb, cr])
    row += bytes(rnd.randrange(256) for _ in range(4 * 20000))
    assert xlut.camera_row(ident, bytes(row)) == bytes(row), "identity LUT changed pixels"
    print(f"identity ok: {len(row) // 4} pairs unchanged")

    # 2. pack/unpack round trip and checksum
    blob = xlut.pack(ident, "identity")
    words, title = xlut.unpack(blob)
    assert words == ident and title == "identity" and len(blob) == 48 + 8 * xlut.NODES
    print("file format ok")

    # 3. accuracy vs the .cube applied directly, on in-gamut pixels (luma of a pair equal, so chroma is not
    #    averaged across two different colours)
    for name in ("teal-orange", "bleach", "mono-red"):
        cube = xlut.make_cube(33, xlut.SAMPLES[name], name)
        nodes = xlut.build_nodes(cube)
        errs = []
        for _ in range(6000):
            r, g, b = (rnd.randrange(256) for _ in range(3))
            y, cb, cr = (min(max(round(v), 0), 255) for v in xlut.rgb_to_ycc(r, g, b))
            got = xlut.camera_row(nodes, bytes([y, y, cb, cr]))
            want = direct(cube, y, cb, cr)
            errs.append(max(abs(got[0] - want[0]), abs(got[2] - want[1]), abs(got[3] - want[2])))
        errs.sort()
        p99, worst, mean = errs[int(len(errs) * 0.99)], errs[-1], sum(errs) / len(errs)
        print(f"{name:12s} max error {worst} codes, 99% <= {p99}, mean {mean:.2f}")
        assert p99 <= 4 and worst <= 6, (name, p99, worst)   # 17^3 grid; the hard clip in mono-red is the worst case
    # 4. pairs whose two lumas differ (one lookup a pair at the mean luma; each luma from the slope):
    #    each pixel's luma against the .cube applied to that pixel, with the pair's shared chroma
    for name in ("teal-orange", "bleach", "mono-red"):
        cube = xlut.make_cube(33, xlut.SAMPLES[name], name)
        nodes = xlut.build_nodes(cube)
        errs = []
        for _ in range(6000):
            r, g, b = (rnd.randrange(256) for _ in range(3))
            y, cb, cr = (min(max(round(v), 0), 255) for v in xlut.rgb_to_ycc(r, g, b))
            d = rnd.randrange(-24, 25)
            y0, y1 = min(max(y - d // 2, 0), 255), min(max(y + d - d // 2, 0), 255)
            got = xlut.camera_row(nodes, bytes([y0, y1, cb, cr]))
            errs.append(max(abs(got[0] - direct(cube, y0, cb, cr)[0]), abs(got[1] - direct(cube, y1, cb, cr)[0])))
        errs.sort()
        p99, worst, mean = errs[int(len(errs) * 0.99)], errs[-1], sum(errs) / len(errs)
        print(f"{name:12s} unequal-luma pairs: luma max error {worst}, 99% <= {p99}, mean {mean:.2f}")
        assert p99 <= 4 and worst <= 7, (name, p99, worst)
    print("accuracy ok")


if __name__ == "__main__":
    main()
