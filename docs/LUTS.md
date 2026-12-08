# LUTs on stills

**Status: camera-confirmed on L JPEGs** (X-T5 4.31: the three sample looks in LUT 1-3 all applied).
The LUT pass adds about **2.7 s** to an L JPEG (measured on the camera, see [Speed](#speed)).

The **LUT** row on the MODS menu's **TONE** tab grades every JPEG through a 3D colour look-up table from the
SD card. It runs before the other still effects (halation, leaks, grain, tone, matte, borders, stamp), so
they sit on the graded picture. The JPEG, its preview and its thumbnail all show the grade.

## Putting a LUT on the card

Any 3D `.cube` "look" LUT made for Rec.709/sRGB images works (any `LUT_3D_SIZE`, with or without
`DOMAIN_MIN`/`DOMAIN_MAX`).

### Mac app (drag and drop)

`LUT Converter.app` does the conversion with no Python: insert the SD card, open the app, pick the first
slot, and drop one or more `.cube` files on the window. For each file it asks for the name the MODS menu
shows (filled in from the `.cube`, tidied: "Presetpro - Kodachrome 64.jpg" becomes "Kodachrome 64"), then
writes `FUJIMOD/LUTS/LUT<n>.BIN` on the card (several files fill consecutive slots). Without a card, "Choose Folder…" saves into
`FUJIMOD/LUTS` under any folder. The files are byte-identical to the Python converter's.

```sh
sh tools/lut/mac/build_app.sh            # -> build/mac/LUT Converter.app (Xcode command-line tools)
```

The app is signed ad hoc, so the first launch needs right-click → Open. A prebuilt copy is in
`tools/lut/mac/LUT-Converter.zip`.

### Python (any computer)

Python 3, no packages:

```sh
python tools/lut/cube_to_xlut.py MyLook.cube 1 /Volumes/FUJIMOD
#   -> /Volumes/FUJIMOD/FUJIMOD/LUTS/LUT1.BIN   then pick "LUT 1" on the TONE tab
```

There are seven slots, `LUT1.BIN` to `LUT7.BIN`. The menu shows each slot's name from its file ("1: TEAL-ORANGE"; the .cube's TITLE, or its file name, with a pack's brand prefix and image extension dropped), "LUT n" for a file without a name, and "LUT n (EMPTY)" for a missing one. Names are read from the file headers when the menu first opens and each time the LUT list opens. A LUT is
read from the card when you pick its row, or at the first shot after a power-on. Replacing a file
takes effect when you pick its row again or power-cycle.

The converter has built-in test looks, so you don't need a third-party LUT to try it:
`sample:teal-orange` (obvious on purpose), `sample:bleach`, `sample:mono-red` and `sample:identity`
(no change).

```sh
python tools/lut/cube_to_xlut.py sample:teal-orange 1 /Volumes/FUJIMOD
```

**Log LUTs don't fit.** A LUT that expects F-Log or other log footage (for example Fujifilm's F-Log →
ETERNA) is meant for log video. On a normal JPEG it gives the wrong look.

## How it works

- **Offline (`tools/lut/xlut.py`).** The camera's developed image is full-range BT.601 YCbCr 4:2:2,
  8-bit (the plane the JPEG encoder is given). The converter samples the `.cube` on a 17 × 17 × 17 grid
  laid directly over that YCbCr cube. Each node holds the node plus the change the `.cube` makes to
  that colour. So an identity `.cube` is an exact no-op, and colours outside the RGB gamut take the
  change of the nearest in-gamut colour.
- **On the camera (`mod/xt5-setup-category/lut.c`).** Each pixel is one tetrahedral interpolation in
  YCbCr. There's no colour conversion and only integer maths (the mod is built
  `-mgeneral-regs-only`). A node is one 64-bit word with three 21-bit lanes, so the three channels
  blend in one multiply-add per corner. A 4:2:2 pair is ONE lookup at the pair's mean luma and its
  shared chroma: that gives the pair's Cb/Cr, and each pixel's luma follows from the mean's luma plus
  the tetrahedron's luma slope (exact while both pixels fall in the same tetrahedron). A run of
  identical pairs reuses the last result. The table is 39 KB in the mod's BSS.
- **Accuracy** (`tools/lut/tests/test_xlut.py`, compared with the `.cube` applied per pixel in floating
  point): mean error 0.2–0.6 codes, 99% within 4 codes, worst 5–6 codes on a hard-clipping
  black-and-white look. The limit is the 17³ grid, the same size as Fujifilm's own film tables.
- **Tests.** `builder/emu_ports.py` (`ports lut ok`) runs the ARM build in the emulator. It checks that
  the output is bit-exact to the Python copy of the kernel, that identity and OFF change nothing,
  that row padding is untouched, and that a corrupt file is refused.

**Limits.** JPEG only, like every still effect: HEIF skips the step this hooks. RAW files are not
graded. Live view does not show the LUT.

## Speed

The LUT is a full-frame pass (40 MP at L), the kind of work
[MODS.md](MODS.md#the-one-rule-for-new-still-effects) warns about. Reads use the fast path from
`scratch.h`, like GRAIN and TONE.

In a diagnostic build (`FM_DIAG=1`; release builds leave it out), each shot's time is logged to `FUJIMOD/LUTTIME.TXT` (written when any MODS menu row is changed, so it never
costs shot time): total, uncached plane reads, lookups, writes, in microseconds, for the last 8 shots.
On the camera, an L JPEG with LUT 1:

| total | plane reads | lookups | plane writes |
|---|---|---|---|
| 2.70 s | 1.01 s | 1.65 s | 0.04 s |

About 95 instructions per pixel pair (emulator, `LUT_PROFILE=1`). Things tried that did not help:
`-O2` for `lut.c` (no change in instruction count), and loading the next row while the current one is
graded (slower: the uncached loads stall the core when issued, so nothing overlaps).

Next steps if it needs to be faster: fold the LUT into the GRAIN+TONE single pass (one read and write
of the frame for all of them, saving about 1 s when stacked), split rows across both cores, or make the
plane readable through the cache.

DIAG.TXT also has `lut st<status> slot<n> runs<n> ticks<n>` (status 1 ready, 2 file missing or short,
3 bad header, 4 bad checksum).
