# LUTs on stills

**Status: camera-confirmed on L JPEGs** (X-T5 4.31: the three sample looks in LUT 1-3 all applied).
The LUT pass adds about **2.7 s** to an L JPEG (measured on the camera, see [Speed](#speed)).

The **LUT** row on the XMOD menu's **TONE** tab grades every JPEG through a 3D colour look-up table from the
SD card. It runs before the other still effects (halation, leaks, grain, tone, matte, borders, stamp), so
they sit on the graded picture. The JPEG, its preview and its thumbnail all show the grade.

## Putting a LUT on the card

Any 3D `.cube` "look" LUT made for Rec.709/sRGB images works (any `LUT_3D_SIZE`, with or without
`DOMAIN_MIN`/`DOMAIN_MAX`).

### Mac app (drag and drop)

`LUT Converter.app` does the conversion with no Python: insert the SD card, open the app, pick the first
slot, and drop one or more `.cube` files on the window. For each file it asks for the name the XMOD menu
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
[XMOD.md](XMOD.md#the-one-rule-for-new-still-effects) warns about. Reads use the fast path from
`scratch.h`, like GRAIN and TONE.

In a diagnostic build (`FM_DIAG=1`; release builds leave it out), each shot's time is logged to `FUJIMOD/LUTTIME.TXT` (written when any XMOD menu row is changed, so it never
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

## LUT FILMS: your LUTs as film simulations

**Status: camera-confirmed** in XMOD 1.6 on an X-T5 4.32 (2026-12-14: the rows, their names and letter
icons, and the looks). LUT OPACITY is emulator-tested only so far. It follows sawdsawd's camera-proven X-T5
4.31 LUT films (x70view `film_lut`) and replaces the LUT FILM row of 1.5 (the LUT on NOSTALGIC NEG's slot).

Each `FILM<n>.BIN` on the card is a film simulation of its own, listed **after NOSTALGIC NEG** in
FILM SIMULATION, in the Q menu and in the film pop-up, under its LUT's name (`FILM0.BIN` is **REC.709**).
Up to 8. Pick one like any film: the look is in live view, the JPEG and in-camera RAW conversion, at no
extra time per shot. NOSTALGIC NEG stays the stock film. The **LUT** row still works on its own, on any
film.

**TONE → LUT OPACITY** (100%, 75%, 50%, 25%) sets how strongly the selected LUT film applies over the
plain REC.709 rendering. Each LUT film keeps its own; they are saved in `FUJIMOD/LUTS/OPACITY.TXT`.

| row | file | what you get |
|---|---|---|
| REC.709 | `FUJIMOD/LUTS/FILM0.BIN` | a plain, neutral Rec.709 rendering |
| the LUT's name | `FUJIMOD/LUTS/FILM1.BIN` .. `FILM7.BIN` | that slot's `.cube` on top of the Rec.709 rendering |

The rows follow the files on the card: a missing file has no row. The converters write the FILM files
next to the LUT files: the Mac app and `cube_to_xlut.py` make `FILM<n>.BIN` from each `.cube`, plus
`FILM0.BIN` once. For LUT files that are already on a card:

```sh
python tools/lut/film.py /Volumes/CARD     # FILM0.BIN, and FILM<n>.BIN for each LUT<n>.BIN without one
```

A FILM file made from the `.cube` is closer to it than one made from a `LUT<n>.BIN`.

Good to know:
- Press MENU once after power-on (it loads XMOD), as for every mod. Until then a selected LUT film shows
  as NOSTALGIC NEG and its row has no name.
- **Live view** builds its colour table when its processing restarts, so it shows a new LUT film once the
  menu closes. JPEGs use it straight away.
- Without the card the camera has no rows for the LUT films: pick a stock film before you take the card out.

### How LUT FILMS work

The method is sawdsawd's X-T5 4.31 research (x70view `research/xt5-431/film-lut`, `lut-film-rows.md`:
`make_hw_table.py`, `flog2_base.py`, `film_rows.py` and the `film_lut` module), which showed it working on
the camera.

- **The rows** (`builder/film_rows.py`, on the card): FILM SIMULATION's value list gets UI and stored codes
  27..34, which map to NOSTALGIC NEG's other codes, so every stock check sees NOSTALGIC NEG. The FILM
  SIMULATION, Q and pop-up lists get 8 rows after NOSTALGIC NEG whose name and icon are runtime text slots.
  `lutfilm.c` takes out the rows past the last file and writes the names.
- **Processing index 14**, which no film uses: its tone selectors pick curve 9 (unused, given the FILM
  files' log encoding `E(x) = log2(1 + 128x) / log2(129)`), its colour and luma selectors a zero key
  (neutral) and its 3D table type 2. While a LUT film is selected, the image task's job copy moves
  NOSTALGIC NEG's index 12 to 14 (four hooked calls), and table 2 holds the LUT. Otherwise table 2 is
  NOSTALGIC NEG's own again.
- The X-T5 has four hardware 3D colour tables (`0x1bdaea0 + type × 0xb640`), 17³ nodes of 12-bit Adobe
  RGB. A FILM file's table maps each node to: decoded linear → BT.709 primaries → metered grey at 18% →
  BT.709 OETF → your `.cube` → back to the camera's Adobe RGB output. LUT OPACITY blends it node by node
  with `FILM0.BIN`'s.
- `tools/lut/film.py` (and the Mac app, byte-identical) do the maths offline. The camera only checks the
  file, copies it in and repacks the two prepared still buffers with the camera's own packer
  (`0x137ab88`).
- **Icons** (`filmicon.c`, `tools/film_icons.py`): each row gets the stock ETERNA film-frame icon with its
  LUT's first letter (REC.709 "R", an untitled slot its digit) in the caption, list and Q sizes. The
  letters are Source Sans 3 Bold outlines (SIL Open Font License, `tools/fonts/`). The camera builds them
  in RAM and answers 24 new icon ids through four gates on the section-6 icon getters, with the ten
  "is this an icon" bounds raised; every word is checked against stock first. Without them the rows show
  their names in the icon boxes, as before.
- The menus pick the selected row from the internal code, which the LUT films share with NOSTALGIC NEG:
  XMOD's hook on `ui_property_current_option` answers the stored LUT row instead.
- At first use the camera checks that table 2 is the stock bytes and the rows are on the card; otherwise
  it changes nothing. The stock table, the loaded file and FILM0 (3 × 47,168 bytes) come from the
  firmware heap. Every address is the same on 4.31 and 4.32 except the job copy (`fm_target.h`).

File (`FILM<n>.BIN`, 46,912 bytes): `"XFLM"`, version 1, a 32-bit word sum, the table size, the three
76-byte tone records, padding to 256, then 18³ quads of u16 `{R, G, B, 0}` (R fastest).

The trace records each switch (event `LUTFILM`: the row + 1, 0 for none, and `fm_film_status`): 1 on, 2 file missing,
3 bad file, 4 no heap, 5 not stock or no rows on the card (nothing written), 6 page mapping failed, 7 still buffers
not ready yet (tried again).
