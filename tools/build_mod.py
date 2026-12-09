#!/usr/bin/env python3
"""Standalone AArch64 mod builder for Fuji Xcape.

Replaces the x70view `decomp.tools.mod` toolchain for this repo's two mods, so the
project builds from source with only clang + ld.lld + llvm-nm/objdump on PATH (no WSL,
no x70view). It compiles the mod's C/asm, links it at a fixed address with the firmware
stock symbols resolved from firmware/<target>/symbols.tsv, reads the hooks the macros in
x70mod.h emit (.x70mod.hooks), and writes the artifacts the builder/ scripts consume:
region.bin, manifest.json, mods.sym.txt, mods.dis, and (card mode) ram-patches.json.

The hook encoding and link script are ported from x70view decomp/tools/mod_aarch64.py
(branch/veneer/verify_elf). Only the kinds this project uses are supported: BL(1), B(2),
WORD(3), OVERRIDE(4), INSN(5). Everything downstream reads from each manifest word is
{address, old, new, kind, name}; regions, overrides{name,address}, target, mode.

usage: build_mod.py --mod DIR --target-dir DIR --firmware FFBOOT --mode image|card
                    --region BASE:SIZE --color-include DIR --out DIR
"""
import argparse
import csv
import hashlib
import io
import json
import os
import struct
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from elftools.elf.elffile import ELFFile

# Ported verbatim from mod_aarch64.py so the objects match the stock toolchain's ABI.
COMPILE_FLAGS = (
    "--target=aarch64-none-elf", "-march=armv8-a", "-ffixed-x18", "-O1",
    "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-pic",
    "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-mno-outline-atomics",
    "-ffp-contract=off", "-ffunction-sections", "-fdata-sections", "-mstrict-align",
    "-Wno-gnu-folding-constant",
)
HOOKS_BASE = 0x7F000000
RECORD = struct.Struct("<IIQQQQ")   # aarch64 hook record v2: kind,reserved,address,value,expected,name
KINDS = {1: "bl", 2: "b", 3: "word", 4: "override", 5: "insn"}
# Symbols the link script defines itself; never resolved from the ledger.
LINKER_SYMBOLS = {"__x70mod_region_start", "__x70mod_region_end", "__x70mod_shared_start",
                  "__x70mod_shared_end", "__x70mod_rodata_end", "__mod_end",
                  "__x70_canvas_filters_start", "__x70_canvas_filters_end"}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def tool(name):
    """clang/lld/llvm tool path (env override e.g. CLANG=..., LD_LLD=..., LLVM_NM=...).

    Resolved with shutil.which so Windows finds ld.lld.exe (the dot in "ld.lld" otherwise
    reads as an extension and the .exe is never appended)."""
    env = {"clang": "CLANG", "ld.lld": "LD_LLD", "llvm-nm": "LLVM_NM",
           "llvm-objdump": "LLVM_OBJDUMP"}[name]
    override = os.environ.get(env)
    if override:
        return override
    return shutil.which(name) or (shutil.which(name + ".exe") if os.name == "nt" else None) or name


def run(args):
    proc = subprocess.run(args, capture_output=True, text=True)
    if proc.returncode:
        sys.stderr.write(proc.stdout + proc.stderr)
        raise SystemExit(f"command failed ({proc.returncode}): {args[0]} ...")
    return proc.stdout


def branch(site, destination, link=False):
    delta = destination - site
    if site % 4 or destination % 4 or not -(1 << 27) <= delta < (1 << 27):
        raise ValueError(f"branch {site:#x}->{destination:#x} out of range/alignment")
    return (0x94000000 if link else 0x14000000) | ((delta // 4) & 0x3ffffff)


def direct_call_target(word, site):
    """The destination of an A64 direct BL word, else None."""
    if word & 0xfc000000 != 0x94000000:
        return None
    offset = word & 0x3ffffff
    return site + 4 * (offset - (1 << 26) if offset & (1 << 25) else offset)


def resolve_call(record, rows, firmware):
    """X70_HOOK_CALL: the Nth direct BL from a ledger caller to the callee (record.expected).

    record.address is the caller symbol + N (so address - caller_start = N); record.expected is
    the callee address. Returns the site info; the call becomes a plain BL there. Ported from
    x70view mod_aarch64.resolve_call."""
    def is_function(row):
        return row["kind"] == "function" and row["end"]
    callees = [name for name, row in rows.items()
               if is_function(row) and int(row["address"], 0) == record["expected"]]
    if len(callees) != 1:
        raise SystemExit(f"CALL {record['name']}: callee {record['expected']:#x} is not one ledger function")
    callee = callees[0]
    candidates = []
    for name, row in rows.items():
        if not is_function(row):
            continue
        start, end = int(row["address"], 0), int(row["end"], 0)
        ordinal = record["address"] - start
        if not 1 <= ordinal <= (end - start) // 4:
            continue
        body = firmware[start:end]
        if row["sha256"] and sha(body) != row["sha256"]:
            raise SystemExit(f"CALL {record['name']}: unverified ledger extent {name}")
        sites = [start + off for off in range(0, len(body) - 3, 4)
                 if direct_call_target(int.from_bytes(body[off:off + 4], "little"),
                                       start + off) == record["expected"]]
        if ordinal <= len(sites):
            candidates.append(dict(caller=name, callee=callee, ordinal=ordinal,
                                   count=len(sites), address=hex(sites[ordinal - 1])))
    if len(candidates) != 1:
        raise SystemExit(f"CALL {record['name']}: no single ledger caller has BL "
                         f"#{record['address']:#x} to {callee}")
    return candidates[0]


def read_ledger(path):
    rows = {}
    with open(path, newline="") as stream:
        for row in csv.DictReader(stream, delimiter="\t"):
            if row["name"] in rows:
                raise SystemExit(f"duplicate ledger name {row['name']}")
            rows[row["name"]] = row
    return rows


def generate_api_header(rows):
    """api.h: one C declaration per ledger row that has a signature, so mod C calls stock
    functions/data by name with compile-time type checking. The address is still defsym'd and
    hash-verified at link time (resolve_stock). One source of truth: the ledger. Mirrors
    x70view's api.generated.h discipline (GENERATIONS.md), standalone."""
    lines = ["/* GENERATED from firmware/<target>/symbols.tsv by build_mod.py. Do not edit.",
             "   Edit the ledger's `signature` column and rebuild. */",
             "#ifndef FM_API_H", "#define FM_API_H",
             "#include <stdint.h>", "#include <stddef.h>", ""]
    for name, row in rows.items():
        sig = row.get("signature", "").strip()
        if not sig or name in LINKER_SYMBOLS:
            continue
        lines.append(sig + ("" if sig.endswith(";") else ";"))
    lines += ["", "#endif", ""]
    return "\n".join(lines)


def resolve_libs(lib_root, names, seen=None, order=None):
    """Ordered unique vendored libs for `names`, dependencies first. A lib is lib_root/<name>
    with a lib.json {sources, flags, libs}; `name` may be a path like "menu/edit-shadow"."""
    seen = seen if seen is not None else set()
    order = order if order is not None else []
    for name in names:
        if name in seen:
            continue
        seen.add(name)
        meta_path = lib_root / name / "lib.json"
        if not meta_path.exists():
            continue   # non-vendored lib (e.g. header-only "color" via --color-include)
        meta = json.loads(meta_path.read_text())
        resolve_libs(lib_root, meta.get("libs", []), seen, order)   # deps first
        order.append((lib_root / name, meta))
    return order


def compile_libs(libs, includes, out_dir):
    """Compile every vendored lib's sources with its own flags; returns (objects, include_dirs)."""
    inc_dirs = [d / "include" for d, _ in libs if (d / "include").is_dir()]
    objects = []
    for lib_dir, meta in libs:
        arch = (meta.get("flags", "") + " "
                + (meta.get("architecture_flags", {}) or {}).get("aarch64", "")).split()
        for source in meta.get("sources", []):
            obj = out_dir / f"lib_{lib_dir.name}_{Path(source).stem}.o"
            run([tool("clang"), *COMPILE_FLAGS, *arch,
                 *(arg for inc in [*inc_dirs, *includes] for arg in ("-I", str(inc))),
                 "-c", str(lib_dir / source), "-o", str(obj)])
            objects.append(obj)
    return objects, inc_dirs


def emulator_only():
    return os.environ.get("XCAPE_EMU_OSD", "").lower() in ("1", "true", "yes", "on")


def compile_objects(mod_dir, flags, includes, out_dir):
    meta = json.loads((mod_dir / "mod.json").read_text())
    arch_flags = (meta.get("flags", "") + " "
                  + (meta.get("architecture_flags", {}) or {}).get("aarch64", "")).split()
    # Optional per-source extra flags (mod.json "file_flags": {"tone_fx.c": "-O2"}), appended AFTER the
    # shared flags so a per-file -O2 overrides the global -Os for a hot pixel loop. clang takes the last -O.
    file_flags = meta.get("file_flags", {}) or {}
    # On-card DIAG/ATLAS/RBANK diagnostic subsystem: off by default (clean release), on with env XCAPE_DIAG=1.
    diag_flag = "-DFM_DIAG=1" if os.environ.get("XCAPE_DIAG", "").lower() in ("1", "true", "yes", "on") else "-DFM_DIAG=0"
    # Emulator-only OSD drawing (osd.c FM_EMU_OSD), on with env XCAPE_EMU_OSD=1: never for a camera's SD card.
    if emulator_only():
        diag_flag += " -DFM_EMU_OSD=1"
    diag_flag = diag_flag.split()
    objects = []
    for source in meta["sources"]:
        src = mod_dir / source
        obj = out_dir / (Path(source).stem + ".o")
        extra = file_flags.get(source, "").split()
        run([tool("clang"), *COMPILE_FLAGS, *arch_flags, *diag_flag, *extra,
             *(arg for inc in includes for arg in ("-I", str(inc))),
             "-c", str(src), "-o", str(obj)])
        objects.append(obj)
    return meta, objects


def undefined_and_defined(objects):
    """Global symbols referenced but not defined by any object, and those defined."""
    referenced, defined = set(), set()
    for obj in objects:
        elf = ELFFile(io.BytesIO(obj.read_bytes()))
        for sym in elf.get_section_by_name(".symtab").iter_symbols():
            if sym["st_info"]["bind"] == "STB_LOCAL" or not sym.name:
                continue
            if sym["st_shndx"] == "SHN_UNDEF":
                referenced.add(sym.name)
            else:
                defined.add(sym.name)
    return referenced - defined, defined


def resolve_stock(names, rows, firmware):
    """Defsym lines for referenced stock symbols, verifying each ledger extent's bytes."""
    provided, pinned = [], []
    for name in sorted(names):
        if name in LINKER_SYMBOLS:
            continue
        row = rows.get(name)
        if row is None:
            raise SystemExit(f"unresolved symbol not in ledger: {name}")
        address = int(row["address"], 0)
        if row["kind"] == "bss" or not row["end"]:
            provided.append(f"{name} = {address:#x};")
            pinned.append(dict(name=name, address=hex(address)))
            continue
        end = int(row["end"], 0)
        body = firmware[address:end]
        if end <= address or (row["sha256"] and sha(body) != row["sha256"]):
            raise SystemExit(f"unverified ledger extent {name} ({address:#x})")
        provided.append(f"{name} = {address:#x};")
        pinned.append(dict(name=name, address=hex(address), sha256=row["sha256"]))
    return provided, pinned


def link_script(base, capacity, provided, objects, card_bss=None):
    """The AArch64 link script (ported from mod_aarch64.plan_link).

    card_bss=(addr,size): card mode places .bss in that separate RAM (the loader zeroes it) and
    defines __card_bss_end at its end, so the loaded region.bin holds only code/rodata/data. In
    image mode (card_bss=None) .bss stays inside the region, laid out and shipped as zeros."""
    hooks = " ".join(f'KEEP("{o}"(.x70mod.hooks))' for o in objects)
    # bss by alignment, largest first: a 4 KB-aligned buffer (plane_alias.c l2_copy) then leaves no padding gap
    region_bss = "" if card_bss else ".bss : { *(SORT_BY_ALIGNMENT(.bss .bss.*)) *(COMMON) } :region"
    if card_bss:
        bss_addr, bss_size = card_bss
        card = ["__mod_end = .;",
                f". = {bss_addr:#x};",
                ".card_bss (NOLOAD) : { *(.bss .bss.* COMMON) . = ALIGN(4); __card_bss_end = .; }",
                f'ASSERT(__card_bss_end <= {bss_addr + bss_size:#x}, "card_bss overflow")']
    else:
        card = ["__mod_end = .;"]
    return "\n".join([
        "OUTPUT_FORMAT(elf64-littleaarch64)", *provided,
        "PHDRS { region PT_LOAD; tables PT_LOAD; }", "SECTIONS {",
        f". = {base:#x};",
        ".text : { __x70mod_region_start = .; KEEP(*(.text.x70mod_runtime)) *(.text .text.*) } :region",
        ".rodata : { . = ALIGN(8); __x70_canvas_filters_start = .;"
        " KEEP(*(SORT_BY_NAME(.x70mod.canvas_filters.*))) __x70_canvas_filters_end = .;"
        " *(.rodata .rodata.*) __x70mod_rodata_end = .; } :region",
        ".data : { *(.data .data.*) } :region",
        ".got : { *(.got .got.*) } :region",
        *([region_bss] if region_bss else []),
        ".x70mod.shared : { __x70mod_shared_start = .; *(.x70mod.shared .x70mod.shared.*)"
        " __x70mod_shared_end = .; } :region",
        *card, "__x70mod_region_end = .;",
        f'ASSERT(__mod_end <= {base + capacity:#x}, "mod arena overflow")',
        f".x70mod.hooks {HOOKS_BASE:#x} : {{ {hooks} }} :tables",
        ".x70mod.strings : { KEEP(*(.x70mod.strings)) } :tables",
        ".x70mod.hook_phases 0 (INFO) : { KEEP(*(.x70mod.hook_phases)) }",
        "/DISCARD/ : { *(.comment .note* .eh_frame*) }", "}", ""])


def read_hooks(elf):
    """Hook records from the linked ELF, each a dict {kind, address, value, expected, name}."""
    hooks = elf.get_section_by_name(".x70mod.hooks")
    strings = elf.get_section_by_name(".x70mod.strings")
    if hooks is None:
        return []
    data = hooks.data()
    sdata = strings.data() if strings is not None else b""
    saddr = strings["sh_addr"] if strings is not None else 0
    records = []
    for off in range(0, len(data), RECORD.size):
        kind, reserved, address, value, expected, pointer = RECORD.unpack_from(data, off)
        at = pointer - saddr
        if reserved or not 0 <= at < len(sdata) or b"\0" not in sdata[at:]:
            raise SystemExit("invalid hook metadata")
        name = sdata[at:].split(b"\0", 1)[0].decode()
        records.append(dict(kind=kind, address=address, value=value, expected=expected, name=name))
    return records


def symbol_table(elf):
    out = {}
    for sym in elf.get_section_by_name(".symtab").iter_symbols():
        if sym.name and sym["st_shndx"] != "SHN_UNDEF":
            out[sym.name] = sym["st_value"]
    return out


def encode_words(records, rows, firmware, syms):
    """Compute the manifest hook words and the override placements."""
    words, overrides = [], []
    for record in records:
        if record["kind"] == 8:                         # CALL: resolve to a BL at the Nth call site
            site_info = resolve_call(record, rows, firmware)
            record["address"] = int(site_info["address"], 16)
            record["kind"] = 1
        kind, site, destination, expected, name = (
            record[k] for k in ("kind", "address", "value", "expected", "name"))
        if kind not in KINDS:
            raise SystemExit(f"unsupported hook kind {kind} ({name})")
        if kind == 4:                                   # override: site is the stock function
            row = rows.get(name)
            if row is None or row["kind"] != "function":
                raise SystemExit(f"override {name} needs a ledger function")
            site = int(row["address"], 0)
            end = int(row["end"], 0)
            if row["sha256"] and sha(firmware[site:end]) != row["sha256"]:
                raise SystemExit(f"override ledger hash mismatch {name}")
            overrides.append(dict(name=name, address=hex(destination)))
        if site % 4:
            raise SystemExit(f"unaligned hook site {name}")
        old = int.from_bytes(firmware[site:site + 4], "little")
        if kind in (1, 2) and old & 0xfc000000 != (0x94000000 if kind == 1 else 0x14000000):
            raise SystemExit(f"{site:#x}: expected direct {'BL' if kind == 1 else 'B'} ({name})")
        if kind in (3, 5) and old != expected:
            raise SystemExit(f"{site:#x}: expected {expected:#x}, stock {old:#x} ({name})")
        new = branch(site, destination, kind == 1) if kind in (1, 2, 4, 5) else destination
        if kind == 3 and new > 0xffffffff:
            raise SystemExit("WORD value exceeds u32")
        words.append(dict(address=hex(site), old=hex(old & 0xffffffff), new=hex(new & 0xffffffff),
                          kind=KINDS[kind], name=name))
    if len({w["address"] for w in words}) != len(words):
        raise SystemExit("conflicting hook words")
    return words, overrides


def region_image(elf, base, capacity):
    """The loaded image bytes [base, base+used): every allocated section laid at its address."""
    used, placed = 0, []
    for section in elf.iter_sections():
        if not section["sh_flags"] & 0x2:              # SHF_ALLOC
            continue
        addr, size = section["sh_addr"], section["sh_size"]
        if not base <= addr < base + capacity or not size:
            continue
        if addr + size - base > capacity:
            raise SystemExit("linked section exceeds arena")
        used = max(used, addr + size - base)
        if section["sh_type"] != "SHT_NOBITS":
            placed.append((addr - base, section.data()))
    data = bytearray(used)
    for offset, blob in placed:
        data[offset:offset + len(blob)] = blob
    return bytes(data), used


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mod", required=True, type=Path)
    ap.add_argument("--target-dir", required=True, type=Path)   # firmware/<target> (symbols.tsv)
    ap.add_argument("--firmware", required=True, type=Path)     # stock ffboot.bin
    ap.add_argument("--mode", required=True, choices=("image", "card"))
    ap.add_argument("--region", required=True)                  # BASE:SIZE (hex)
    ap.add_argument("--color-include", type=Path)               # lib/color/include (fm_color.h)
    ap.add_argument("--card-bss")                               # card mode: BASE:SIZE for .bss (card_bss RAM)
    ap.add_argument("--target-name", default="xt5-431")
    ap.add_argument("--out", required=True, type=Path)
    args = ap.parse_args()

    base, capacity = (int(x, 16) for x in args.region.split(":"))
    # Image mode: 16 KiB (a RAM arena). Card mode: 16 bytes, like x70view's card_region contract (the
    # X-E5 1.12 card region is 0x03108380, a 16-byte-aligned slice of an unused routine).
    if base % (0x10 if args.mode == "card" else 0x4000) or capacity <= 0:
        raise SystemExit("AArch64 region base must be 16 KiB aligned (image) or 16-byte aligned (card)")
    firmware = args.firmware.read_bytes()
    rows = read_ledger(args.target_dir / "symbols.tsv")
    vendored_include = Path(__file__).resolve().parent.parent / "toolchain" / "include"
    includes = [args.mod, args.target_dir, vendored_include]   # target_dir: fm_target.h
    if args.color_include:
        includes.append(args.color_include)

    args.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        gen_dir = tmp / "gen"
        gen_dir.mkdir()
        (gen_dir / "api.h").write_text(generate_api_header(rows))
        (args.out / "api.h").write_text(generate_api_header(rows))   # inspectable copy
        mod_meta = json.loads((args.mod / "mod.json").read_text())
        libs = resolve_libs(Path(__file__).resolve().parent.parent / "lib", mod_meta.get("libs", []))
        lib_objects, lib_includes = compile_libs(libs, [gen_dir, *includes], tmp)
        meta, objects = compile_objects(args.mod, COMPILE_FLAGS,
                                        [gen_dir, *lib_includes, *includes], tmp)
        objects = objects + lib_objects
        referenced, _ = undefined_and_defined(objects)
        provided, pinned = resolve_stock(referenced, rows, firmware)
        card_bss = tuple(int(x, 16) for x in args.card_bss.split(":")) if args.card_bss else None
        script = tmp / "mods.ld"
        script.write_text(link_script(base, capacity, provided, [str(o) for o in objects], card_bss))
        elf_path = args.out / "mods.elf"
        run([tool("ld.lld"), "--emit-relocs", "-T", str(script), "--gc-sections",
             "--pic-veneer", f"--entry={base:#x}", "-o", str(elf_path), *map(str, objects)])

        with open(elf_path, "rb") as stream:
            elf = ELFFile(stream)
            records = read_hooks(elf)
            syms = symbol_table(elf)
            words, overrides = encode_words(records, rows, firmware, syms)
            image, used = region_image(elf, base, capacity)

    (args.out / "region.bin").write_bytes(image)
    nm = run([tool("llvm-nm"), "-S", str(elf_path)])
    (args.out / "mods.sym.txt").write_text("".join(sorted(nm.splitlines(keepends=True))))
    (args.out / "mods.dis").write_text(
        run([tool("llvm-objdump"), "-d", "--no-show-raw-insn", str(elf_path)]))

    manifest = dict(
        target=args.target_name, mode=args.mode, arch="aarch64", abi="aapcs64-lp64-le",
        **({"emulator_only": True} if emulator_only() else {}),
        hook_record_version=2,
        region=dict(address=hex(base), size=hex(capacity), used=hex(used), alignment=0x4000),
        regions=[dict(address=hex(base), size=len(image), file="region.bin", sha256=sha(image))],
        words=words, overrides=overrides, stock_symbols=pinned,
        mods=[dict(name=meta["name"], flags=meta.get("flags", ""))], libs=meta.get("libs", []))
    (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    if args.mode == "card":
        patches = dict(
            words=[dict(address=int(w["address"], 16), old=int(w["old"], 16), new=int(w["new"], 16))
                   for w in words],
            payloads=[dict(address=base, file="region.bin", sha256=sha(image),
                           replaces=sha(firmware[base:base + len(image)]))])
        (args.out / "ram-patches.json").write_text(json.dumps(patches, indent=2) + "\n")

    print(f"{meta['name']}: {len(image)} B at {base:#x}, {len(words)} words, "
          f"{len(overrides)} overrides, used {used:#x}")


if __name__ == "__main__":
    main()
