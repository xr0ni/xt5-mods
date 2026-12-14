# Working on XMOD

XMOD is a private fork of Fuji Xcape for the Fujifilm X-T5 on firmware **4.31**. This page covers how to
build it, how to test a change, and how to get it merged. Keep the repository, its builds and its
releases to the people who have access.

## Ground rules

- **No firmware in git.** `ffboot.bin`, `marble_init.bin`, `FWUP*.DAT`, ELFs and RAM images come from
  Fujifilm's firmware and stay out of the repository (`.gitignore` blocks `*.bin`, `*.elf` and `*.DAT`).
  The only binaries committed are our own: the speed loader in `tools/speed/`, the LUT Converter zip and
  the doc images.
- **No personal data.** Before you push, check your diff and commit messages for home-folder paths
  (`/Users/...`, `C:\Users\...`), email addresses, card or device names and serial numbers. Commit with
  your GitHub noreply address.
- **The camera stays safe.** Nothing here writes to the camera's internal flash. Don't add anything that
  does, don't use service mode, and never put a `FWUP*.DAT` on a card. Recovery is always: battery out,
  card out, power on.
- **X-T5 only.** Upstream Xcape also builds for the X-E5. XMOD doesn't, so don't port, build or test X-E5
  changes here.

## Set up

You need:

- **LLVM** (`clang`, `ld.lld`, `llvm-nm`, `llvm-objcopy`, `llvm-objdump`). On a Mac:
  `brew install llvm lld`, then put `$(brew --prefix llvm)/bin` and `$(brew --prefix lld)/bin` on your
  `PATH`. Apple's own clang won't do.
- **Python 3** with `pip install -r requirements.txt`, ideally in a venv.
- **A stock startup folder** (`STOCK_DIR`): `ffboot.bin` + `marble_init.bin` for X-T5 4.31, kept
  **outside** the repository. Releases use the fast-boot pair:
  1. Get the stock 4.31 update file, `FWUP0030.DAT`. Fujifilm's site only offers the latest firmware, so
     ask a maintainer if you don't have it.
  2. Clone [FujiMod](https://github.com/justjake/fujimod). It builds with `cargo +nightly-2026-10-10`;
     stable Rust fails.
  3. Copy `tools/speed/sd-boot-v1-xp5-speed-loader.generated.{bin,json}` from this repo over FujiMod's
     `crates/recovery/assets/` copies. These are the exFAT speed loader.
  4. In the FujiMod checkout:
     ```sh
     cargo +nightly-2026-10-10 build --release -p fujimod-recovery --bin fujimod-sd-card
     target/release/fujimod-sd-card sd-boot-v1-startup --speed-loader xt5-431 FWUP0030.DAT card-speed
     rm card-speed/FWUP0030.DAT     # it leaves a copy; it must never reach a card
     ```

  Full details are in [docs/BOOT_SPEED.md](docs/BOOT_SPEED.md#building-a-fast-boot-card).

## Build

```sh
XCAPE_LEAN=1 bash tools/build.sh path/to/card-speed path/to/out
```

This builds the loader and the mods, runs the emulator check and packs a fast-boot card into `out`.
**If the emulator check fails, don't put the card in a camera.** Every check prints a line ending in
`ok`; a release build currently prints 56 of them.

The build also re-renders the screen images under `research/xt5-431/design/`. Commit them only when you
changed something on screen.

## Test

Run these before you open a pull request:

```sh
S=path/to/card-speed/ffboot.bin
python3 tools/test_og_words.py $S          # OPEN GATE words against stock 4.31
python3 tools/test_og_label.py $S          # OPEN GATE label words
python3 tools/test_section6_words.py FWUP0030.DAT   # section-6 words + GUI/font FNV hashes (off-card .DAT)
python3 tools/cine/test_cine.py            # RED halation engine
python3 tools/lut/tests/test_xlut.py       # LUT converter accuracy
python3 tools/lut/tests/test_film.py       # LUT FILM files
cc -DRECIPE_TEST mod/xt5-setup-category/recipe.c -o /tmp/rtest && /tmp/rtest
cc -DGRAIN_TEST  mod/xt5-setup-category/grain.c  -o /tmp/g     && /tmp/g
```

If you change a hook, a firmware address or a table of stock words, add an emulator assertion for it in
`builder/emu_mod_menu.py`. Then break your change on purpose and check that the assertion fails.

### On the camera

The emulator can't show everything: the SD card start, the real screen and real image timing all need
the camera. Before you put a test card in:

- Back up the whole card first. It holds your settings (`FUJIMOD/XT5MOD.BIN`), LUTs and photos.
- Check that the camera is on **4.31**: hold DISP/BACK while you turn it on, and it shows the firmware
  version.
- If it hangs, pull the battery. [docs/HANG_TRACE.md](docs/HANG_TRACE.md) explains how to read the trace
  afterwards.

Report what you tested on the camera in the pull request, and say plainly what you didn't test.

## Where to start reading

| To... | Read |
|---|---|
| Understand the system | [docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md) |
| Add a feature or port one | [docs/ADDING_FEATURES.md](docs/ADDING_FEATURES.md), then [docs/HOW_TO_LOOK.md](docs/HOW_TO_LOOK.md) |
| Avoid repeating a failed approach | [docs/DEVLOG.md](docs/DEVLOG.md) |
| Call a stock function | [docs/BASE.md](docs/BASE.md) and `firmware/xt5-431/symbols.tsv` |
| Add a menu row | `mod/xt5-setup-category/items.c`, and [docs/BUILDING.md](docs/BUILDING.md#change-a-mod-or-add-a-menu-row) |
| Work on LUTs | [docs/LUTS.md](docs/LUTS.md) |
| See what exists and what's planned | [docs/XMOD.md](docs/XMOD.md) |

**Check upstream before you build something.** Search
[x70view](https://github.com/justjake/x70view), Fuji Xcape and FujiMod, including their open pull
requests, for the feature first. Most X-T5 features have prior work somewhere.

## Pull requests

1. Branch from `main`: one feature or fix per branch.
2. Build, run the tests above, and fill in the pull request template, including the camera-test part.
3. A maintainer reviews and merges. Don't push to `main` directly.

**Syncing from Xcape.** Bring upstream X-T5 changes in with `git cherry-pick -x`, so each commit keeps its
author and names its source. Skip X-E5-only commits.

**Sending work upstream.** XMOD work doesn't go to Xcape, x70view or anywhere else outside this
repository unless the maintainer agrees to it first.

## Releases

A maintainer makes them:

1. Set `CREDITS_VER` in `mod/xt5-setup-category/credits.c` (the badge on live view).
2. Build from `main` and run the tests.
3. Test the card on the camera.
4. Tag `vX.Y` and publish a GitHub release with `XMOD-vX.Y-card.zip` (`ffboot.bin`, `marble_init.bin`,
   `FUJIMOD/`, `INSTALL.txt`) and the LUT Converter zip. Use the notes of the last release as the template.
