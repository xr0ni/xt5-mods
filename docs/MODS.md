# Mods — what we have and what's possible

Each mod rides on one of the three hooks described in [HOW_IT_WORKS.md](HOW_IT_WORKS.md):

- **[STILL]** runs when a photo is saved (effects baked into the JPEG)
- **[OSD]** runs when the live-view/menu overlay is drawn
- **[MENU]** / **[FILE]** menu rows and settings storage

"Cheap" = reuses a hook that already works on the camera; mostly a new menu row plus one draw/encode
routine. "Needs RE" = requires new reverse engineering of a firmware subsystem first.

## Shipping (camera-confirmed)

| Mod | Hook | Notes |
|---|---|---|
| Framing Guideline | OSD | Golden ratio, 4 golden spirals, dynamic symmetry |
| Aspect Ratio | STILL+EXIF | 17:6, 65:24 XPAN, 2.39:1, 2.35:1, 1.85:1, 7:6 — JPEG cropped at the encoder (3:2 L/M/S), Exif, preview and thumbnail match; borders and stamp sit inside the crop |
| Surround View | OSD | Live-view crop marking: lines, semi-transparent or black outside the crop |
| Light Leaks | STILL | Subtle/strong × warm/red/rainbow, plus expired film |
| Halation + Mist | STILL | Warm highlight bloom; RED = the soft red disc CineStill 800T puts around lights (a separate engine, from the X-E5 port by standw7); Mist = neutral Pro-Mist diffusion |
| Film Borders | STILL | 35mm negative/slide, instant, thin black, 35-to-120 |
| Date Stamp | STILL | Orange/white/yellow LED, date or time, from the camera clock |
| High ISO NR below -4 | MENU+STILL | OFF / -5 / -6 / -7 |
| JPEG Ultrafine | STILL | FINE JPEGs encoded at the quantizer floor |
| Recipes | MENU+FILE | Load a recipe file from the card and apply it live (film sim, grain, color, tone, WB shift, DR, NR); save to a C1–C7 bank with the camera's own Edit/Save Custom Setting |
| LUT FILM | MENU+FILE | A `.cube` look loaded into the camera's own colour pipeline as NOSTALGIC NEG: live view and JPEG, no time cost |
| Open Gate | WORDS+OSD | 3:2 video from the full sensor height: 4K HQ 3264×2160 with 3:2 live view at 24 / 23.98p, 6.2K 6240×4160; changes wait until the camera is out of MOVIE |

## Built, not yet camera-tested

| Mod | Notes |
|---|---|
| Open Gate: 6.2K live view | 3:2 live view in MOVIE 6.2K, standby and REC (Xcape `f771e58`) |
| Open Gate: 25 / 29.97p | 3:2 live view in 4K HQ at the other two frame rates (Xcape `8a8e768`) |
| Open Gate: playback | The camera plays its own open-gate 4K HQ clips instead of READ ERROR (Xcape `8a8e768`); 6.2K clips still refused |

Plus the framework itself: nested MOD MENU (FILM LOOK / IMAGE / COMPOSE / RECIPE), persistent settings,
and the SD-card mod loader.

## In progress

**LUT** (STILL+FILE). A 3D colour LUT from the card (`FUJIMOD/LUTS/LUT1..7.BIN`, made from any `.cube`
by `tools/lut/cube_to_xlut.py`) grades every JPEG, before the other effects. Camera-confirmed on L JPEGs
(about 2.7 s added per L JPEG). See [LUTS.md](LUTS.md).

**Desqueeze** (OSD/ISP). Anamorphic live-view correction: compress the image height by the lens's
squeeze ratio so the preview looks right. Hooks the live-view display commit (`sub_2EAC2EC`, which
re-programs the HW scaler per frame for both the rear LCD and EVF). A read-only descriptor probe is
shipped to confirm the layer/offsets on camera; the height-compression write is next.

Note on **native recipe banks**: a mod-driven write of a recipe into a C1–C7 bank was investigated and
dropped — the X-T5 routes bank saves through async UI slot state that can't be driven safely from the
mod. The live apply above plus the camera's own Edit/Save Custom Setting gives the same result (a real,
named bank) with no risk.

## Portable from the original FujiMod project

| Idea | Hook | Cost |
|---|---|---|
| Film-sim name on the border / live view | STILL+MENU | cheap (already stubbed in Film Borders) |
| Vignette | STILL | cheap |
| Custom film grain (finer than stock) | STILL | cheap |
| Clarity / local contrast | STILL | needs care (do it sparsely, not full-frame) |
| Dust & scratches overlay | STILL | cheap |
| Split tone / duotone | STILL | cheap |
| Copyright / watermark stamp | STILL | cheap |

## New ideas the engine already supports

**Live view [OSD] — all cheap, same hook as Framing Guideline:**
- Crosshair / center dot
- Extra grid styles (phi grid, diagonal, architecture)
- Active recipe / film-sim name HUD
- Exact battery percentage

**Capture / settings:**
- Unlock stripped video bitrates/modes — needs RE
- Longer interval/bulb timer ranges — needs RE
- Shutter-count display — needs RE (find the actuation counter)

**Computational [STILL, big — full-frame, needs a speed plan first]:**
- Multiple-exposure stacking
- In-camera focus stacking
- Star trails / light-painting accumulation

## The one rule for new STILL effects

The image buffer is uncached and 40 MP. Reading or writing every pixel stalls the save. Anything that
worked touches pixels sparsely or in a small region only (a band, a bloom on a coarse grid). Plan for
that before building a full-frame effect.
