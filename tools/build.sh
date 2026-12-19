#!/bin/bash
# Fuji Xcape: build the whole SD card image from source, with no x70view and no WSL.
# Needs only clang, ld.lld, llvm-nm/objcopy/objdump (LLVM) and Python 3 (with pyelftools) on PATH,
# plus the stock boot files (ffboot.bin, marble_init.bin) in STOCK_DIR. Runs in any POSIX shell
# (Git Bash on Windows, Linux, macOS).
#
# usage: tools/build.sh [STOCK_DIR] [OUT_DIR]
#   STOCK_DIR  folder with the stock ffboot.bin + marble_init.bin  (default: ../xt5-sd-mod-pipeline)
#   OUT_DIR    where the card image is written                     (default: build/sd-card)
# XCAPE_TARGET picks the camera firmware (firmware/<target>): xt5-431 (default) or xt5-432. STOCK_DIR must hold
# that firmware's stock files: every stock symbol is checked against them by hash, so a mix-up fails the build.
# Copy OUT_DIR's ffboot.bin, marble_init.bin and FUJIMOD/XCAPE.BIN to the SD card root.
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
STOCK="${1:-$REPO/../xt5-sd-mod-pipeline}"
OUT="${2:-$REPO/build/sd-card}"
FW="$STOCK/ffboot.bin"
export XCAPE_TARGET="${XCAPE_TARGET:-xt5-431}"
TGT="$REPO/firmware/$XCAPE_TARGET"
[ -d "$TGT" ] || { echo "unknown XCAPE_TARGET $XCAPE_TARGET (no $TGT)"; exit 1; }
# Git Bash and WSL commonly ship only python3, so never hardcode `python`. Prefer an interpreter that can
# actually import pyelftools, since that is what the whole pipeline needs; PYTHON overrides.
if [ -n "${PYTHON:-}" ] && command -v "$PYTHON" >/dev/null 2>&1; then
    PY="$PYTHON"
else
    PY=""
    for c in python3 python; do
        if command -v "$c" >/dev/null 2>&1 && "$c" -c "import elftools" >/dev/null 2>&1; then
            PY="$c"; break
        fi
    done
    [ -n "$PY" ] || { echo "error: no Python with pyelftools found. Install it or set PYTHON=/path/to/python." >&2; exit 1; }
fi
export PYTHON="$PY"      # the sub-scripts inherit this rather than re-guessing `python`
export UNICORN_PYTHON="${UNICORN_PYTHON:-$PY}"

[ -f "$FW" ] || { echo "stock ffboot.bin not found at $FW (set STOCK_DIR)"; exit 1; }

echo "== target $XCAPE_TARGET =="
echo "== compiling the core (card mode) and the mods (image mode) from source =="
"$PY" "$REPO/tools/build_mod.py" --mod "$REPO/mod/xt5-core" --target-dir "$TGT" --target-name "$XCAPE_TARGET" --firmware "$FW" \
    --mode card --region 1b98000:7000 --card-bss 199e000:1bc0 --out "$REPO/build/core/xt5-core"
"$PY" "$REPO/tools/build_mod.py" --mod "$REPO/mod/xt5-setup-category" --target-dir "$TGT" --target-name "$XCAPE_TARGET" --firmware "$FW" \
    --mode image --region 400000:bc000 --out "$REPO/build/mod-sd/xt5-setup-category"

# Never let a firmware update file near a card build (the camera would offer to install it).
for d in "$STOCK" "$OUT"; do
    if ls "$d"/FWUP*.DAT "$d"/fwup*.dat >/dev/null 2>&1; then echo "refusing: an update DAT is in $d"; exit 1; fi
done

# Optional build-time section-6 check (when XCAPE_UPDATE_DAT or XCAPE_SECTION6 points to an off-card .DAT or stream).
if [ -n "${XCAPE_SECTION6:-${XCAPE_UPDATE_DAT:-}}" ]; then
    echo "== verifying section-6 words and FNV-1a routine hashes =="
    "$PY" "$REPO/tools/test_section6_words.py" --target "$XCAPE_TARGET" "${XCAPE_SECTION6:-$XCAPE_UPDATE_DAT}"
fi

echo "== assembling the card image (loader + tables) and running the emulator check =="
rm -rf "$OUT" "$OUT.plain"
bash "$REPO/tools/build_sd_card_v8.sh" "$STOCK" "$OUT"

# FAST BOOT. When STOCK_DIR is a speed-loader startup (fujimod-sd-card sd-boot-v1-startup --speed-loader,
# see docs/BOOT_SPEED.md), pack ffboot.bin for it: LZ4 (12 MB read -> 4.4 MB) and SD high speed.
# XCAPE_SPEED picks the flags (default lz4,hs, the X-T5 camera-tested pick; "" = the plain file).
SPEED="${XCAPE_SPEED-lz4,hs}"
if [ -n "$SPEED" ] && "$PY" -c "import struct,sys; sys.exit(open(sys.argv[1],'rb').read().find(struct.pack('<4Q',0x3130445053324858,1,0,0)) < 0)" "$STOCK/marble_init.bin"; then
    echo "== fast boot: packing ffboot.bin for the speed loader ($SPEED) =="
    mv "$OUT" "$OUT.plain"
    "$PY" "$REPO/tools/speed/xp5_speed_card.py" "$STOCK" "$REPO/tools/speed/sd-boot-v1-xp5-speed-loader.generated.json" \
        "$OUT" --flags "$SPEED" --ffboot "$OUT.plain/ffboot.bin" | grep -v '^ \|^{\|^}'
    "$PY" "$REPO/tools/speed/verify_speed.py" --card "$STOCK" "$OUT" "$OUT.plain/ffboot.bin" "$REPO/tools/speed"
    mv "$OUT.plain/FUJIMOD" "$OUT/FUJIMOD"
    rm -rf "$OUT.plain"
fi

# OPEN GATE is a runtime feature, not a build step: og_words.c applies its words from the menu
# (XMOD > IMAGE > OPEN GATE) and re-applies them after the section-5 reload. Nothing here patches
# ffboot.bin. research/xt5-431/opengate-CORRECTION.md has the word table and why the capture window, not
# the encoder canvas, is what had to change; tools/test_og_words.py re-derives every stock word.

# Bundle the version-controlled recipe pack: the MY-tab picker reads FUJIMOD/RECIPES.IDX + RECIPES/*.JSN.
if [ -f "$REPO/recipes/RECIPES.IDX" ]; then
    mkdir -p "$OUT/FUJIMOD/RECIPES"
    cp "$REPO/recipes/RECIPES.IDX" "$OUT/FUJIMOD/RECIPES.IDX"
    cp "$REPO/recipes/RECIPES/"*.JSN "$OUT/FUJIMOD/RECIPES/"
    echo "bundled $(ls "$REPO/recipes/RECIPES/"*.JSN | wc -l | tr -d ' ') recipes into $OUT/FUJIMOD/RECIPES"
fi

# AirDrop: the app copies FUJIMOD/AIRDROP/* into camera Linux (/tmp/ad). All 11 files airdrop_app.c's
# up_files[] requires (MC, MB, TUN.KO, TCPAWDL.KO, NEX.BIN, RPI.CLM, OWL, ADSEND, CERT.PEM, KEY.PEM, UP.SH).
if [ -d "$REPO/airdrop" ]; then
    mkdir -p "$OUT/FUJIMOD/AIRDROP"
    cp "$REPO/airdrop/"* "$OUT/FUJIMOD/AIRDROP/"
    echo "bundled $(ls "$REPO/airdrop/" | wc -l | tr -d ' ') AirDrop files into $OUT/FUJIMOD/AIRDROP"
fi

echo
echo "Built: $OUT"
echo "Copy ffboot.bin, marble_init.bin and the FUJIMOD folder (XCAPE.BIN + RECIPES) to the SD card root."
