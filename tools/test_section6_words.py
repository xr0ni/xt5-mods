#!/usr/bin/env python3
"""Verify every section-6 stock word and FNV-1a routine hash XMOD relies on, at build time.

Section 6 (the lazy UI stream mapped at 0x04E70000, size 0xDD4000) is zero in ffboot.bin because the camera
loads it from internal flash at runtime. In the official update file (.DAT), section 6 is stored at file
offset 0x00F20274 as a bitwise-complemented (XOR 0xFF) method-4 LZ stream.

This script accepts either:
  - an official X-T5 update file (.DAT), checking its SHA-256 against firmware/<target>/target.json and
    decompressing section 6 in memory (via fujimod-decompress if available, or the built-in method-4 decoder);
  - an already decompressed section-6 stream file (0xDD4000 bytes, e.g. stream-00f20274.bin).

Every expected word and FNV-1a 64-bit hash is parsed directly from the C/header sources so source and test
can never drift:
  1. mod/xt5-setup-category/og_words.c   -- 4 og_play[] playback table words
  2. mod/xt5-setup-category/og_label.c   -- 6 OPEN GATE label words (2 crop BL sites + 4 helper words)
  3. firmware/<target>/fm_target.h       -- FM_GUI_FLUSH_ADDR / WORDS / FNV (osd.c repaint check)
  4. mod/xt5-setup-category/menu.c       -- FONT_MEASURE_FNV and FONT_RASTER_FNV (camera font engine)

Usage:
    python3 tools/test_section6_words.py [--target xt5-431|xt5-432] path/to/update.dat
    python3 tools/test_section6_words.py [--target xt5-431|xt5-432] path/to/stream-00f20274.bin
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SEC6_BASE = 0x04E70000
SEC6_SIZE = 0x00DD4000
DAT_SEC6_OFFSET = 0x00F20274
INV_TABLE = bytes(b ^ 0xFF for b in range(256))


def decode_method4(inv: bytes) -> bytes:
    """Pure-Python decoder for Fujifilm method-4 LZ streams (already XOR-0xFF inverted)."""
    if len(inv) < 20:
        raise ValueError("method-4 stream shorter than 20-byte header")
    unpacked, packed, pages, page_size, method = struct.unpack_from("<5I", inv, 0)
    if page_size != 0x4000 or method != 4:
        raise ValueError(f"unexpected method-4 header: page_size=0x{page_size:x} method={method}")
    if packed < 20 or packed > len(inv) or pages != (packed + 0x3FFF) // 0x4000:
        raise ValueError(f"invalid method-4 extent: packed=0x{packed:x} pages={pages} avail=0x{len(inv):x}")
    out = bytearray(unpacked)
    pos = 20
    opos = 0
    while pos < packed:
        cmd = inv[pos]
        pos += 1
        if cmd < 0x80:
            if cmd == 0 or pos + cmd > packed or opos + cmd > unpacked:
                raise ValueError(f"invalid method-4 literal at 0x{pos - 1:x}")
            out[opos:opos + cmd] = inv[pos:pos + cmd]
            pos += cmd
            opos += cmd
        else:
            if pos >= packed:
                raise ValueError(f"truncated method-4 match at 0x{pos - 1:x}")
            second = inv[pos]
            pos += 1
            dist = ((cmd & 0x7F) << 4) | (second >> 4)
            length = second & 0x0F
            if dist == 0 or dist > opos or length == 0 or opos + length > unpacked:
                raise ValueError(f"invalid method-4 match at 0x{pos - 2:x}")
            start = opos - dist
            if dist >= length:
                out[opos:opos + length] = out[start:start + length]
            elif dist == 1:
                out[opos:opos + length] = bytes([out[start]]) * length
            else:
                for i in range(length):
                    out[opos + i] = out[start + i]
            opos += length
    if opos != unpacked:
        raise ValueError(f"method-4 decoded 0x{opos:x} bytes, expected 0x{unpacked:x}")
    return bytes(out)


def load_section6(path: Path, target_json: Path, decompress_bin: str | None) -> tuple[bytes, int]:
    """Return (section6_bytes, sha_failures). Verifies firmware_sha256 when reading an update .DAT."""
    raw = path.read_bytes()
    if len(raw) == SEC6_SIZE:
        return raw, 0

    if len(raw) <= DAT_SEC6_OFFSET + 20:
        raise SystemExit(f"{path}: neither a {SEC6_SIZE:#x}-byte section-6 stream nor an update .DAT")

    sha_fail = 0
    want_sha = json.loads(target_json.read_text(encoding="utf-8")).get("firmware_sha256", "").lower()
    got_sha = hashlib.sha256(raw).hexdigest().lower()
    if want_sha and got_sha != want_sha:
        print(f"  FAIL update SHA-256: got {got_sha[:16]}…, target {target_json.parent.name} expects {want_sha[:16]}…")
        sha_fail += 1
    else:
        print(f"  OK   update SHA-256 matches {target_json.parent.name} ({got_sha[:16]}…)")

    hdr_inv = raw[DAT_SEC6_OFFSET:DAT_SEC6_OFFSET + 20].translate(INV_TABLE)
    unpacked, packed, _, page_size, method = struct.unpack_from("<5I", hdr_inv, 0)
    if page_size != 0x4000 or method != 4 or DAT_SEC6_OFFSET + packed > len(raw):
        raise SystemExit(f"{path}: no method-4 section-6 stream at 0x{DAT_SEC6_OFFSET:x}")
    inv = raw[DAT_SEC6_OFFSET:DAT_SEC6_OFFSET + packed].translate(INV_TABLE)

    dec_tool = decompress_bin or os.environ.get("FUJIMOD_DECOMPRESS") or shutil.which("fujimod-decompress")
    if dec_tool and Path(dec_tool).is_file():
        res = subprocess.run([dec_tool], input=inv, capture_output=True)
        if res.returncode != 0:
            raise SystemExit(f"{dec_tool} failed: {res.stderr.decode(errors='replace').strip()}")
        stream = res.stdout
    else:
        stream = decode_method4(inv)

    if len(stream) != unpacked or len(stream) != SEC6_SIZE:
        raise SystemExit(f"decompressed section 6 is 0x{len(stream):x} bytes, expected 0x{SEC6_SIZE:x}")
    return stream, sha_fail


def fnv1a64(stream: bytes, va: int, words: int) -> int:
    off = va - SEC6_BASE
    h = 0xCBF29CE484222325
    for b in stream[off:off + words * 4]:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def parse_define(text: str, name: str) -> int:
    m = re.search(rf"#define\s+{re.escape(name)}\s+(0x[0-9a-fA-F]+|\d+)(?:u|ul|ull|U|UL|ULL)?\b", text)
    if not m:
        raise SystemExit(f"missing #define {name}")
    return int(m.group(1), 0)


def parse_og_play(text: str) -> list[tuple[int, int, int]]:
    body = text[text.index("og_play["):]
    body = body[:body.index("};")]
    out = []
    for m in re.finditer(r"\{\s*(0x[0-9a-fA-F]+)u?\s*,\s*(0x[0-9a-fA-F]+)u?\s*,\s*(0x[0-9a-fA-F]+)u?\s*\}", body):
        out.append((int(m.group(1), 16), int(m.group(2), 16), int(m.group(3), 16)))
    return out


def parse_og_label(text: str) -> tuple[list[tuple[int, int, str]], int]:
    crop_lcd = parse_define(text, "OG_CROP_LCD")
    crop_lcd_w = parse_define(text, "OG_CROP_LCD_W")
    crop_evf = parse_define(text, "OG_CROP_EVF")
    crop_evf_w = parse_define(text, "OG_CROP_EVF_W")
    crop_idx = parse_define(text, "OG_CROP_INDEX")
    movie_is = parse_define(text, "OG_MOVIE_IS")
    syms = {"OG_CROP_INDEX": crop_idx, "OG_MOVIE_IS": movie_is}

    body = text[text.index("og_label_stock[]"):]
    body = body[:body.index("};")]
    items: list[tuple[int, int, str]] = [
        (crop_lcd, crop_lcd_w, "og_label LCD bl crop_index"),
        (crop_evf, crop_evf_w, "og_label EVF bl crop_index"),
    ]
    for m in re.finditer(r"\{\s*([A-Z0-9_]+)(?:\s*\+\s*(0x[0-9a-fA-F]+|\d+))?\s*,\s*(0x[0-9a-fA-F]+)u?\s*\}", body):
        base = syms[m.group(1)]
        add = int(m.group(2), 0) if m.group(2) else 0
        items.append((base + add, int(m.group(3), 16), f"og_label_stock {m.group(1)}+{add:#x}"))
    return items, crop_idx


def parse_font_checks(text: str) -> list[tuple[int, int, int, str]]:
    fnvs = {
        "FONT_MEASURE_FNV": parse_define(text, "FONT_MEASURE_FNV"),
        "FONT_RASTER_FNV": parse_define(text, "FONT_RASTER_FNV"),
    }
    out = []
    for m in re.finditer(r"code_matches\(\s*(0x[0-9a-fA-F]+)u?\s*,\s*(\d+)\s*,\s*(FONT_[A-Z_]+_FNV)\s*\)", text):
        out.append((int(m.group(1), 16), int(m.group(2)), fnvs[m.group(3)], f"menu.c {m.group(3)}"))
    return out


def bl_target(pc: int, word: int) -> int | None:
    if (word & 0xFC000000) != 0x94000000:
        return None
    off = word & 0x03FFFFFF
    if off & 0x02000000:
        off -= 0x04000000
    return pc + off * 4


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Verify XMOD section-6 words and FNV-1a hashes.")
    ap.add_argument("--target", default=os.environ.get("XCAPE_TARGET", "xt5-431"),
                    help="firmware target under firmware/ (default: $XCAPE_TARGET or xt5-431)")
    ap.add_argument("--decompress", default=None,
                    help="optional path to fujimod-decompress (falls back to pure Python)")
    ap.add_argument("input", help="path to official update .DAT or decompressed section-6 stream")
    args = ap.parse_args(argv[1:])

    tgt_dir = REPO / "firmware" / args.target
    if not tgt_dir.is_dir():
        raise SystemExit(f"unknown target {args.target!r}: {tgt_dir} not found")

    print(f"section-6 check ({args.target}): {Path(args.input).name}")
    stream, fail = load_section6(Path(args.input), tgt_dir / "target.json", args.decompress)

    def u32(va: int) -> int:
        off = va - SEC6_BASE
        if not (0 <= off and off + 4 <= len(stream)):
            raise ValueError(f"0x{va:08X} outside section 6")
        return struct.unpack_from("<I", stream, off)[0]

    # 1. og_play[] (4 words in og_words.c)
    og_play = parse_og_play((REPO / "mod" / "xt5-setup-category" / "og_words.c").read_text(encoding="utf-8"))
    if len(og_play) != 4:
        print(f"  FAIL og_play: expected 4 entries, parsed {len(og_play)}")
        fail += 1
    for va, stock, patched in og_play:
        got = u32(va)
        ok = got == stock and stock != patched
        if not ok:
            fail += 1
        print(f"  {'OK  ' if ok else 'FAIL'} 0x{va:08X} = 0x{got:08X} (expect 0x{stock:08X} -> 0x{patched:08X}) [og_play]")

    # 2. og_label.c (6 words: 2 crop BL sites + 4 helper words)
    label_words, crop_idx = parse_og_label(
        (REPO / "mod" / "xt5-setup-category" / "og_label.c").read_text(encoding="utf-8")
    )
    if len(label_words) != 6:
        print(f"  FAIL og_label: expected 6 entries, parsed {len(label_words)}")
        fail += 1
    for va, want, label in label_words:
        got = u32(va)
        ok = got == want
        extra = ""
        if "bl crop_index" in label:
            tgt = bl_target(va, got)
            ok = ok and (tgt == crop_idx)
            extra = f" -> bl 0x{tgt:08X}" if tgt is not None else " -> not a BL"
        if not ok:
            fail += 1
        print(f"  {'OK  ' if ok else 'FAIL'} 0x{va:08X} = 0x{got:08X}{extra} (expect 0x{want:08X}) [{label}]")

    # 3. GUI flush FNV-1a 64 (fm_target.h / osd.c) and camera font engine FNV-1a 64 (menu.c)
    fm_text = (tgt_dir / "fm_target.h").read_text(encoding="utf-8")
    fnv_checks = [
        (
            parse_define(fm_text, "FM_GUI_FLUSH_ADDR"),
            parse_define(fm_text, "FM_GUI_FLUSH_WORDS"),
            parse_define(fm_text, "FM_GUI_FLUSH_FNV"),
            f"{args.target}/fm_target.h FM_GUI_FLUSH_FNV",
        )
    ]
    fnv_checks.extend(
        parse_font_checks((REPO / "mod" / "xt5-setup-category" / "menu.c").read_text(encoding="utf-8"))
    )
    if len(fnv_checks) != 3:
        print(f"  FAIL FNV checks: expected 3 routines, parsed {len(fnv_checks)}")
        fail += 1
    for va, nwords, want_fnv, label in fnv_checks:
        got_fnv = fnv1a64(stream, va, nwords)
        ok = got_fnv == want_fnv
        if not ok:
            fail += 1
        print(f"  {'OK  ' if ok else 'FAIL'} 0x{va:08X} ({nwords:3d}w) FNV-1a = 0x{got_fnv:016x} "
              f"(expect 0x{want_fnv:016x}) [{label}]")

    print()
    if fail:
        print(f"RESULT: {fail} FAILED")
        return 1
    print(f"RESULT: ALL PASS ({len(og_play) + len(label_words)} section-6 words + {len(fnv_checks)} FNV-1a routines)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
