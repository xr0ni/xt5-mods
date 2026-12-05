#!/bin/bash
# Build mod/xt5-setup-category for the SD-file layout: image mode at 0x440000..0x4bc000, the top of the
# kernel page-table arena (code, data and bss together; docs/research-heap-allocator.md) and export the artifacts to build/mod-sd/xt5-setup-category/.
# Same as build_mod.sh otherwise. Needs the mod compiler toolchain (docs/BUILDING.md, Level 3).
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
X70VIEW=${X70VIEW:-/mnt/y}
export PATH=$HOME/.local/bin:$HOME/.cargo/bin:$PATH
mountpoint -q "$X70VIEW" || mount -t drvfs Y: "$X70VIEW" -o metadata
DEST="$X70VIEW/decomp/mods/aarch64/xt5-setup-category"
rm -rf "$DEST"
cp -r "$REPO/mod/xt5-setup-category" "$DEST"
python3 - "$DEST/mod.json" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
d['targets'] = ['xt5-431']
open(sys.argv[1], 'w').write(json.dumps(d, indent=2) + '\n')
EOF
cd "$X70VIEW"
LOG="$REPO/build/mod-sd-build.log"
mkdir -p "$REPO/build"
if ! .venv/bin/python3 -m decomp.tools.mod build --target xt5-431 --mode image --region 0x440000:0x7c000 \
        --mod decomp/mods/aarch64/xt5-setup-category > "$LOG" 2>&1; then
    grep -iE 'error|refus|mod.py:' "$LOG" | head -20
    echo "build failed: $LOG"
    exit 1
fi
GEN=$(dirname "$(ls -t out/ninja/*/aarch64/*/requests/*/generations/*/manifest.json | head -1)")
OUT="$REPO/build/mod-sd/xt5-setup-category"
mkdir -p "$OUT"
rm -f "$OUT"/*
cp "$GEN/manifest.json" "$GEN/region.bin" "$OUT/"
llvm-nm -S "$GEN/mods.elf" | sort > "$OUT/mods.sym.txt"
llvm-objdump -d --no-show-raw-insn "$GEN/mods.elf" > "$OUT/mods.dis"
chmod -R u+w "$OUT"
python3 -c "import json,sys; m=json.load(open(sys.argv[1])); print('target', m['target'], 'regions', m['regions']); [print('  ', w['address'], w['kind'], w['name'], w['new']) for w in m['words']]" "$GEN/manifest.json"
