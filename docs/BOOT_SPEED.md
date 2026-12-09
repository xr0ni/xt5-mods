# SD-card boot speed

How long the X-T5 takes from power-on (dials held) to live view with a MODS card, and how the card is
built for it.

| Card | Loader (`marble_init.bin`) | Bytes read from the card | Power-on to live view |
| --- | --- | --- | --- |
| Before the zero-run loader | FujiMod default loader, whole file | 96.7 MB | ~80 s |
| `card-fast` (V1.0, V1.1) | FujiMod default loader, request ABI 3 zero runs, `XCAPE_LEAN=1` | 12.1 MB | ~5-6 s |
| **`card-speed` (fast boot)** | FujiMod **speed** loader, LZ4 + SD high speed | **4.4 MB** | **~2.3 s expected** |

The ~2.3 s is Immanuel Lam's measurement on an X-T5 4.31 with the same loader options (`lz4,hs`) and a
mod card of the same size (x70view `research/xt5-431/sd-boot-speed.md`). **MODS on this loader has not
been timed or booted on a camera yet.**

## How the fast boot works

The firmware's SD startup runs a FujiMod loader from `marble_init.bin`. It copies `ffboot.bin` (the
camera's RAM image with our changes in it) into DRAM and hands over. With `XCAPE_LEAN=1` most of that
96.7 MB image is zeros, so the loader's request lists the zero runs and the loader fills them itself
instead of reading them: 12.1 MB is left to read.

The speed loader (x70view PR #2617 by ILFforever, a port of M0NST3RKILL's #2482 for the X-M5; X-T5 facts
and camera runs by Immanuel Lam, x70view #2693) adds two options, which the card build turns on:

- **LZ4** (`lz4`): `ffboot.bin` becomes `{'FCZ1', count, sizes[count]}` plus one LZ4 block per data run
  (the runs between the zero runs). The loader reads the 4.4 MB file into DRAM at `0x30000000`,
  unpacks it with the MMU and D-cache on, fills the zero runs, then checks the CRC-32 of the unpacked
  image against the request, as before.
- **High speed** (`hs`): CMD6 switches the card to high-speed mode and the loader halves the clock
  divider (25 MHz to 50 MHz). It re-reads a sector to check, and falls back to default speed if
  anything fails.

SDMA (`sdma`) also works but measured no faster on the X-T5, so it is left off.

## Building a fast-boot card

The speed startup pair lives outside the repo, next to `card-fast`: `~/xt5-work/card-speed`. It is
FujiMod's packager output for the same firmware, with `--speed-loader`:

```sh
cargo build --release -p fujimod-recovery --bin fujimod-sd-card        # in a fujimod checkout (main)
target/release/fujimod-sd-card sd-boot-v1-startup --speed-loader xt5-431 FWUP0030.DAT OUTDIR
# keep OUTDIR/marble_init.bin + ffboot.bin; DELETE the FWUP0030.DAT copy it leaves in OUTDIR
```

Without `--speed-loader` the same command reproduces `card-fast` byte for byte (marble `13bb314f`,
ffboot `4aa12ffc`). With it, `marble_init.bin` is `7556d75a` (146,944 bytes) and `ffboot.bin` is the same.

Then build as usual with that folder as STOCK_DIR:

```sh
XCAPE_LEAN=1 bash tools/build.sh ~/xt5-work/card-speed OUT
```

`tools/build.sh` sees the speed loader in STOCK_DIR's `marble_init.bin` and, after the usual build
and emulator checks, packs `ffboot.bin` (`tools/speed/xp5_speed_card.py --ffboot`, flags from
`XCAPE_SPEED`, default `lz4,hs`; `XCAPE_SPEED=` builds the plain file). It then runs
`tools/speed/verify_speed.py`, which unpacks the result with its own decoder (from the format above, not
the packer's code) and checks that:

- the request describes the patched image (size, CRC, zero runs);
- the speed block holds the flags and the packed size;
- nothing else in `marble_init.bin` changed;
- the unpacked file equals the patched image byte for byte.

Needs the Python `lz4` package. A build refuses to run if a `FWUP*.DAT` is in STOCK_DIR or OUT.

To compare the speed startup with the default one field by field, pass the default pair as well
(`verify_speed.py DEFAULT_PAIR SPEED_PAIR FINAL PLAIN FUJIMOD_ASSETS`). Every field the packager writes is
the same in both:

- the request;
- the SD board and host bindings, with the transfer divider;
- the handoff ranges;
- the secondary-core release;
- the setup configuration.

So is the stock part of `marble_init.bin`. The only differences are the loader code itself and two
pointers that each point at the same place in their own loader.

## What is and is not verified

- Verified on this machine: the packager reproduces our current card exactly. The speed startup
  matches it everywhere outside the loader code, as listed above. The packed file unpacks to our image
  with the right CRC.
- Not verified here: running the speed loader itself. x70view's emulator test (`test_speed.py`) needs
  FujiMod's native emulator build. The loader binary is FujiMod's published asset
  (`sd-boot-v1-xp5-speed-loader.generated.bin`, fujimod `2e14ebb4c`, the X-H2 speed build). Immanuel
  Lam's X-T5 camera runs used a later build of the same sources that also adds exFAT and the red
  failure lamp.
- **exFAT:** this loader reads FAT32 only, like the one before it, so keep the card FAT32. An exFAT
  card will not boot. exFAT needs that later loader, rebuilt from x70view branch
  `immanuel-lam/xp5-sd-speed-exfat-on-2617` (Arm GNU GCC 9.2.1 toolchain).
- **If a fast-boot card does not boot:** the screen stays black. Pull the battery, take the card out,
  and the camera boots stock from flash. Nothing in flash is written. Copying the previous
  `marble_init.bin` and `ffboot.bin` back to the card returns it to the ~5-6 s loader.
