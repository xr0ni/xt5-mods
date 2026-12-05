<div align="center">

<h1><img src="docs/media/icon.svg" width="68" height="68" align="absmiddle" alt=""> &nbsp;Fuji Xcape</h1>

![Camera](https://img.shields.io/badge/Fujifilm-X--T5-1A1B1D)
![Firmware](https://img.shields.io/badge/firmware-4.31-1A1B1D)
![Reversible](https://img.shields.io/badge/100%25-reversible-3fa34d)
![Boots from](https://img.shields.io/badge/boots%20from-SD%20card-1A1B1D)
![Boot](https://img.shields.io/badge/boot-~5s-3fa34d)

</div>

**Unlock your Fujifilm X-T5 — a full custom menu, film effects baked into your JPEGs, live-view
overlays and recipe slots, all loaded from an SD card and 100% reversible.**

Fuji Xcape adds a complete interface the X-T5 never shipped: a full-screen **XCAPE menu** with live
sliders and 2-D editors, film-stock light leaks, halation and borders printed straight into your
JPEGs, golden-ratio overlays on live view, and C1–C7 recipe slots. No computer, no permanent changes.

> ### 🛡️ You can't brick your camera
> Everything runs from the SD card. Nothing is ever written to internal flash. **Pull the card and
> your X-T5 is 100% stock** — that's the whole safety model. If anything ever hangs: battery out,
> card out, power on. You're back to normal.

## Demo

<table>
<tr>
<td width="50%"><img src="docs/media/screen-menu.png" alt="Full-screen XCAPE menu"><br><sub><b>Full-screen XCAPE menu</b> — ten tabs, drawn in the camera's own UI font</sub></td>
<td width="50%"><img src="docs/media/screen-sliders.png" alt="Live in-row sliders"><br><sub><b>Live sliders</b> — tone, color and sharpness adjust with the dial, right in the row</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/media/screen-wbshift.png" alt="WB-shift 2-D editor"><br><sub><b>WB-shift editor</b> — a live red/blue grid, dials on each axis</sub></td>
<td width="50%"><img src="docs/media/screen-recipes.png" alt="C1–C7 recipe banks"><br><sub><b>Recipes</b> — load a film recipe and save it to a C1–C7 custom bank</sub></td>
</tr>
</table>

<sub>Screens rendered by the project's own emulator — the exact OSD plane the camera draws. Sample JPEGs (Light Leaks, Halation, Film Borders) on real photos coming soon.</sub>

**What it's for:**
- A **real custom menu** inside the camera — not a settings hack, a full tabbed UI with live editors.
- Get the film-recipe look (grain, halation, borders) **baked into your JPEGs** — no Lightroom.
- Add **composition overlays** (golden ratio, spirals) the X-T5 doesn't have.
- Load a film recipe from the card and **apply it live** — then save it to a C1–C7 bank with the camera's own Edit/Save Custom Setting.

## The XCAPE menu

A full-screen interface that opens over live view, with ten tabs — MY, REC, EXPOSE, LOOK, FOCUS,
AUDIO, MONITOR, SETUP, XCAPE, STILLS — drawn in the camera's own UI font:

- **Live sliders** — highlight/shadow tone, color, sharpness and NR adjust in place with the command
  dial; **Q** resets to default.
- **2-D editors** — WB shift on a live red/blue grid, mono warm/cool tint, kelvin and more.
- **Recipes** — load a recipe file from the card, preview it live, and save it into a C1–C7 custom bank.
- **Fast** — key presses draw in ~30 ms, and the card boots in **~5–6 s** with the lean build.

## What you get

| Mod | What it does |
|---|---|
| **XCAPE menu** | A full-screen, tabbed in-camera UI with live sliders and 2-D editors (above) |
| **Framing Guideline** | Golden-ratio, golden-spiral and dynamic-symmetry overlays on live view |
| **Aspect Ratio** | Crops JPEGs to 17:6, 65:24 XPAN, 2.39:1, 2.35:1, 1.85:1 or 7:6, with matching Exif, preview and thumbnail |
| **Surround View** | Marks the crop in live view: edge lines, or the area outside it semi-transparent or black |
| **Light Leaks** | Analog light-leak and expired-film color washes on your JPEGs |
| **Halation / Mist** | Warm highlight bloom, plus a Pro-Mist-style diffusion glow |
| **Film Borders** | Film-stock borders (35mm negative/slide, instant, etc.) printed into the shot |
| **Date Stamp** | Retro date/time stamp in the corner, in orange/white/yellow LED styles |
| **High ISO NR below -4** | Pushes noise reduction below the stock minimum |
| **JPEG Ultrafine** | Encodes FINE JPEGs at the quantizer floor for maximum quality |
| **Recipes** | Load a film recipe from the card and apply it live (film sim, grain, color, tone, WB shift, DR, NR); save to a C1–C7 bank with the camera's own Edit/Save Custom Setting |

**Status:** the mods above are **camera-confirmed** ✓ on X-T5 firmware 4.31. Full list and roadmap:
**[docs/MODS.md](docs/MODS.md)**.

## Install (no building required)

1. Format an SD card (FAT) and label it `FUJIMOD`.
2. Copy the three files from a release (`ffboot.bin`, `marble_init.bin`, `FUJIMOD/XCAPE.BIN`) to the
   card root.
3. Put the card in the camera. Hold the **front dial + rear dial** while powering on (the lean card
   boots in ~5–6 s).
4. Open **MENU → SET UP (wrench) → MOD MENU**, or the full-screen **XCAPE** menu.

**Recovery:** if anything hangs, pull the battery, remove the card, and power on normally — you're
back to stock. Never put a `FWUP*.DAT` firmware file on the card, and never confirm a firmware
update prompt.

## How it works

The camera can boot its main application from the SD card instead of flash. Fuji Xcape replaces that
application with a stock copy plus a tiny **loader**. The loader waits until you open the menu, then
patches a handful of firmware functions in RAM so our code runs at the right moments — when the menu
is drawn, when a photo is saved, and when the live-view overlay is composited. The mods draw into
those buffers or adjust settings; your preferences are saved to a file on the card. Deeper dive:
**[docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md)**.

Everything is tested before it touches a camera: the build runs the mod's real code under an
emulator (`builder/emu_mod_menu.py`) and renders the menu — the screenshots above come straight from
it.

## For developers

- **[docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md)** — architecture: boot, loader, hooks, settings.
- **[docs/MODS.md](docs/MODS.md)** — the mod catalog and ideas.
- **[docs/BUILDING.md](docs/BUILDING.md)** — build from source and add your own mod.
- **[docs/DEVLOG.md](docs/DEVLOG.md)** — raw chronological engineering log (every experiment and
  camera result). Dense; only needed when you're changing low-level behavior.
- **[firmware/xt5-431/](firmware/xt5-431/)** — the X-T5 4.31 symbol and target data the mods are
  built against.

## Repository layout

| Path | What |
|---|---|
| `mod/xt5-setup-category/` | The mods themselves — C + a little AArch64 assembly. `items.c` defines the MOD MENU; the rest are the effects and the XCAPE UI |
| `mod/xt5-core/` | The loader "core" that runs on the camera and loads the mods from the card |
| `loader/` | The first-stage loader stub that the SD card boots into |
| `builder/` | Python scripts that assemble the SD card image and run the emulator check before you flash |
| `tools/` | Build scripts — `build.sh` builds the whole card from source (clang + Python, no WSL) |
| `toolchain/include/` | Vendored mod ABI headers (`x70mod.h` hooks, `fm_color.h`) the mods compile against |
| `firmware/xt5-431/` | Vendored X-T5 4.31 symbols and target config |
| `docs/` | Documentation |

Personal research project. The X-T5 is not officially modifiable; this is reverse-engineering research
on hardware we own.
