"""Independent checks of a fast-boot card (XP5 speed loader, LZ4), with no emulator.

  verify_speed.py --card SPEED_PAIR FINAL PLAIN ASSETS
      FINAL (marble_init.bin + packed ffboot.bin, from xp5_speed_card.py): the request describes PLAIN
      (the patched, unpacked ffboot.bin), the speed block holds the flags and the packed size, nothing
      else in marble_init.bin changed from SPEED_PAIR, and the packed file, unpacked here from the
      speed.h format (not with the packer's code), is PLAIN byte for byte with the request's CRC.
      ASSETS: the folder with sd-boot-v1-xp5-speed-loader.generated.{json,bin} (tools/speed).

  verify_speed.py DEFAULT_PAIR SPEED_PAIR FINAL PLAIN FUJIMOD_ASSETS
      Also compares the packager's speed-loader startup (SPEED_PAIR) with its default-loader startup
      (DEFAULT_PAIR, the card MODS booted with before) for the same firmware: the stock marble bytes
      around the loader and every field the packager binds (fujimod crates/recovery/src/xp5.rs Loader)
      must be equal; loader-internal SRAM pointers may differ only by pointing at the same symbol.
      FUJIMOD_ASSETS: fujimod's crates/recovery/assets (both loaders' .json and .bin).
"""
import json
import struct
import sys
import zlib

import lz4.block

BASE = 0xFF818000                       # the loader's SRAM link address on XP5
SPEED_MAGIC, LZ4_MAGIC = 0x3130445053324858, 0x315A4346
# The fields the packager binds and their sizes (llvm-nm -S of the loader ELF; the structures are in the
# loader's board.h / loader.c and are the same in every XP5 build).
BOUND = {'setup_sd_request': 312, 'setup_sd_board': 1168, 'setup_sd_card_boot': 216, 'setup_sd_runtime': 40,
         'setup_sd_host_prelude': 392, 'setup_sd_host_variants': 200, 'setup_sd_handoff_ranges': 1032,
         'setup_sd_secondary_release': 8, 'xp5_setup_configuration': 216}


def rd(path):
    return open(path, 'rb').read()


def loader(assets, name):
    return json.load(open(f'{assets}/sd-boot-v1-xp5-{name}loader.generated.json')), \
        rd(f'{assets}/sd-boot-v1-xp5-{name}loader.generated.bin')


def program(marble, image):
    hits = [i for i in range(0, len(marble) - 0x1200, 16) if marble[i + 0x1100:i + 0x1200] == image[0x1100:0x1200]]
    assert len(hits) == 1, f'loader found {len(hits)} times in marble_init.bin'
    return hits[0]


def b_target(m, at):
    w = struct.unpack_from('<I', m, at)[0]
    assert w >> 26 == 5, hex(w)
    return at + ((((w & 0x3FFFFFF) ^ 0x2000000) - 0x2000000) * 4)


def compare_startups(dflt, spd, assets):
    (ld, imgd), (ls, imgs) = loader(assets, ''), loader(assets, 'speed-')
    md, ms = rd(dflt + '/marble_init.bin'), rd(spd + '/marble_init.bin')
    assert rd(dflt + '/ffboot.bin') == rd(spd + '/ffboot.bin'), 'the two startups carry different ffboot.bin'
    pd, ps = program(md, imgd), program(ms, imgs)
    sd, ss = ld['symbols'], ls['symbols']
    assert b_target(md, 0x78) == pd + sd['a64_boot_zero_gate'] and b_target(ms, 0x78) == ps + ss['a64_boot_zero_gate']
    assert md[:0x78] == ms[:0x78] and md[0x7c:pd] == ms[0x7c:ps], 'marble bytes before the loader differ'
    ta, tb = md[pd + len(imgd):], ms[ps + len(imgs):]
    k = min(len(ta), len(tb))
    assert ta[:k] == tb[:k] and set(ta[k:]) <= {0xff} and set(tb[k:]) <= {0xff}, 'marble bytes after the loader differ'
    print(f'stock marble bytes around the loader identical (+0x78 branches to each loader\'s boot gate)')
    same = {BASE + sd[k]: BASE + ss[k] for k in sd if k in ss}
    same[BASE + len(imgd)] = BASE + len(imgs)
    for name, size in BOUND.items():
        a, b = md[pd + sd[name]:pd + sd[name] + size], ms[ps + ss[name]:ps + ss[name] + size]
        moved = 0
        for i in range(0, size - size % 8, 8):
            x, y = struct.unpack_from('<Q', a, i)[0], struct.unpack_from('<Q', b, i)[0]
            if x != y:
                assert same.get(x) == y, (name, hex(i), hex(x), hex(y))
                moved += 1
        assert a[size - size % 8:] == b[size - size % 8:], name
        print(f'  {name:28s} {size:5d} B identical' + (f' ({moved} pointer to the same loader symbol)' if moved else ''))


def check_card(spd, final, plain_path, assets):
    ls, imgs = loader(assets, 'speed-')
    ss = ls['symbols']
    ms, mf = rd(spd + '/marble_init.bin'), rd(final + '/marble_init.bin')
    ps = program(mf, imgs)
    assert ps == program(ms, imgs) and len(mf) == len(ms)
    req, blk = ps + ss['setup_sd_request'], ps + ss['setup_sd_speed']
    abi, total, crc, _s, _p, stop, nzero = struct.unpack_from('<7Q', mf, req)
    zero = [struct.unpack_from('<2Q', mf, req + 56 + 16 * i) for i in range(nzero)]
    magic, sabi, flags, packed_bytes = struct.unpack_from('<4Q', mf, blk)
    plain, packed = rd(plain_path), rd(final + '/ffboot.bin')
    # Only the request's CRC and zero runs and the speed block's flags and size may differ from the packager's.
    changed = [i for i in range(len(mf)) if mf[i] != ms[i]]
    allowed = set(range(req + 16, req + 24)) | set(range(req + 48, req + 56 + 16 * 16)) | set(range(blk + 16, blk + 32))
    assert set(changed) <= allowed, f'marble_init.bin changed outside the request/speed block: {hex(changed[0])}'
    assert abi == 3 and total == len(plain) and crc == zlib.crc32(plain) and stop == 0 and nzero <= 16
    assert magic == SPEED_MAGIC and sabi == 1 and flags in (1, 3, 5, 7) and packed_bytes == len(packed)
    m4, count = struct.unpack_from('<II', packed, 0)
    assert m4 == LZ4_MAGIC and count == nzero + 1
    sizes = struct.unpack_from(f'<{count}I', packed, 8)
    ram, pos = bytearray(total), 8 + 4 * count
    edges = [(0, 0)] + zero + [(total, 0)]
    for i in range(count):
        start, end = edges[i][0] + edges[i][1], edges[i + 1][0]
        block = packed[pos:pos + sizes[i]]
        pos += sizes[i]
        if end > start:
            ram[start:end] = lz4.block.decompress(block, uncompressed_size=end - start)
        else:
            assert not block
    assert pos == len(packed) and zlib.crc32(ram) == crc and bytes(ram) == plain
    names = '+'.join(n for n, bit in (('lz4', 1), ('hs', 2), ('sdma', 4)) if flags & bit)
    print(f'fast boot card ok: {names}, {nzero} zero runs, {len(packed):,} bytes unpack to the {total:,}-byte '
          f'image, CRC {crc:#010x}')


def main():
    args = sys.argv[1:]
    if args[:1] == ['--card'] and len(args) == 5:
        check_card(*args[1:])
    elif len(args) == 5:
        dflt, spd, final, plain, assets = args
        compare_startups(dflt, spd, assets)
        check_card(spd, final, plain, assets)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
