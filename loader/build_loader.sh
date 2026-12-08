#!/bin/bash
# Assemble and link loader.S at the p4 cave. MOD_LOOKUP (the mod's menu_registry_lookup address from
# its manifest override) is required. Refuses a loader larger than the cave (788 bytes).
set -e
cd "$(dirname "$0")"
: "${MOD_LOOKUP:?set MOD_LOOKUP to the mod override address}"
rm -f loader.o loader.elf loader.bin loader.dis loader.sym
tr -d '\r' < loader.S > loader.lf.S
clang --target=aarch64-none-elf -c loader.lf.S -o loader.o
rm -f loader.lf.S
ld.lld -o loader.elf -Ttext=0x15ed2b0 -e lookup_entry \
  --defsym=stock_lookup_body=0x12e4b8c --defsym=mod_lookup="$MOD_LOOKUP" loader.o
llvm-objcopy -O binary --only-section=.text loader.elf loader.bin
size=$(wc -c < loader.bin | tr -d " ")   # portable: no GNU/BSD stat difference
echo "loader.bin $size bytes (limit 788)"
[ "$size" -le 788 ]
llvm-objdump -d --no-show-raw-insn loader.elf > loader.dis
nm loader.elf | sort > loader.sym
grep -Eq "[[:space:]]b[[:space:]]+0x12e4b8c( |$)" loader.dis || { echo "stock continuation missing"; exit 1; }
echo "stock continuation ok"
