#!/usr/bin/env python3
"""FUJIMOD/XCAPE.BIN from an image-mode build of the mod at the arena (tools/build_mod_sd.sh).

Layout (mod/xt5-core/core.c reads it): header {u32 'XCP1', u32 version 1, u64 base, u32 image bytes,
u32 region bytes, u64 lookup, u32 words, u32 0}, then the hook words {u64 address, u32 old, u32 new}
(every manifest word except the menu_registry_lookup override: the core owns that entry), then the
image (region.bin). The core copies the image to base and installs the words.

usage: python build_xcape.py MOD_SD_BUILD_DIR OUT_FILE
"""
import hashlib
import json
import os
import struct
import sys

BASE, SIZE, MAX_WORDS, LOOKUP_ENTRY = 0x400000, 0xBC000, 64, 0x12E4B88


def main():
    build, out = sys.argv[1:3]
    manifest = json.load(open(os.path.join(build, 'manifest.json')))
    (region,) = manifest['regions']
    image = open(os.path.join(build, region['file']), 'rb').read()
    assert int(region['address'], 16) == BASE and hashlib.sha256(image).hexdigest() == region['sha256']
    assert manifest['target'] == 'xt5-431' and len(image) <= SIZE
    (override,) = [o for o in manifest['overrides'] if o['name'] == 'menu_registry_lookup']
    lookup = int(override['address'], 16)
    assert BASE <= lookup < BASE + len(image)
    words = [w for w in manifest['words'] if int(w['address'], 16) != LOOKUP_ENTRY]
    assert len(words) <= MAX_WORDS and len(words) == len(manifest['words']) - 1
    for w in words:
        assert w['kind'] in ('insn', 'bl', 'b', 'word'), w
    table = b''.join(struct.pack('<QII', int(w['address'], 16), int(w['old'], 16), int(w['new'], 16)) for w in words)
    header = struct.pack('<IIQIIQII', 0x31504358, 1, BASE, len(image), SIZE, lookup, len(words), 0)
    blob = header + table + image
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, 'wb').write(blob)
    print(f'XCAPE.BIN {len(blob)} bytes: image {len(image)} at {BASE:#x}, lookup {lookup:#x}, {len(words)} hook words '
          f'({", ".join(w["name"] for w in words)})')


if __name__ == '__main__':
    main()
