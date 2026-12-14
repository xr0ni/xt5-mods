#!/usr/bin/env python3
"""Verify the OPEN GATE word table in firmware/<target>/og_target.h against the firmware, without a camera.

The table is a port of x70view/FujiMod's open_gate facts. If a single stock word is wrong the patch would
write into the wrong place, so this re-derives every entry from the image rather than trusting the port.

Checks:
  1. every stock word in og4k[] matches the target's firmware image at its address;
  2. the patched words differ from stock (a no-op entry would be a mistake);
  3. the display-rect hook site holds the BL we claim, and it targets the stock lookup;
  4. the live-view helper words the hook calls are the ones we expect.

    python tools/test_og_words.py [--target xt5-431|xt5-432] path/to/ffboot.bin
    python tools/test_og_words.py path/to/xt5-431.elf

Target defaults to $XCAPE_TARGET, or xt5-431. A file that is not an ELF is read as the flat RAM image: the
plain ffboot.bin, whose byte offset is the address.
"""
import argparse
import os
import re
import struct
import sys
from pathlib import Path

ELF_DEFAULT = r"Y:\.tools\firmware\xt5-431\xt5-431.elf"
REPO = Path(__file__).resolve().parent.parent


def movz(rd, imm):
    return 0x52800000 | (imm << 5) | rd


def parse_table(text, decl):
    """Every {0xADDR, stock, patched} entry in a struct og_word table, MOVZ_W resolved."""
    body = text[text.index(decl):]
    body = body[:body.index("};")]
    out = []
    tok = r"(?:MOVZ_W\(\s*\d+\s*,\s*\d+\s*\)|0x[0-9a-fA-F]+u?)"
    for m in re.finditer(r"\{\s*0x([0-9a-fA-F]+)u\s*,\s*(" + tok + r")\s*,\s*(" + tok + r")\s*\}", body):
        addr = int(m.group(1), 16)

        def val(t):
            t = t.strip()
            mm = re.match(r"MOVZ_W\(\s*(\d+)\s*,\s*(\d+)\s*\)", t)
            if mm:
                return movz(int(mm.group(1)), int(mm.group(2)))
            return int(t.rstrip("uU"), 0)
        out.append((addr, val(m.group(2)), val(m.group(3))))
    return out


def parse_define(text, name):
    m = re.search(rf"#define\s+{re.escape(name)}\s+(0x[0-9a-fA-F]+)u?", text)
    if not m:
        raise SystemExit(f"missing #define {name}")
    return int(m.group(1), 16)


def main(argv):
    ap = argparse.ArgumentParser(description="Verify OPEN GATE words against a firmware image.")
    ap.add_argument("--target", default=os.environ.get("XCAPE_TARGET", "xt5-431"),
                    help="firmware target under firmware/ (default: $XCAPE_TARGET or xt5-431)")
    ap.add_argument("image", nargs="?", default=ELF_DEFAULT,
                    help="plain ffboot.bin / RAM image, or ELF")
    args = ap.parse_args(argv[1:])

    src = REPO / "firmware" / args.target / "og_target.h"
    if not src.is_file():
        raise SystemExit(f"unknown target {args.target!r}: {src} not found")
    text = src.read_text(encoding="utf-8")

    rect_site = parse_define(text, "OG_RECT_SITE")
    rect_stock = parse_define(text, "OG_RECT_STOCK")
    rect_target = parse_define(text, "OG_RECT_ORIG")
    lv_helpers = [(a, s) for a, s, _ in parse_table(text, "static const struct og_word og_lv_stock[]")]

    fail = 0
    f = open(args.image, "rb")
    if f.read(4) == b"\x7fELF":
        from elftools.elf.elffile import ELFFile
        f.seek(0)
        elf = ELFFile(f)
        segs = sorted((s["p_vaddr"], s["p_filesz"], s["p_offset"])
                      for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")
    else:                                   # the plain ffboot.bin: offset == address
        segs = [(0, f.seek(0, 2), 0)]

    def rd(va, n):
        for v, sz, o in segs:
            if v <= va and va + n <= v + sz:
                f.seek(o + (va - v))
                return f.read(n)
        return None

    words = parse_table(text, "static const struct og_word og4k[]")
    print(f"parsed {len(words)} words from firmware/{args.target}/og_target.h")
    if len(words) != 51:
        print(f"  FAIL: expected 50 base (6.2K live-view set + both 4K HQ fps halves) + 1 6.2K cell, got {len(words)}")
        fail += 1

    for addr, stock, patched in words:
        b = rd(addr, 4)
        if b is None:
            print(f"  FAIL 0x{addr:08X}: not in the image")
            fail += 1
            continue
        got = struct.unpack("<I", b)[0]
        if got != stock:
            print(f"  FAIL 0x{addr:08X}: stock 0x{got:08X}, table says 0x{stock:08X}")
            fail += 1
        elif stock == patched:
            print(f"  FAIL 0x{addr:08X}: patched == stock (no-op entry)")
            fail += 1
    print(f"1) stock words: {'OK' if not fail else 'FAILED'}")

    # 3) the display-rect hook site
    got = struct.unpack("<I", rd(rect_site, 4))[0]
    ok = got == rect_stock
    if ok:
        off = got & 0x3FFFFFF
        if off & 0x2000000:
            off -= 0x4000000
        target = rect_site + off * 4
        ok = target == rect_target
        print(f"2) rect hook site 0x{rect_site:08X} = 0x{got:08X} -> bl 0x{target:08X} "
              f"{'OK' if ok else 'FAIL: wrong target'}")
    else:
        print(f"2) rect hook site 0x{rect_site:08X} = 0x{got:08X}, expected 0x{rect_stock:08X} FAIL")
    if not ok:
        fail += 1

    # 4) live-view helper words
    lv_fail = 0
    if len(lv_helpers) != 3:
        print(f"  FAIL lv helpers: expected 3, got {len(lv_helpers)}")
        lv_fail += 1
    for addr, want in lv_helpers:
        got = struct.unpack("<I", rd(addr, 4))[0]
        if got != want:
            print(f"  FAIL lv helper 0x{addr:08X}: 0x{got:08X}, expected 0x{want:08X}")
            lv_fail += 1
    fail += lv_fail
    print(f"3) live-view helpers: {'OK' if not lv_fail else 'FAILED'}")

    print()
    print("RESULT:", "ALL PASS" if not fail else f"{fail} FAILURES")
    return 1 if fail else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
