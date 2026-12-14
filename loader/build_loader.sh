#!/bin/bash
# Assemble and link loader.S for TARGET (default xt5-431) at that target's cave. MOD_LOOKUP (the mod's
# menu_registry_lookup address from its manifest override) is required. Refuses a loader larger than the cave.
set -e
cd "$(dirname "$0")"
: "${MOD_LOOKUP:?set MOD_LOOKUP to the mod override address}"
TARGET="${TARGET:-xt5-431}"
case "$TARGET" in
  xt5-431) TEXT=0x15ed2b0; STOCK_LOOKUP_BODY=0x12e4b8c; LIMIT=788 ;;
  xt5-432) TEXT=0x15ed2b0; STOCK_LOOKUP_BODY=0x12e4b8c; LIMIT=788 ;;   # cave and lookup unchanged from 4.31
  *) echo "unknown TARGET $TARGET"; exit 1 ;;
esac
rm -f loader.o loader.elf loader.bin loader.dis loader.sym target.inc
cp "targets/$TARGET.inc" target.inc
tr -d '\r' < loader.S > loader.lf.S
clang --target=aarch64-none-elf -c loader.lf.S -o loader.o
rm -f loader.lf.S target.inc
ld.lld -o loader.elf -Ttext=$TEXT -e lookup_entry \
  --defsym=stock_lookup_body=$STOCK_LOOKUP_BODY --defsym=mod_lookup="$MOD_LOOKUP" loader.o
llvm-objcopy -O binary --only-section=.text loader.elf loader.bin
size=$(wc -c < loader.bin | tr -d " ")   # portable: no GNU/BSD stat difference
echo "loader.bin $size bytes (limit $LIMIT)"
[ "$size" -le "$LIMIT" ]
llvm-objdump -d --no-show-raw-insn loader.elf > loader.dis
nm loader.elf | sort > loader.sym
grep -Eq "[[:space:]]b[[:space:]]+$STOCK_LOOKUP_BODY( |$)" loader.dis || { echo "stock continuation missing"; exit 1; }
echo "stock continuation ok"
