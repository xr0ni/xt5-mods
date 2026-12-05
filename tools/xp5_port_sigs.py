"""Port X-H2S 7.30 functions to X-T5 4.31 by masked instruction signatures.
Masks PC-relative and immediate-heavy encodings (ADR/ADRP, B/BL, B.cond, CBZ/CBNZ, TBZ/TBNZ,
LDR literal, MOVZ/MOVK immediates) and searches the X-T5 image for unique matches.
usage (old checkout root): python3 xp5_port_sigs.py"""
import struct
import sys

sys.path.insert(0, '.')
from tools.bringup.locators.corpus import Corpus

SOURCES = {
    'ui_apply_property_option': 0x02fa0e0c,
    'ui_property_current_option': 0x02fabd30,
    'ui_classify_shooting_property_update': 0x02f9e348,
    'ui_menu_uses_cached_report': 0x01453ba8,
    'ui_setting_kind_cache_reset': 0x0145463c,
    'ov48b_catalog_text': 0x05403664,
    'ui_shutter_menu_refresh': 0x02f5e268,
    'menu_cursor_change_level': 0x02d1d5c8,
    'ui_menu_direct_child_report_site': 0x02d1071c - 0x40,
}
WORDS = int(sys.argv[1]) if len(sys.argv) > 1 else 16


def masked(word):
    if word & 0x1f000000 == 0x10000000:          # ADR/ADRP
        return word & 0x9f00001f, 0x9f00001f
    if word & 0x7c000000 == 0x14000000:          # B/BL
        return word & 0xfc000000, 0xfc000000
    if word & 0xff000010 == 0x54000000:          # B.cond
        return word & 0xff00001f, 0xff00001f
    if word & 0x7e000000 in (0x34000000, 0x36000000):  # CBZ/CBNZ/TBZ/TBNZ
        return word & 0xff00001f, 0xff00001f
    if word & 0x3b000000 == 0x18000000:          # LDR literal
        return word & 0xff00001f, 0xff00001f
    if word & 0x1f800000 == 0x12800000:          # MOVN/MOVZ/MOVK
        return word & 0xff80001f, 0xff80001f
    if LOOSE and word & 0x3b000000 == 0x39000000:  # LDR/STR unsigned imm12
        return word & 0xffc003ff, 0xffc003ff
    if LOOSE and word & 0x1f000000 == 0x11000000:  # ADD/SUB imm12
        return word & 0xffc003ff, 0xffc003ff
    if LOOSE and word & 0x3e000000 == 0x28000000:  # LDP/STP imm7
        return word & 0xffc07fff, 0xffc07fff
    return word, 0xffffffff


LOOSE = len(sys.argv) > 2 and sys.argv[2] == 'loose'


def main():
    src, dst = Corpus('xh2s-730'), Corpus('xt5-431')
    import numpy as np
    blocks = []
    for base in range(0x01100000, 0x06000000, 0x100000):
        try:
            blocks.append((base, np.frombuffer(dst.read(base, 0x100000), dtype='<u4')))
        except ValueError:
            continue
    for name, address in SOURCES.items():
        try:
            raw = src.read(address, WORDS * 4)
        except ValueError:
            print(f"{name:40s} unmapped in xh2s static image"); continue
        sig = [masked(w) for w in struct.unpack(f"<{WORDS}I", raw)]
        value0, mask0 = sig[0]
        hits = []
        for base, arr in blocks:
            for index in np.nonzero((arr & mask0) == value0)[0]:
                if index + WORDS <= len(arr) and all(
                        (int(arr[index + k]) & m) == v for k, (v, m) in enumerate(sig)):
                    hits.append(base + int(index) * 4)
        print(f'{name:40s} xh2s {address:#x} -> xt5 {[hex(h) for h in hits[:6]]}{" ..." if len(hits) > 6 else ""}')


main()
