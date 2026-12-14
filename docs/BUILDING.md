# Building Fuji Xcape

Everything builds from source with standard tools — **no WSL and no external framework**. The whole
pipeline (compile the mods, assemble the SD card image, run the emulator check) runs from this repo.

## Prerequisites

- **LLVM** on your `PATH`: `clang`, `ld.lld`, `llvm-nm`, `llvm-objcopy`, `llvm-objdump`. clang
  cross-compiles to AArch64 out of the box, so one LLVM install is all the compiler you need.
  (Tested with LLVM 22; anything recent works.)
- **Python 3** with the packages in `requirements.txt` (`pip install -r requirements.txt`): pyelftools,
  unicorn (the emulator check), lz4 (fast-boot packing), Pillow (screen renders) and numpy (tests).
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

### Fast boot (what the releases use)

Releases are built from a **speed-loader** startup pair and `XCAPE_LEAN=1`. They boot from exFAT or
FAT32 cards in about 2-3 s:

```sh
XCAPE_LEAN=1 bash tools/build.sh path/to/card-speed OUT_DIR
```

`card-speed` holds `ffboot.bin` + `marble_init.bin` made by FujiMod's `fujimod-sd-card` with the exFAT speed
loader that is committed in `tools/speed/`. The build sees the speed loader and packs `ffboot.bin` (LZ4 + SD
high speed) after the emulator check. How to make that folder: [BOOT_SPEED.md](BOOT_SPEED.md#building-a-fast-boot-card).
Any other stock pair (for example plain `fujimod-sd-card sd-boot-v1-startup xt5-431`) still builds and
boots, only slower, and the older ones read FAT32 cards only.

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

## Tests

The emulator check runs on every build. Run these too before you open a pull request:

```sh
python3 tools/test_og_words.py STOCK_DIR/ffboot.bin       # every OPEN GATE word against stock 4.31
python3 tools/test_og_label.py STOCK_DIR/ffboot.bin       # the OPEN GATE label words
python3 tools/test_section6_words.py FWUP0030.DAT         # section-6 words + GUI/font FNV hashes (off-card .DAT)
python3 tools/cine/test_cine.py                            # RED halation engine
python3 tools/lut/tests/test_xlut.py                       # LUT converter accuracy
python3 tools/lut/tests/test_film.py                       # LUT FILM files
cc -DRECIPE_TEST mod/xt5-setup-category/recipe.c -o /tmp/rtest && /tmp/rtest   # recipe parser
cc -DGRAIN_TEST  mod/xt5-setup-category/grain.c  -o /tmp/g     && /tmp/g       # grain levels
```
