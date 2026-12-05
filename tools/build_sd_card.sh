#!/bin/bash
# Build the SD card image from the last tools/build_mod.sh output:
#   loader (loader/loader.S, linked against the mod's lookup override) -> builder/build_mod_menu_v7.py
#   -> builder/emu_mod_menu.py check. Writes ffboot.bin + marble_init.bin to OUT_DIR.
# usage: tools/build_sd_card.sh STOCK_DIR OUT_DIR
#   STOCK_DIR holds the stock X-T5 4.31 ffboot.bin and marble_init.bin (never in this repository).
# Needs: WSL with clang/ld.lld (loader), Windows Python (builder), and a Python with unicorn for the
# check (UNICORN_PYTHON, default python).
set -e
REPO="$(cd "$(dirname "$0")/.." && pwd)"
STOCK=${1:?STOCK_DIR}
OUT=${2:?OUT_DIR}
MOD="$REPO/build/mod/xt5-setup-category"
LOOKUP=$(python -I -c "import json,sys; print([o['address'] for o in json.load(open(sys.argv[1]))['overrides'] if o['name']=='menu_registry_lookup'][0])" "$MOD/manifest.json")
WSL_LOADER=$(wslpath -a "$REPO/loader/build_loader.sh" 2>/dev/null || echo "")
if [ -z "$WSL_LOADER" ]; then
    WSL_LOADER="/mnt/c${REPO#/c}/loader/build_loader.sh"
fi
MSYS_NO_PATHCONV=1 wsl bash -c "MOD_LOOKUP=$LOOKUP bash '$WSL_LOADER'"
python -I -X utf8 "$REPO/builder/build_mod_menu_v7.py" "$STOCK" "$MOD" "$REPO/loader/loader.bin" "$OUT"
"${UNICORN_PYTHON:-python}" -X utf8 "$REPO/builder/emu_mod_menu.py" "$OUT" "$MOD"
