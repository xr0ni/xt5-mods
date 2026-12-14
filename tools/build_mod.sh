#!/bin/bash
# Build mod/xt5-setup-category with x70view's mod.py (card mode, target xt5-431) and export
# manifest.json, ram-patches.json, region.bin and mods.sym.txt to build/mod/xt5-setup-category/.
# This repository holds the source: it is copied over the x70view mod directory before each build.
# Run from WSL. Needs the mod compiler toolchain (docs/BUILDING.md, Level 3); X70VIEW points at it.
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
X70VIEW=${X70VIEW:-/mnt/y}
export PATH=$HOME/.local/bin:$HOME/.cargo/bin:$PATH
mountpoint -q "$X70VIEW" || mount -t drvfs Y: "$X70VIEW" -o metadata
DEST="$X70VIEW/decomp/mods/aarch64/xt5-setup-category"
rm -rf "$DEST"
cp -r "$REPO/mod/xt5-setup-category" "$DEST"
cd "$X70VIEW"
LOG="$REPO/build/mod-build.log"
mkdir -p "$REPO/build"
if ! .venv/bin/python3 -m decomp.tools.mod build --target xt5-431 --mode card \
        --mod decomp/mods/aarch64/xt5-setup-category > "$LOG" 2>&1; then
    grep -iE 'error|refus|mod.py:' "$LOG" | head -20
    echo "build failed: $LOG"
    exit 1
fi
GEN=$(dirname "$(ls -t out/ninja/*/aarch64/*/requests/*/generations/*/manifest.json | head -1)")
OUT="$REPO/build/mod/xt5-setup-category"
mkdir -p "$OUT"
rm -f "$OUT"/*                     # contents only: Windows may hold the directory itself open
cp "$GEN/manifest.json" "$GEN/ram-patches.json" "$GEN/region.bin" "$OUT/"
llvm-nm -S "$GEN/mods.elf" | sort > "$OUT/mods.sym.txt"
llvm-objdump -d --no-show-raw-insn "$GEN/mods.elf" > "$OUT/mods.dis"
chmod -R u+w "$OUT"
echo "mod: $(wc -c < "$OUT/region.bin" | tr -d " ") bytes, words:"
python3 -c "import json,sys; [print('  ', w['address'], w['kind'], w['name']) for w in json.load(open(sys.argv[1]))['words']]" "$GEN/manifest.json"
