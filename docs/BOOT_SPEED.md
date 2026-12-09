# SD-card boot speed

How long the X-T5 takes from power-on (dials held) to live view with a MODS card, and how the card is
built for it.

| Card | Loader (`marble_init.bin`) | Bytes read from the card | Power-on to live view |
| --- | --- | --- | --- |
| Before the zero-run loader | FujiMod default loader, whole file | 96.7 MB | ~80 s |
| `card-fast` (V1.0, V1.1) | FujiMod default loader, request ABI 3 zero runs, `XCAPE_LEAN=1` | 12.1 MB | ~5-6 s |
| **`card-speed` (fast boot, V1.2)** | FujiMod **speed** loader with exFAT, LZ4 + SD high speed | **4.4 MB** | **~2-3 s** |

**The card can be exFAT** (how cameras and computers format cards over 32 GB) or FAT32. The loaders
before this one read FAT32 only. The ~2.3 s is Immanuel Lam's measurement on an X-T5 4.31 with the same
loader, the same options (`lz4,hs`) and a mod card of the same size, on an exFAT Samsung PRO Ultimate
512 GB (x70view `research/xt5-431/sd-boot-speed.md`). **MODS V1.2 boots from an exFAT card on an X-T5
with every feature working** (2026-12-09, camera test); its boot time has not been measured.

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

**exFAT.** The camera's boot ROM reads `marble_init.bin` from exFAT itself; the loader then has to read
`ffboot.bin` (`FFBOOT.BIN`, any case). The pinned FatFs reads FAT32 only, so when it finds no FAT32
volume the loader opens the file with `fm_exfat` (x70view `decomp/mods/lib/fatfs/exfat.c`). That reader:

- finds the volume at sector 0, or in the first MBR entry that holds one, as the boot ROM does (so an
  MBR card; a GPT-partitioned card does not boot);
- maps the file from the root directory into the same sector runs the FAT32 path uses: one run for a
  contiguous (`NoFatChain`) file, cluster chains joined for a fragmented one.

**Failure lamp.** If the load fails, the loader turns the green lamp off and blinks the error in red
(500 ms on and off, a 1.5 s pause between groups):

| Blinks | Meaning |
| --- | --- |
| 4 | SD card or volume refused |
| 5 | no `FFBOOT.BIN`, or no exFAT volume either |
| 6 | wrong size or a read error |
| 7 | short read |
| 8 | CRC mismatch |

## Building a fast-boot card

The speed startup pair lives outside the repo, in a folder next to `card-fast` (`card-speed` below)
(`marble_init.bin` `e14de7d1`, 151,552 bytes; `ffboot.bin` `4aa12ffc`, the same as `card-fast`). To make
it again:

1. **The loader.** FujiMod has only published the speed loader without exFAT, so it is built from
   x70view branch `immanuel-lam/xp5-sd-speed-exfat-on-2617` (`19ef73436d`) with the pinned Arm GNU GCC
   9.2.1. Build the toolchain with `decomp/toolchain/native/gcc9.py`; point the checkout's `.tools` at
   wherever it was built. Then run:

   ```sh
   cargo run --release --manifest-path tools/sd-card-loaders/Cargo.toml -- sd-boot-v1-xp5-speed
   ```

   It writes `sd-boot-v1-xp5-speed-loader.generated.{bin,json}` (`99c7da7d`, 50,800 bytes), copied to
   `tools/speed/`. As a check, the same toolchain and builder reproduce FujiMod's published speed loader
   (fujimod `2e14ebb4c`, `27742f05`) byte for byte from the commits it came from.
2. **The packager.** In a fujimod checkout (main), put that `.bin`/`.json` over
   `crates/recovery/assets/sd-boot-v1-xp5-speed-loader.generated.*` and run:

   ```sh
   cargo build --release -p fujimod-recovery --bin fujimod-sd-card
   target/release/fujimod-sd-card sd-boot-v1-startup --speed-loader xt5-431 FWUP0030.DAT OUTDIR
   # keep OUTDIR/marble_init.bin + ffboot.bin; DELETE the FWUP0030.DAT copy it leaves in OUTDIR
   ```

   Without `--speed-loader` the same command reproduces `card-fast` byte for byte (marble `13bb314f`,
   ffboot `4aa12ffc`).

Then build as usual with that folder as STOCK_DIR:

```sh
XCAPE_LEAN=1 bash tools/build.sh card-speed OUT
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

So is the stock part of `marble_init.bin`. Field sizes come from the loader ELF. The only differences
are the loader code itself and two pointers that each point at the same place in their own loader.

## What is and is not verified

- **Verified on this machine:**
  - The toolchain reproduces FujiMod's published speed loader exactly.
  - The packager reproduces our current card exactly.
  - The speed startup matches that card in every field the packager writes.
  - The packed file unpacks to our image with the right CRC.
  - The loader's exFAT reader passes its own unit tests (synthetic volumes at 32, 128 and 256 KiB
    clusters, contiguous and chained).
  - The same reader, compiled for the Mac, read our packed `ffboot.bin` back byte for byte from exFAT
    images formatted by macOS (`diskutil`, MBR): a contiguous file, and one forced into 9 fragments, so
    the cluster-chain path ran.
- **Verified on the camera (2026-12-09):** MODS V1.2 on this loader boots an X-T5 from an exFAT card
  (macOS `diskutil`, MBR, 128 KiB clusters), and every feature works. Immanuel Lam also booted the
  loader's sources on an X-T5 from exFAT and FAT32 with an older Xcape card.
- **Not verified here:** the loader in an emulator (x70view's `test_speed.py` needs FujiMod's native
  emulator build), and MODS's own boot time.
- **If a fast-boot card does not boot:** the lamp blinks the error in red (table above). Pull the
  battery and take the card out, and the camera boots stock from flash. Nothing in flash is written.
  On a FAT32 card, copying the previous `marble_init.bin` and `ffboot.bin` back returns it to the
  ~5-6 s loader; on an exFAT card only this loader boots.
