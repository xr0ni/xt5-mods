#!/bin/bash
# Fuji Xcape: build the whole SD card image from source, with no x70view and no WSL.
# Needs only clang, ld.lld, llvm-nm/objcopy/objdump (LLVM) and Python 3 (with pyelftools) on PATH,
# plus the stock boot files (ffboot.bin, marble_init.bin) in STOCK_DIR. Runs in any POSIX shell
# (Git Bash on Windows, Linux, macOS).
#
# usage: tools/build.sh [STOCK_DIR] [OUT_DIR]
#   STOCK_DIR  folder with the stock ffboot.bin + marble_init.bin  (default: ../xt5-sd-mod-pipeline)
#   OUT_DIR    where the card image is written                     (default: build/sd-card)
# Copy OUT_DIR's ffboot.bin, marble_init.bin and FUJIMOD/XCAPE.BIN to the SD card root.
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
STOCK="${1:-$REPO/../xt5-sd-mod-pipeline}"
OUT="${2:-$REPO/build/sd-card}"
FW="$STOCK/ffboot.bin"
TGT="$REPO/firmware/xt5-431"
PY="${PYTHON:-python}"

[ -f "$FW" ] || { echo "stock ffboot.bin not found at $FW (set STOCK_DIR)"; exit 1; }

echo "== compiling the core (card mode) and the mods (image mode) from source =="
"$PY" "$REPO/tools/build_mod.py" --mod "$REPO/mod/xt5-core" --target-dir "$TGT" --firmware "$FW" \
    --mode card --region 1b98000:7000 --card-bss 199e000:1bc0 --out "$REPO/build/core/xt5-core"
"$PY" "$REPO/tools/build_mod.py" --mod "$REPO/mod/xt5-setup-category" --target-dir "$TGT" --firmware "$FW" \
    --mode image --region 400000:bc000 --out "$REPO/build/mod-sd/xt5-setup-category"

echo "== assembling the card image (loader + tables) and running the emulator check =="
rm -rf "$OUT"
bash "$REPO/tools/build_sd_card_v8.sh" "$STOCK" "$OUT"

# Bundle the version-controlled recipe pack: the MY-tab picker reads FUJIMOD/RECIPES.IDX + RECIPES/*.JSN.
if [ -f "$REPO/recipes/RECIPES.IDX" ]; then
    mkdir -p "$OUT/FUJIMOD/RECIPES"
    cp "$REPO/recipes/RECIPES.IDX" "$OUT/FUJIMOD/RECIPES.IDX"
    cp "$REPO/recipes/RECIPES/"*.JSN "$OUT/FUJIMOD/RECIPES/"
    echo "bundled $(ls "$REPO/recipes/RECIPES/"*.JSN | wc -l | tr -d ' ') recipes into $OUT/FUJIMOD/RECIPES"
fi

echo
echo "Built: $OUT"
echo "Copy ffboot.bin, marble_init.bin and the FUJIMOD folder (XCAPE.BIN + RECIPES) to the SD card root."
