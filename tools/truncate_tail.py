#!/usr/bin/env python3
"""Boot-speed experiment: cut the trailing zero region of a built Fuji Xcape card.

The X-T5 SD loader (fujimod stock-selector startup, request ABI 1) streams the
*whole* ffboot.bin into DRAM and CRC-checks it; it has no zero-run / sparse read
(see docs/BOOT_SPEED.md). The file is ~96.7 MB but only the first ~58 MB carries
any non-zero byte, so ~38 MB of pure-zero tail is read for nothing (~1.2 MB/s on
this body => ~30 s wasted).

This cuts ffboot.bin to `bytes` and rewrites the loader request so the loader
reads only that prefix:
  * setup_sd_request.bytes  (marble offset = find(len(ffboot)))  -> new length
  * setup_sd_request.crc32  (that offset + 8)                    -> crc32(prefix)
Nothing else in the loader reads the file length. card_boot is disabled in this
startup, so setup_sd_card_boot.file_size is unused.

WARNING: the loader does NOT zero-fill the cut region; DRAM there keeps whatever
the DDR init left. Safe only if the running firmware (selector 1) does not read
the cut DRAM as zero. This is the on-camera test. Default cut = last non-zero
byte rounded up to 4 KiB.

usage: python tools/truncate_tail.py IN_DIR OUT_DIR [--at HEX]
  IN_DIR/OUT_DIR each hold ffboot.bin + marble_init.bin (FUJIMOD/ copied as-is).
"""
import os, shutil, struct, sys, zlib


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    at = None
    for a in sys.argv[1:]:
        if a.startswith("--at"):
            at = int(a.split("=", 1)[1], 0) if "=" in a else None
    if "--at" in sys.argv:
        at = int(sys.argv[sys.argv.index("--at") + 1], 0)
    in_dir, out_dir = args[0], args[1]
    ff = bytearray(open(os.path.join(in_dir, "ffboot.bin"), "rb").read())
    mi = bytearray(open(os.path.join(in_dir, "marble_init.bin"), "rb").read())

    off = mi.find(struct.pack("<Q", len(ff)))
    assert off >= 0, "ffboot length not found in marble_init (unexpected startup layout)"
    assert struct.unpack_from("<Q", mi, off + 8)[0] == zlib.crc32(ff), \
        "marble crc does not match ffboot: pass a freshly built card"

    last_nz = len(ff) - 1
    while last_nz >= 0 and ff[last_nz] == 0:
        last_nz -= 1
    default_at = (last_nz + 1 + 0xFFF) & ~0xFFF
    n = at if at is not None else default_at
    assert 0 < n <= len(ff) and n % 512 == 0, f"bad cut length {n:#x}"
    if n <= last_nz:
        print(f"WARNING: cut {n:#x} drops non-zero data (last non-zero at {last_nz:#x})")

    ff2 = ff[:n]
    crc = zlib.crc32(ff2)
    struct.pack_into("<Q", mi, off, n)          # setup_sd_request.bytes
    struct.pack_into("<Q", mi, off + 8, crc)    # setup_sd_request.crc32

    os.makedirs(out_dir, exist_ok=True)
    open(os.path.join(out_dir, "ffboot.bin"), "wb").write(ff2)
    open(os.path.join(out_dir, "marble_init.bin"), "wb").write(mi)
    src_fuji = os.path.join(in_dir, "FUJIMOD")
    if os.path.isdir(src_fuji):
        shutil.copytree(src_fuji, os.path.join(out_dir, "FUJIMOD"), dirs_exist_ok=True)
    print(f"ffboot {len(ff)/1e6:.1f} MB -> {n/1e6:.1f} MB  (last non-zero {last_nz:#x})")
    print(f"request.bytes = {n:#x}, request.crc32 = {crc:#010x}")
    print(f"wrote {out_dir}")


if __name__ == "__main__":
    main()
