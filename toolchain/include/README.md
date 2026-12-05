# Vendored mod ABI headers

These headers are the compile-time interface the mods build against. They are vendored here so the
project builds with only LLVM + Python (see [`docs/BUILDING.md`](../../docs/BUILDING.md)); nothing
else is needed.

| Header | What it provides |
|---|---|
| `x70mod.h` | The hook macros — `X70_OVERRIDE`, `X70_HOOK_BL/B/INSN/CALL/WORD`, etc. Each emits a record into the `.x70mod.hooks` section that `tools/build_mod.py` reads from the linked ELF and turns into the loader's verified word writes. |
| `fm_color.h` | Full-range BT.601 RGB ⇄ packed YCbCr conversion helpers shared by the color effects. |

They originate from the X-Processor 5 mod framework this project was developed against. Keep them in
sync with the macros `tools/build_mod.py` understands (hook record v2: a 40-byte record of
kind, reserved, address, value, expected, name-pointer).
