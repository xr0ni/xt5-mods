#!/usr/bin/env python3
"""Read-only inspector for the X-T5 movie geometry and buffer tables.

Kept after the open-gate investigation was parked, so the numbers in
research/xt5-431/opengate-verdict.md can be re-derived from the firmware rather than trusted.

It writes nothing. Point it at the stock ELF or at any built ffboot.bin.

    python tools/opengate_tables.py Y:/.tools/firmware/xt5-431/xt5-431.elf
    python tools/opengate_tables.py build/sd-card/ffboot.bin

Sections:
  geometry   the 3:2 / 16:9 size columns per tier, and whether they are still stock
  pools      per-mode encoder channel sizes, to check a buffer budget
  verdict    the arithmetic that decided the investigation

Background: the encoder CANVAS follows the geometry tables (patchable from the card), but the CAPTURE
WINDOW is fixed at 16:9 and is not reachable from a card, so a 3:2 container ends up letterboxed with 16:9
content. See the verdict document.
"""
import struct
import sys
from pathlib import Path

# ---- addresses (verified against xt5-431.elf, firmware 4.31) --------------------------------------
WIDTH_TABLE = 0x1ACEE28      # qword_1ACEE28: 8 aspect columns per tier, stride 32 B
HEIGHT_TABLE = 0x1ACF188     # qword_1ACF188: same layout
MODE_TO_POOL = 0x333AAC0     # {u32 mode, u32 pool} pairs
POOL_TABLE = 0x331E5E8       # qword_331E5E8[56*pool + 1 + 2*ch] -> per-slot descriptor array
POOL_STRIDE = 56
BLOCK_SIZE_OFF = 24          # within a 48-byte slot descriptor
BYTES_PER_PX = 1.39871       # 30,642,176 / (6240*3510), the body's own encoder bytes per pixel

TIER_NAMES = {0: "L", 1: "M", 2: "S", 3: "6MP", 6: "FHD", 7: "4K", 8: "4K", 9: "4K HQ", 10: "6.2K", 11: "8K"}
CH_NAMES = {7: "a265Ref", 20: "aRAW", 21: "aWorkYC", 22: "aEncYC", 23: "aMVREC"}


class Image:
    """A flat 32-bit view over an ELF's PT_LOAD segments or a raw ffboot.bin (VA == file offset)."""

    def __init__(self, path):
        self.path = Path(path)
        self.raw = self.path.read_bytes()
        self.segments = None
        if self.raw[:4] == b"\x7fELF":
            from elftools.elf.elffile import ELFFile
            import io
            elf = ELFFile(io.BytesIO(self.raw))
            self.segments = sorted((s["p_vaddr"], s["p_filesz"], s["p_offset"])
                                   for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")

    def read(self, va, n):
        if self.segments is None:
            return self.raw[va:va + n] if va + n <= len(self.raw) else None
        for v, sz, o in self.segments:
            if v <= va and va + n <= v + sz:
                return self.raw[o + (va - v):o + (va - v) + n]
        return None

    def u32(self, va):
        b = self.read(va, 4)
        return struct.unpack("<I", b)[0] if b else None

    def u64(self, va):
        b = self.read(va, 8)
        return struct.unpack("<Q", b)[0] if b else None


def geometry(img):
    print("=== geometry tables (aspect 1 = 3:2, aspect 2 = 16:9) ===")
    print("tier  name    aspect 1 (3:2)        aspect 2 (16:9)       ratio a1")
    for tier in range(0, 12):
        w = struct.unpack("<8I", img.read(WIDTH_TABLE + tier * 32, 32))
        h = struct.unpack("<8I", img.read(HEIGHT_TABLE + tier * 32, 32))
        if not any(w) and not any(h):
            continue
        a1 = f"{w[1]}x{h[1]}" if h[1] else "0x0 (unfilled)"
        a2 = f"{w[2]}x{h[2]}" if h[2] else "0x0"
        ratio = f"{w[1]/h[1]:.3f}" if h[1] else "-"
        print(f" {tier:2d}   {TIER_NAMES.get(tier, '?'):6s}  {a1:20s}  {a2:20s}  {ratio}")
    print()
    print("Tiers with no aspect-1 entry have no 3:2 size at all; tiers 7/8/9 (4K) are the only")
    print("video tiers in that state. Filling them makes the CONTAINER 3:2 but not the content.")


def pools(img):
    print("=== encoder channel sizes per pool ===")
    print("pool |  a265Ref (ch7) |  aEncYC (ch22) | note")
    for pool in range(0, 24):
        ref = img.u64(POOL_TABLE + (POOL_STRIDE * pool + 1 + 2 * 7) * 8)
        yc = img.u64(POOL_TABLE + (POOL_STRIDE * pool + 1 + 2 * 22) * 8)
        sizes = []
        for ptr in (ref, yc):
            if not ptr:
                sizes.append(0)
                continue
            d = img.read(ptr + BLOCK_SIZE_OFF, 8)
            sizes.append((struct.unpack("<Q", d)[0] & 0xFFFFFFFF) if d else 0)
        if not sizes[0] and not sizes[1]:
            continue
        note = ""
        if sizes[1] and sizes[1] >= 6240 * 4160 * BYTES_PER_PX and sizes[0] >= 55_800_000:
            note = "could host 6K 3:2"
        print(f" {pool:3d} | {sizes[0]/1048576:9.1f} MiB | {sizes[1]/1048576:9.1f} MiB | {note}")
    print()
    print("No pool carries both an adequate a265Ref and an adequate aEncYC, which is why the 6K")
    print("route of borrowing another pool's budget is closed.")


def mode_map(img):
    print("=== mode -> pool ===")
    for m in range(0, 20):
        pair = img.read(MODE_TO_POOL + m * 8, 8)
        if not pair:
            break
        mode, pool = struct.unpack("<II", pair)
        print(f"  mode {mode:2d} -> pool {pool}")
    print()


def verdict(img):
    print("=== the arithmetic that decided it ===")
    need_6k = 6240 * 4160 * BYTES_PER_PX
    have = img.u64(POOL_TABLE + (POOL_STRIDE * 9 + 1 + 2 * 22) * 8)
    block = 0
    if have:
        d = img.read(have + BLOCK_SIZE_OFF, 8)
        block = struct.unpack("<Q", d)[0] & 0xFFFFFFFF if d else 0
    print(f"  6.2K 3:2  needs {need_6k/1048576:6.2f} MiB per encoder slot")
    print(f"  pool 9 ch22 provides {block/1048576:6.2f} MiB   -> "
          f"{'FITS' if block >= need_6k else 'DOES NOT FIT'}")
    print(f"  4K 3:2 (3840x2560) needs {3840*2560*BYTES_PER_PX/1048576:6.2f} MiB "
          f"-> {'FITS' if block >= 3840*2560*BYTES_PER_PX else 'does not fit'}")
    print()
    print("  4K fits and still letterboxes, because the CAPTURE is 16:9 and the canvas is not.")
    print("  3:2 needs 18% more rows than 16:9 at the same width (4160/3510 = 2560/2160 = 1.185).")


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    img = Image(argv[1])
    geometry(img)
    mode_map(img)
    pools(img)
    verdict(img)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
