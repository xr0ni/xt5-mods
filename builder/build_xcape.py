#!/usr/bin/env python3
"""FUJIMOD/XCAPE.BIN from an image-mode build of the mod at the arena (tools/build_mod_sd.sh).

Layout (mod/xt5-core/core.c reads it): header {u32 'XCP1', u32 version 1, u64 base, u32 image bytes,
u32 region bytes, u64 lookup, u32 words, u32 rehook}, then the hook words {u64 address, u32 old, u32 new}
(every manifest word except the menu_registry_lookup override: the core owns that entry), then the
image (region.bin). The core copies the image to base and installs the words. rehook: the offset from base
of the image's fm_core_rehook slot (osd.c), where the core puts its re-check for the section 5 reload; 0 none.

usage: python build_xcape.py MOD_SD_BUILD_DIR OUT_FILE [TARGET] [--emulator]   (TARGET default xt5-431)
--emulator accepts a build made with XCAPE_EMU_OSD=1 (emulator-only OSD drawing); without it such a build is refused.
"""
import hashlib
import json
import os
import struct
import sys

BASE, SIZE, MAX_WORDS = 0x400000, 0xBC000, 64
LOOKUP_ENTRIES = {'xt5-431': 0x12E4B88, 'xt5-432': 0x12E4B88, 'xe5-112': 0x13F2ABC}   # menu_registry_lookup (the core owns it)


def main():
    emulator = '--emulator' in sys.argv
    argv = [a for a in sys.argv[1:] if a != '--emulator']
    build, out = argv[0:2]
    target = argv[2] if len(argv) > 2 else 'xt5-431'
    LOOKUP_ENTRY = LOOKUP_ENTRIES[target]
    manifest = json.load(open(os.path.join(build, 'manifest.json')))
    if manifest.get('emulator_only') and not emulator:
        raise SystemExit('emulator-only build (XCAPE_EMU_OSD=1): not for a camera SD card (pass --emulator for an emulator run)')
    (region,) = manifest['regions']
    image = open(os.path.join(build, region['file']), 'rb').read()
    assert int(region['address'], 16) == BASE and hashlib.sha256(image).hexdigest() == region['sha256']
    assert manifest['target'] == target and len(image) <= SIZE
    (override,) = [o for o in manifest['overrides'] if o['name'] == 'menu_registry_lookup']
    lookup = int(override['address'], 16)
    assert BASE <= lookup < BASE + len(image)
    words = [w for w in manifest['words'] if int(w['address'], 16) != LOOKUP_ENTRY]
    assert len(words) <= MAX_WORDS and len(words) == len(manifest['words']) - 1
    for w in words:
        assert w['kind'] in ('insn', 'bl', 'b', 'word'), w
    table = b''.join(struct.pack('<QII', int(w['address'], 16), int(w['old'], 16), int(w['new'], 16)) for w in words)
    syms = {f[3]: int(f[0], 16) for f in (l.split() for l in open(os.path.join(build, 'mods.sym.txt'))) if len(f) == 4}
    rehook = syms['fm_core_rehook'] - BASE if 'fm_core_rehook' in syms else 0
    assert rehook % 8 == 0 and rehook + 8 <= SIZE, hex(rehook)
    header = struct.pack('<IIQIIQII', 0x31504358, 1, BASE, len(image), SIZE, lookup, len(words), rehook)
    blob = header + table + image
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, 'wb').write(blob)
    print(f'XCAPE.BIN {len(blob)} bytes: image {len(image)} at {BASE:#x}, lookup {lookup:#x}, rehook slot +{rehook:#x}, {len(words)} hook words '
          f'({", ".join(w["name"] for w in words)})')


if __name__ == '__main__':
    main()
