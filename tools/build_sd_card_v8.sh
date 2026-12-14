#!/bin/bash
# Fuji Xcape SD card (v8) from the last tools/build_core.sh and tools/build_mod_sd.sh outputs:
#   OUT_DIR/ffboot.bin + marble_init.bin   SD card image: loader stub, core, static menu tables
#   OUT_DIR/FUJIMOD/XCAPE.BIN              the mods (core loads it into 0x440000)
# then the Unicorn check (UNICORN_PYTHON). Copy OUT_DIR's contents to the SD card root.
# usage: tools/build_sd_card_v8.sh STOCK_DIR OUT_DIR
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
STOCK=${1:?STOCK_DIR}
OUT=${2:?OUT_DIR}
CORE="$REPO/build/core/xt5-core"
MODS="$REPO/build/mod-sd/xt5-setup-category"
# Git Bash and WSL commonly ship only python3, so never hardcode `python` (see tools/build.sh, which
# exports PYTHON). PYTHON overrides; otherwise take whatever is on PATH.
PY="${PYTHON:-python3}"
command -v "$PY" >/dev/null 2>&1 || PY=python
LOOKUP=$("$PY" -I -c "import json,sys; print([o['address'] for o in json.load(open(sys.argv[1]))['overrides'] if o['name']=='menu_registry_lookup'][0])" "$CORE/manifest.json")
# The loader is plain clang/ld.lld/llvm-objcopy (no x70view): run it in this shell, no WSL needed.
TARGET="${XCAPE_TARGET:-xt5-431}" MOD_LOOKUP=$LOOKUP bash "$REPO/loader/build_loader.sh"
"$PY" -I -X utf8 "$REPO/builder/build_card_v8.py" "$STOCK" "$CORE" "$MODS" "$REPO/loader/loader.bin" "$OUT"
"$PY" -I -X utf8 "$REPO/builder/build_xcape.py" "$MODS" "$OUT/FUJIMOD/XCAPE.BIN" "${XCAPE_TARGET:-xt5-431}"
if [ -z "${XMOD_NO_EMU:-}" ]; then
EMU_STOCK_FFBOOT="$STOCK/ffboot.bin" "${UNICORN_PYTHON:-$PY}" -X utf8 "$REPO/builder/emu_mod_menu.py" "$OUT" "$MODS" "$CORE"
else echo "emulator check skipped (XMOD_NO_EMU)"; fi
