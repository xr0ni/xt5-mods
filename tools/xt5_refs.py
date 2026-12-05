"""List code that forms an address: ADRP to TARGET's page followed (within 12 instructions, same
register) by ADD/LDR with TARGET's page offset, in ffboot.bin (APP_A/APP_B) and the decoded lazy stream.
usage: python xt5_refs.py FFBOOT STREAM TARGET [TARGET ...]"""
import struct
import sys


def scan(blob, base, targets):
    w = struct.unpack(f'<{len(blob) // 4}I', blob[:len(blob) // 4 * 4])
    for i, x in enumerate(w):
        if x & 0x9F000000 != 0x90000000:
            continue
        pc = base + i * 4
        imm = ((x >> 29) & 3) | (((x >> 5) & 0x7FFFF) << 2)
        imm -= (imm & 0x100000) << 1
        page = (pc & ~0xFFF) + (imm << 12)
        rd = x & 31
        for t in targets:
            if page != t & ~0xFFF:
                continue
            for k in range(1, 13):
                if i + k >= len(w):
                    break
                y = w[i + k]
                if (y >> 5) & 31 != rd:
                    continue
                if y & 0xFF800000 == 0x91000000 and (y >> 10) & 0xFFF == t & 0xFFF:          # add
                    yield pc, base + (i + k) * 4, t, 'add'
                    break
                if y & 0xFFC00000 == 0xF9400000 and ((y >> 10) & 0xFFF) * 8 == t & 0xFFF:     # ldr x, [rd, #off]
                    yield pc, base + (i + k) * 4, t, 'ldr'
                    break


ff = open(sys.argv[1], 'rb').read()
stream = open(sys.argv[2], 'rb').read()
targets = [int(a, 0) for a in sys.argv[3:]]
for blob, base, name in ((ff[0x40000:0x4E00000], 0x40000, 'image'), (stream, 0x4E70000, 'stream')):
    for adrp, use, t, kind in scan(blob, base, targets):
        print(f'{name} {adrp:#x} -> {use:#x} {kind} {t:#x}')
