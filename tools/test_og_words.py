#!/usr/bin/env python3
"""Verify the OPEN GATE word table in og_words.c against the firmware, without a camera.

The table is a port of x70view/FujiMod's open_gate facts. If a single stock word is wrong the patch would
write into the wrong place, so this re-derives every entry from the image rather than trusting the port.

Checks:
  1. every stock word in og_words.c matches xt5-431.elf at its address;
  2. the patched words differ from stock (a no-op entry would be a mistake);
  3. the display-rect hook site holds the BL we claim, and it targets the stock lookup;
  4. the live-view helper words the hook calls are the ones we expect.

    python tools/test_og_words.py path/to/ffboot.bin      (the stock 4.31 ffboot.bin, the build's STOCK_DIR)
    python tools/test_og_words.py path/to/xt5-431.elf

A file that is not an ELF is read as the flat RAM image: the plain ffboot.bin, whose byte offset is the
address.
"""
import re
import struct
import sys
from pathlib import Path

ELF_DEFAULT = r"Y:\.tools\firmware\xt5-431\xt5-431.elf"
SRC = Path(__file__).resolve().parent.parent / "mod" / "xt5-setup-category" / "og_words.c"

RECT_SITE = 0x01534674
RECT_STOCK = 0x94010C8B
RECT_TARGET = 0x015778A0

fail = 0


def movz(rd, imm):
    return 0x52800000 | (imm << 5) | rd


def parse_words(text):
    """Every {0xADDR, stock, patched} entry in the og4k table, MOVZ_W resolved."""
    body = text[text.index("static const struct og_word og4k[]"):]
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


def main(argv):
    global fail
    elf_path = argv[1] if len(argv) > 1 else ELF_DEFAULT
    f = open(elf_path, "rb")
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

    words = parse_words(SRC.read_text(encoding="utf-8"))
    print(f"parsed {len(words)} words from og_words.c")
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
    got = struct.unpack("<I", rd(RECT_SITE, 4))[0]
    ok = got == RECT_STOCK
    if ok:
        off = got & 0x3FFFFFF
        if off & 0x2000000:
            off -= 0x4000000
        target = RECT_SITE + off * 4
        ok = target == RECT_TARGET
        print(f"2) rect hook site 0x{RECT_SITE:08X} = 0x{got:08X} -> bl 0x{target:08X} "
              f"{'OK' if ok else 'FAIL: wrong target'}")
    else:
        print(f"2) rect hook site 0x{RECT_SITE:08X} = 0x{got:08X}, expected 0x{RECT_STOCK:08X} FAIL")
    if not ok:
        fail += 1

    # 4) live-view helper words
    for addr, want in ((0x015778A0, 0xAA0003E3), (0x02EBDAD0, 0x90002622), (0x02EC06DC, 0x7100241F)):
        got = struct.unpack("<I", rd(addr, 4))[0]
        if got != want:
            print(f"  FAIL lv helper 0x{addr:08X}: 0x{got:08X}, expected 0x{want:08X}")
            fail += 1
    print(f"3) live-view helpers: {'OK' if not fail else 'FAILED'}")

    print()
    print("RESULT:", "ALL PASS" if not fail else f"{fail} FAILURES")
    return 1 if fail else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
