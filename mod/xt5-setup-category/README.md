# The mods (`xt5-setup-category`)

The source for the MOD MENU and every effect. See [../../docs/HOW_IT_WORKS.md](../../docs/HOW_IT_WORKS.md)
for the architecture and [../../docs/BUILDING.md](../../docs/BUILDING.md) for how to build and add a
mod. The MOD MENU is a nested menu (MOD MENU → FILM LOOK / IMAGE / COMPOSE) injected into the SET UP
tab; values persist in `FUJIMOD/XT5MOD.BIN` on the card.

## The framework

| File | Role |
|---|---|
| `items.c`, `items.h` | The menu table — label + choices per row, grouped into categories. Edit this to add a row. |
| `menu.c` | Menu injection: hands the firmware our nodes, manages the shared text slots, loads/saves settings. |
| `menu_hooks.S` | Hooks on the firmware's setting entry points so our rows behave like real settings. |
| `osd.c`, `osd.h` | The live-view/overlay draw hook and the line/rectangle drawing API (`fm_osd_*`). |

## The effects

Each is a self-contained drawer that runs at the still-save or OSD hook:
`framing.c` (guidelines), `leaks.c` + `light_leaks.c` (light leaks), `halo.c` + `halo_*.c`
(halation/mist), `border.c` + `borders.c` (film borders), `stamp.c` + `datestamp.c` (date stamp),
`nr.c` (high-ISO NR), `jpeg.c` (JPEG ultrafine), `recipe.c` (recipe loader, in progress).
`font.c`, `smooth.c`, `mem.c` and the `*.h` headers are shared helpers.

## Limits

- Mods start at the first MENU open after boot (when the loader runs).
- A menu screen holds at most 8 rows and 12 custom text labels.
- The still image buffer is uncached 40 MP — effects must touch pixels sparsely or in a small
  region, never the whole frame per pixel, or the save stalls.
