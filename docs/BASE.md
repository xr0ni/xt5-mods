# The XP5 / AArch64 base

Fuji Xcape is standalone (no x70view, no WSL — see [BUILDING.md](BUILDING.md)) but uses the same
base *method* the x70view fleet uses for X-Processor 5 bodies. Three layers. The point: calling a
stock firmware function or touching a stock field is **declared once in the ledger** and then
**type-checked and byte-hash-verified at build time** — so we stop guessing addresses and ABIs.

## 1. The ledger — `firmware/xt5-431/symbols.tsv`

One row per stock symbol we rely on. Columns: `address · end · name · kind · signature · x70 ·
confidence · source · sha256 · note`.

- `sha256` is the hash of the function's bytes `[address, end)` in our firmware. `build_mod.py`
  **re-hashes the firmware and refuses the build** if a row's bytes changed (a moved or
  mis-addressed symbol can't slip through).
- `signature` is **one C declaration** of the symbol (`int fs_file_open(const char *path, int mode,
  int *fd)`). This is the only place a stock prototype is written.
- `confidence` records how sure we are (`likely` / `confirmed`); `source` cites the evidence
  (an X-H2S match, an X-Turbo linker script, a camera read).

## 2. `api.h` — generated from the ledger

`build_mod.py` emits `api.h` from every row that has a `signature` and puts it on the compile
include path (`generate_api_header`). Mod C does `#include "api.h"` and calls stock functions **by
name**; the address is `--defsym`'d into the link script and the hash is verified. One source of
truth, compile-time types, no magic numbers.

### To call a new stock function
1. Add a ledger row: name, `address`, `end`, `function`, the C `signature`, and the `sha256` of its
   bytes. (`tools/xp5_port_sigs.py` finds the X-T5 address of a function we already know on the
   X-H2S by masked-instruction signature.)
2. `#include "api.h"` and call it. That's it — if the row is wrong, the build fails instead of the
   camera.

## 3. The mod target — `firmware/xt5-431/target.json`

Where our code lives and when it attaches: `region` (the 0x440000 arena), `island` (branch veneers),
`load_ready` (the stock flag that says the UI is up), `hook_record_version: 2`, the AArch64 ABI.
Our arena is **camera-qualified** (we run code there on a real X-T5 with syslog disabled at
0x9FC58) — stronger than an emulator reservation.

## What's next on the base
- Port the native apply/picker libs (`xp5-stock-settings` apply-by-menu-key, `edit-shadow`
  shadow-choice picker) so recipes apply through the stock commit path (fixes WB calibration and the
  picker corruption) instead of hand-poked offsets.
- Grow the ledger over the menu-tree / settings / record-machine subsystems so new mods are
  "declare a setting, implement apply, register a page."
