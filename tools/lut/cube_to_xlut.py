#!/usr/bin/env python3
"""Make a LUT file for the Xcape LUT row (mod/xt5-setup-category/lut.c).

    python tools/lut/cube_to_xlut.py MyLook.cube 1 /Volumes/CARD
        -> /Volumes/CARD/FUJIMOD/LUTS/LUT1.BIN   (pick "LUT 1" on the TONE page)
           /Volumes/CARD/FUJIMOD/LUTS/FILM1.BIN  (LUT FILM "LUT 1": the camera's own pipeline, film.py)
           /Volumes/CARD/FUJIMOD/LUTS/FILM0.BIN  (LUT FILM "REC.709", once)

    python tools/lut/cube_to_xlut.py sample:teal-orange 1 build/sd-card
        -> a built-in test look, no .cube needed (teal-orange, bleach, mono-red, identity)

The .cube must be a 3D "look" LUT for Rec.709/sRGB images (any LUT_3D_SIZE, optional DOMAIN_MIN/MAX).
Slots are 1..7. Pure Python 3, no packages.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import film  # noqa: E402
import xlut  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input", help=".cube file, or sample:NAME (%s)" % ", ".join(sorted(xlut.SAMPLES)))
    ap.add_argument("slot", type=int, choices=range(1, 8), metavar="SLOT", help="1..7 (menu LUT 1..LUT 7)")
    ap.add_argument("card", help="SD card root (or build/sd-card); the file goes to FUJIMOD/LUTS/LUT<SLOT>.BIN")
    ap.add_argument("--title", help="name stored in the file (default: the .cube TITLE or file name)")
    a = ap.parse_args()

    if a.input.startswith("sample:"):
        name = a.input[7:]
        if name not in xlut.SAMPLES:
            ap.error(f"unknown sample {name!r}; one of {', '.join(sorted(xlut.SAMPLES))}")
        cube = xlut.make_cube(33, xlut.SAMPLES[name], name)
        title = a.title or name
    else:
        cube = xlut.read_cube(a.input)
        title = a.title or xlut.clean_title(cube.title or os.path.splitext(os.path.basename(a.input))[0])
    blob = xlut.pack(xlut.build_nodes(cube), title)
    folder = os.path.join(a.card, "FUJIMOD", "LUTS")
    os.makedirs(folder, exist_ok=True)
    out = os.path.join(folder, f"LUT{a.slot}.BIN")
    with open(out, "wb") as f:
        f.write(blob)
    print(f"{out}: {len(blob)} bytes, '{title}' (from a {cube.size}^3 cube) -> menu LUT {a.slot}")
    print(film.write(a.card, a.slot, film.build_table(film.cube_fn(cube))), f"-> LUT FILM LUT {a.slot}")
    if not os.path.exists(os.path.join(folder, "FILM0.BIN")):
        print(film.write(a.card, 0, film.build_table()), "-> LUT FILM REC.709")


if __name__ == "__main__":
    main()
