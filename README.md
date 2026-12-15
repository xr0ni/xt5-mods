<div align="center">

**Film looks, LUT film simulations, open-gate video, custom crops and composition tools for the
Fujifilm X-T5 (firmware 4.32). They load from an SD card and are 100% reversible.**

</div>

> **XMOD is a fork of [Fuji Xcape](#credits),** the X-T5 SD-card mod that I co-authored. It keeps
> Xcape's loader, hooks and still-effects engine, and changes what sits on top: a smaller menu with
> only our features, an XMOD badge on live view, user-typed aspect ratios, and `.cube` LUTs with a Mac
> converter app, both as a JPEG grade and as film simulations of their own (**LUT FILMS**).

> ### 🛡️ You can't brick your camera
> Everything runs from the SD card and nothing is written to internal flash. **Pull the card and the
> X-T5 is 100% stock.** If anything ever hangs, take the battery out, take the card out and power on.
> You're back to normal.

## Screens

<table>
<tr>
<td width="50%"><img src="docs/media/mods-liveview.png" alt="Live view with the XMOD badge and a 2.39:1 crop"><br><sub><b>Live view</b>: the XMOD badge shows the mod is loaded, and Surround View shades everything outside a custom 2.39:1 crop</sub></td>
<td width="50%"><img src="docs/media/mods-film.png" alt="XMOD menu, FILM LOOK tab"><br><sub><b>XMOD menu</b>: five tabs in the camera's own UI font. FILM LOOK holds the effects baked into the JPEG</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/media/mods-tone.png" alt="TONE tab with the LUT and LUT OPACITY rows"><br><sub><b>TONE</b>: a <code>.cube</code> LUT from the card, LUT OPACITY for the LUT films, then vignette, highlight roll-off and split toning</sub></td>
<td width="50%"><img src="docs/media/mods-image.png" alt="IMAGE tab with OPEN GATE"><br><sub><b>IMAGE</b>: noise reduction below the stock minimum, JPEG ultrafine and OPEN GATE 3:2 video</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/media/mods-compose-custom.png" alt="COMPOSE tab with a custom aspect ratio"><br><sub><b>COMPOSE</b>: framing guides, aspect-ratio crops (including your own ratio), surround view, digital crop, matte and desqueeze</sub></td>
<td width="50%"><img src="docs/media/mods-ratio.png" alt="Custom aspect ratio editor"><br><sub><b>Custom aspect ratio</b>: type any width:height with the dials; it is saved to the card</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/media/lut-converter.png" alt="LUT Converter for macOS"><br><sub><b>LUT Converter for macOS</b>: drop <code>.cube</code> files on the window and they are written to the card's LUT slots, with their LUT FILMS files</sub></td>
<td width="50%"></td>
</tr>
</table>

<sub>The camera screens are rendered by the project's emulator, which runs the mod's real code (XMOD V1.6,
firmware 4.32) and saves the exact overlay plane the camera draws, in the camera's UI font. The live-view
scene behind the badge is a generated placeholder. The LUT Converter image is the app's own window render.
The LUT FILMS rows live in the camera's own FILM SIMULATION, Q and film pop-up menus, so they are not shown
here.</sub>

## What's in it

| Tab | Row | What it does |
|---|---|---|
| **FILM LOOK** | Light Leaks | Analog light-leak and expired-film colour washes |
| | Halation | Warm highlight bloom (SUBTLE / MEDIUM / STRONG), a CineStill-style red disc around lights (RED LIGHT / MEDIUM / STRONG), or a Pro-Mist-style diffusion glow (MIST / MIST STRONG) |
| | Film Borders | 35mm negative/slide, instant, thin black, 35-to-120 |
| | Date Stamp | Retro LED date or time in orange, white or yellow |
| | Grain | Film grain, weak/strong × small/large |
| **TONE** | **LUT** | Grades every JPEG through a `.cube` look from `FUJIMOD/LUTS` (7 slots). See [docs/LUTS.md](docs/LUTS.md) |
| | **LUT Opacity** | The strength of the selected LUT film (100 / 75 / 50 / 25%), kept per film. See **LUT FILMS** below |
| | Vignette | Darkened corners |
| | Highlight Roll-off | Softer, film-like highlight shoulder |
| | Split Toning | Coloured shadows and highlights, with presets, plus **Party Flash** weak/strong: a faint green in the shadows, for direct flash |
| **COMPOSE** | Framing Guideline | Golden ratio, golden spirals and dynamic symmetry on live view |
| | Aspect Ratio | Crops the JPEG to 17:6, 65:24 XPAN, 2.39:1, 2.35:1, 1.85:1, 7:6 or **Custom** (any ratio you type), with matching Exif, preview and thumbnail |
| | Surround View | Marks the crop on live view: lines, semi-transparent or black outside it |
| | Digital Crop | In-camera crop zoom |
| | Matte | A black or white matte around the picture |
| **IMAGE** | High ISO NR | Noise reduction below the stock minimum (−5 to −7) |
| | JPEG Ultrafine | FINE JPEGs encoded at the quantizer floor |
| | **Open Gate** | **3:2 video** from the full sensor height: 4K HQ records 3264×2160 (3:2 live view, `[4K]3:2`, no `CROP 1.23x`) and 6.2K records 6240×4160 (`[6.2K]3:2`). Live view is 3:2 in both, at 23.98, 24, 25 and 29.97p. The files are correct; in-camera playback draws open-gate clips too tall, and 6.2K clips show READ ERROR in playback. Q leaves it alone (it is a video mode, not an effect) |
| **FILM SIMULATION** (camera menu) | **LUT FILMS** | Up to 8 of your `.cube` looks as film simulations of their own, after NOSTALGIC NEG in FILM SIMULATION, the Q menu and the film pop-up, each with its LUT's name and a film-frame icon with its first letter. They run in the camera's own colour pipeline: live view, the JPEG and in-camera RAW conversion, at no extra time per shot. NOSTALGIC NEG stays stock. See [docs/LUTS.md](docs/LUTS.md#lut-films-your-luts-as-film-simulations) |
| **RECIPE** | | Load a film recipe from the card and apply it live; save it to a C1–C7 bank with the camera's own Edit/Save Custom Setting |

Effects are baked into the JPEG when it is saved, and in-camera RAW conversion runs them too. The heavy
ones run on all four of the camera's cores: LUT, halation, leaks, grain, tone and matte together take
about 1.7 s on an L JPEG (6.6 s on one core). Full
list, status and roadmap: [docs/XMOD.md](docs/XMOD.md).

## Install

XMOD runs on **X-T5 firmware 4.32**: download the card zip from the
[latest release](https://github.com/PrototypeATL/xt5-mods/releases/latest). For firmware 4.31, use the
[V1.5 4.31 release](https://github.com/PrototypeATL/xt5-mods/releases/tag/v1.5-4.31); it has no LUT FILMS.

1. Format an SD card in the camera, or on a computer as exFAT or FAT32 with an MBR (Master Boot Record)
   partition map. The fast-boot loader reads exFAT and FAT32 and reaches live view in about 2-3 s
   ([docs/BOOT_SPEED.md](docs/BOOT_SPEED.md)).
2. Copy `ffboot.bin`, `marble_init.bin` and the `FUJIMOD` folder from the release zip (or a build) to the
   card root. Updating: replace `ffboot.bin`, `marble_init.bin`, `FUJIMOD/XCAPE.BIN` and `FUJIMOD/RECIPES`,
   and keep your `FUJIMOD/LUTS`, `RATIO.TXT` and `XT5MOD.BIN` (your settings).
3. Put the card in the camera. Hold the **front dial + rear dial** while powering on.
4. Press **MENU** once (this loads the mods; the stock menu is unchanged) and close it again. Then, on
   the shooting screen, **push the front command dial** to open the XMOD menu. The **XMOD** badge on
   live view shows they are loaded. The dial push does nothing while the camera MENU is open, in playback,
   or for a moment while a photo is being saved (a ring of dots turns beside the badge until it is on
   the card).

**Recovery:** if anything hangs, pull the battery, remove the card and power on normally. You're back
to stock. Never put a `FWUP*.DAT` firmware file on the card, and never confirm a firmware update prompt.

## LUTs

Any 3D `.cube` "look" LUT for Rec.709/sRGB images works. Convert it once on a computer:

- **Mac:** open **LUT Converter** (`tools/lut/mac/LUT-Converter.zip`, or build it with
  `sh tools/lut/mac/build_app.sh`), insert the card, pick a slot and drop `.cube` files on the window.
  It asks for the name the XMOD menu shows for each one (filled in from the file).
  The first launch needs right-click → Open, because the app is signed ad hoc.
- **Any computer:** `python tools/lut/cube_to_xlut.py MyLook.cube 1 /Volumes/CARD` (Python 3, no packages).

Then pick it under **TONE → LUT** in the XMOD menu, where each slot shows its name ("1: KODACHROME 64").
**Q** in the XMOD menu turns every effect off in one go. A LUT adds about 0.5 s to an L JPEG. Details:
[docs/LUTS.md](docs/LUTS.md).

**LUT FILMS**: the converters also write a `FILM<n>.BIN` for each LUT (plus `FILM0.BIN`, plain REC.709).
Each one is a film simulation of its own, listed after NOSTALGIC NEG in FILM SIMULATION, the Q menu and the
film pop-up, with its name and a letter icon. Pick one like any film. **TONE → LUT OPACITY** sets the
selected LUT film's strength; each film keeps its own (`FUJIMOD/LUTS/OPACITY.TXT`). Press MENU once after
power-on (it loads XMOD) before the names and icons show, and pick a stock film before taking the card out.

## How it works

The camera can boot its main application from the SD card instead of flash. This replaces that
application with a stock copy plus a small **loader**. When you first open the menu, the loader patches
a handful of firmware functions in RAM so the mods run at the right moments: when a photo is saved,
when the live-view overlay is drawn and when a key is pressed. Settings are saved to files on the card.
Deeper dive: [docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md).

Everything is tested before it touches a camera. The build runs the mod's real code under an emulator
(`builder/emu_mod_menu.py`, `builder/emu_ports.py`), checks the menu and the still effects, and renders
the screens above.

## Building

See [docs/BUILDING.md](docs/BUILDING.md). In short: clang/lld and Python, then
`XCAPE_TARGET=xt5-432 XCAPE_LEAN=1 bash tools/build.sh <stock-card-dir> <out-dir>` (leave out
`XCAPE_TARGET` for 4.31). The build runs the emulator checks; `XMOD_NO_EMU=1` skips them.

| Path | What |
|---|---|
| `mod/xt5-setup-category/` | The mods: C plus a little AArch64 assembly. `xcape.c` is the XMOD menu, `items.c` the settings |
| `mod/xt5-core/` | The loader core that runs on the camera and loads the mods from the card |
| `loader/` | The first-stage loader stub the SD card boots into |
| `builder/` | Card assembly and the emulator checks |
| `tools/lut/` | `.cube` converter (Python) and the macOS LUT Converter app |
| `firmware/xt5-432/`, `firmware/xt5-431/` | X-T5 4.32 and 4.31 symbols and target data |
| `docs/` | Documentation |

## Credits

XMOD is built on **Fuji Xcape**, co-authored by Surgeon (EscapeTheShackles) and me (whoschandler). The
loader, hooks, emulator and most of the still effects come from Xcape. XMOD adds the reworked menu, the
live-view badge, custom aspect ratios and LUTs. LUT FILMS are a port of sawdsawd's X-T5 LUT films (hardware
3D table research, film rows, processing slot 14). The LUT film icons' letters are
[Source Sans 3](https://github.com/adobe-fonts/source-sans) Bold outlines (SIL Open Font License,
`tools/fonts/`).

Personal research project for firmware 4.32 (4.31 up to V1.5). The X-T5 is not officially modifiable; this is
reverse-engineering research on hardware we own.
