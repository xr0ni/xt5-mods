"""Find every instruction in the decoded lazy stream (base 0x4e70000) and in the flash image
(ffboot.bin: APP_A / APP_B, offset == address) that uses the inline text table:
  - MOVZ/MOVN or CMP/SUB immediates 0x1429 / 0x141c / 0x141d (slot bounds);
  - ADRP to page 0xbc3000 followed (within 8 insns) by ADD #0x5f8 (table base) or any ADRP to that page.
usage: python xt5_text_slot_sites.py FFBOOT STREAM"""
import struct
import sys

BOUNDS = {0x1429, 0x141c, 0x141d, 0x1428}
PAGE = 0xBC3000


def scan(blob, base, label):
    w = struct.unpack(f'<{len(blob) // 4}I', blob[:len(blob) // 4 * 4])
    hits = []
    for i, x in enumerate(w):
        pc = base + i * 4
        if x & 0x7F800000 == 0x52800000 and (x >> 21) & 3 == 0 and (x >> 5) & 0xFFFF in BOUNDS:      # movz
            hits.append((pc, 'movz', (x >> 5) & 0xFFFF))
        elif x & 0x7F800000 == 0x12800000 and (x >> 21) & 3 == 0 and (~((x >> 5) & 0xFFFF)) & 0xFFFF in BOUNDS:
            hits.append((pc, 'movn', (x >> 5) & 0xFFFF))
        elif x & 0x1F000000 == 0x11000000 and not (x >> 22) & 1 and (x >> 10) & 0xFFF in BOUNDS:    # add/sub/cmp imm
            hits.append((pc, 'addsub', (x >> 10) & 0xFFF))
        elif x & 0x9F000000 == 0x90000000:
            imm = ((x >> 29) & 3) | (((x >> 5) & 0x7FFFF) << 2)
            imm -= (imm & 0x100000) << 1
            if (pc & ~0xFFF) + (imm << 12) == PAGE:
                rd = x & 31
                follow = [(base + (i + k) * 4, w[i + k]) for k in range(1, 9) if i + k < len(w)]
                adds = [hex((y >> 10) & 0xFFF) for _, y in follow
                        if y & 0xFF800000 == 0x91000000 and (y >> 5) & 31 == rd]
                hits.append((pc, 'adrp', adds[:1]))
    print(f'--- {label}: {len(hits)}')
    for h in hits:
        print(f'  {h[0]:#x} {h[1]} {h[2] if not isinstance(h[2], int) else hex(h[2])}')


ff = open(sys.argv[1], 'rb').read()
scan(ff[0x40000:0x4E00000], 0x40000, 'flash image (APP_A + APP_B)')
scan(open(sys.argv[2], 'rb').read(), 0x4E70000, 'lazy stream')
