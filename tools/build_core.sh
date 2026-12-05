#!/bin/bash
# Build mod/xt5-core (the SD card image's loader core; card mode at the APP_A card region) and export
# manifest.json, ram-patches.json, region.bin, mods.sym.txt and mods.dis to build/core/xt5-core/.
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
X70VIEW=${X70VIEW:-/mnt/y}
export PATH=$HOME/.local/bin:$HOME/.cargo/bin:$PATH
mountpoint -q "$X70VIEW" || mount -t drvfs Y: "$X70VIEW" -o metadata
DEST="$X70VIEW/decomp/mods/aarch64/xt5-core"
rm -rf "$DEST"
cp -r "$REPO/mod/xt5-core" "$DEST"
cd "$X70VIEW"
LOG="$REPO/build/core-build.log"
mkdir -p "$REPO/build"
if ! .venv/bin/python3 -m decomp.tools.mod build --target xt5-431 --mode card \
        --mod decomp/mods/aarch64/xt5-core > "$LOG" 2>&1; then
    grep -iE 'error|refus|mod.py:|Ninja plan' "$LOG" | head -20
    echo "build failed: $LOG"
    exit 1
fi
GEN=$(dirname "$(ls -t out/ninja/*/aarch64/*/requests/*/generations/*/manifest.json | head -1)")
OUT="$REPO/build/core/xt5-core"
mkdir -p "$OUT"
rm -f "$OUT"/*
cp "$GEN/manifest.json" "$GEN/ram-patches.json" "$GEN/region.bin" "$OUT/"
llvm-nm -S "$GEN/mods.elf" | sort > "$OUT/mods.sym.txt"
llvm-objdump -d --no-show-raw-insn "$GEN/mods.elf" > "$OUT/mods.dis"
chmod -R u+w "$OUT"
python3 -c "import json,sys; m=json.load(open(sys.argv[1])); print('core', m['regions']); [print('  ', w['address'], w['kind'], w['name']) for w in m['words']]" "$GEN/manifest.json"
