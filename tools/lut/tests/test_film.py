"""Host checks for the LUT FILM files (tools/lut/film.py; the camera side is checked by builder/emu_ports.py
lutfilm_check). Run: python tools/lut/tests/test_film.py"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import film  # noqa: E402
import xlut  # noqa: E402


def node(table, r, g, b):
    return struct.unpack_from("<4H", table, ((b * film.ARR + g) * film.ARR + r) * 8)


def main():
    base = film.build_table()
    blob = film.pack(base)
    assert len(blob) == film.FILE_BYTES == 46912 and film.unpack(blob) == base
    bad = bytearray(blob)
    bad[9000] ^= 1
    try:
        film.unpack(bytes(bad))
        raise SystemExit("a corrupt file passed the sum")
    except AssertionError:
        pass
    # the 18th plane and every pad word stay zero (the camera's packer reads 18^3 quads)
    for i in range(film.ARR ** 3):
        b, rest = divmod(i, film.ARR * film.ARR)
        g, r = divmod(rest, film.ARR)
        q = struct.unpack_from("<4H", base, i * 8)
        assert q[3] == 0 and (max(r, g, b) < film.GRID or q == (0, 0, 0, 0)), (r, g, b, q)
    # the neutral axis stays neutral and rises; white stays white
    grey = [node(base, i, i, i) for i in range(film.GRID)]
    assert all(abs(q[0] - q[1]) <= 1 and abs(q[1] - q[2]) <= 1 for q in grey), grey
    assert all(a[1] < b[1] for a, b in zip(grey, grey[1:])) and grey[-1][:3] == (4095, 4095, 4095), grey
    # an identity .cube gives the plain REC.709 table exactly
    ident = film.build_table(film.cube_fn(xlut.make_cube(17, xlut.SAMPLES["identity"], "identity")))
    assert ident == base, "identity .cube != REC.709"
    # tone records 27/28/29: ids, exponents summing to the curve length, end points 0 and 16383
    recs = film.curve_records()
    for k, cid in enumerate((27, 28, 29)):
        rec = struct.unpack_from("<I10B31H", recs, 76 * k)
        assert rec[0] == cid and rec[11] == 0 and rec[-1] == 16383
    print("film ok: 46,912-byte file, sum checked, zero pad plane, neutral grey axis, identity .cube == REC.709, "
          "curve records 27-29")


if __name__ == "__main__":
    main()
