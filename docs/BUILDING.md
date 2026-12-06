# Building Fuji Xcape

Everything builds from source with standard tools — **no WSL and no external framework**. The whole
pipeline (compile the mods, assemble the SD card image, run the emulator check) runs from this repo.

## Prerequisites

- **LLVM** on your `PATH`: `clang`, `ld.lld`, `llvm-nm`, `llvm-objcopy`, `llvm-objdump`. clang
  cross-compiles to AArch64 out of the box, so one LLVM install is all the compiler you need.
  (Tested with LLVM 22; anything recent works.)
- **Python 3** with [`pyelftools`](https://pypi.org/project/pyelftools/) (`pip install pyelftools`)
  and [`unicorn`](https://pypi.org/project/unicorn/) (`pip install unicorn`, for the emulator check).
- A POSIX shell to run the build script: **Git Bash** on Windows, or any shell on Linux/macOS.
- The stock X-T5 4.31 SD startup files — `ffboot.bin` and `marble_init.bin` — in a directory
  **outside** this repo. They come from the camera's own firmware; we don't redistribute them.

## Just build it

```sh
tools/build.sh STOCK_DIR OUT_DIR
```

- `STOCK_DIR` holds your `ffboot.bin` + `marble_init.bin` (default: `../xt5-sd-mod-pipeline`).
- `OUT_DIR` is where the card image is written (default: `build/sd-card`).

This compiles the loader core and the mods from source, assembles the SD card image, writes
`OUT_DIR/FUJIMOD/XCAPE.BIN`, and runs the Unicorn emulator check. **If the emulator check fails, don't
copy the card** — it emulates the loader and every mod against the image and verifies the menu
structure, hooks, settings and effects. On success, copy `OUT_DIR`'s `ffboot.bin`, `marble_init.bin`
and `FUJIMOD/XCAPE.BIN` to the SD card root.

### Boot speed (~80 s) — see `docs/BOOT_SPEED.md`

> **The "ABI 3 zero-extent" / `XCAPE_LEAN=1` fast-boot steps below do not work on the X-T5 and
> never did.** The shipped loader is request **ABI 1** and streams the whole 96.7 MB `ffboot.bin`;
> it has no zero-run skip, so both the plain and the lean card read the full image and boot in ~80 s.
> `docs/BOOT_SPEED.md` has the proof and the real levers. The two steps are kept here only as a record
> of what was tried.

1. ~~Current FujiMod startup files as `STOCK_DIR`.~~ The `sd-boot-v1-startup xt5-431` loader rejects any
   request whose ABI is not 1 (`FAIL(-100)`); the "request ABI 3 fills known-zero extents" code in
   `builder/build_card_v8.py` is gated on `abi == 3` and never runs.
2. ~~`XCAPE_LEAN=1`.~~ Blanking sections only changes bytes to zero; the loader still reads the same
   number of bytes, so boot time is unchanged (and the blanked ranges are not the recipe's
   flash-reloaded extents).

> **What boots on our X-T5 (December 2026, macOS build):** the startup pair made by current FujiMod
> `main` (`fujimod-sd-card sd-boot-v1-startup xt5-431 DAT DIR`, a 141,824-byte `marble_init.bin`, stock
> `ffboot.bin` CRC 0x8730fb54) built with `XCAPE_LEAN=1` reproduces the v1.0 release card byte for byte
> and boots. The emulator reports `lean loader runs: 4 ... read 12.1 MB`. The older x70view `card-fcb`
> pair (request ABI 1) gave a black screen until a battery pull on the same camera. So the warning above
> may only apply to the older loader. Compare your card against the release before copying it.

> No compiled binaries ship in git (firmware-derived binaries are kept out on purpose; see
> `.gitignore`). A **release** also carries the three ready-to-copy files for people who don't want to
> build.

## Change a mod or add a menu row

The mods live in [`mod/xt5-setup-category/`](../mod/xt5-setup-category/). The menu is a plain table in
[`items.c`](../mod/xt5-setup-category/items.c): a label and a list of choices per row, grouped into
categories. To add a toggle or option you edit that table and write the code that reads the value.
Each effect is its own small C file (`leaks.c`, `halo.c`, `border.c`, …) that draws into the image or
overlay at the right hook. Then re-run `tools/build.sh`.

Declare hooks in the source with the macros in [`toolchain/include/x70mod.h`](../toolchain/include/x70mod.h):
`X70_OVERRIDE(fn)` replaces a stock function, `X70_HOOK_BL/B/INSN/CALL(...)` patch a call or
instruction site, `X70_HOOK_WORD(...)` writes a data word. The builder reads them from the linked ELF
and turns them into the verified word writes the loader installs.

## How the build works (the bundled toolchain)

[`tools/build_mod.py`](../tools/build_mod.py) is the self-contained AArch64 mod builder. For each mod
it: compiles the sources with clang, resolves the stock firmware symbols the mod calls from
[`firmware/xt5-431/symbols.tsv`](../firmware/xt5-431/symbols.tsv) (verifying each one's bytes against
your stock firmware), links at the mod's load address with `ld.lld`, reads the hook records the macros
emit, and encodes the manifest word writes. It writes `region.bin`, `manifest.json`, `mods.sym.txt`
(and `ram-patches.json` for the card-mode core). `tools/build.sh` then calls
[`tools/build_sd_card_v8.sh`](../tools/build_sd_card_v8.sh), which assembles the loader
([`loader/build_loader.sh`](../loader/build_loader.sh), also plain clang/lld) and the card tables and
runs the emulator.

The firmware- and target-specific inputs are vendored here:

| File | What |
|---|---|
| `firmware/xt5-431/symbols.tsv` | Named firmware functions/data the mods call into, with addresses and extent hashes |
| `firmware/xt5-431/target.json` | The X-T5 4.31 build target: memory regions, load-ready flag, syslog mitigation |
| `firmware/xt5-431/xpp_menu_header.h` | The menu node/record C structs |
| `firmware/xt5-431/menu-edits.md` | Notes on the menu nodes we inject |
| `toolchain/include/` | The mod ABI headers (`x70mod.h` hooks, `fm_color.h`) — see `toolchain/README.md` |

## Build artifacts (generated, gitignored)

| Path | What |
|---|---|
| `build/mod-sd/xt5-setup-category/` | the compiled mods (`region.bin`, `manifest.json`, symbols) |
| `build/core/xt5-core/` | the compiled loader core |
| `loader/loader.bin` | the first-stage loader stub |
| `OUT_DIR/` | the finished card image: `ffboot.bin`, `marble_init.bin`, `FUJIMOD/XCAPE.BIN` |

## Debugging a freeze

See [HANG_TRACE.md](HANG_TRACE.md): the mods keep a trace of recent events in RAM that
`tools/trace/read_trace.py` reads over USB after a hang.

## Unit tests (optional)

```sh
cc -DRECIPE_TEST mod/xt5-setup-category/recipe.c -o /tmp/rtest && /tmp/rtest   # recipe parser
cc -DGRAIN_TEST  mod/xt5-setup-category/grain.c  -o /tmp/g     && /tmp/g       # grain levels
```
