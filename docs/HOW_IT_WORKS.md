# How Fuji Xcape works

A plain-English tour of the architecture. No addresses or byte offsets here — those live in
[DEVLOG.md](DEVLOG.md) and the [firmware data](../firmware/xt5-431/) if you need them.

## The big picture

```
  SD card (label FUJIMOD)                 Camera RAM at boot
  ┌─────────────────────────┐            ┌────────────────────────────┐
  │ ffboot.bin              ─┼──loads────▶│  Stock application (APP_A)  │
  │  (camera application +   │            │  + our loader stub          │
  │   our loader stub)       │            └──────────────┬─────────────┘
  │ marble_init.bin          │                           │ you open MENU
  │  (boot integrity blob)   │                           ▼
  │ FUJIMOD/                 │            ┌────────────────────────────┐
  │   XCAPE.BIN  ───reads────┼───────────▶│  Loader copies XCAPE.BIN    │
  │   (all the mods)         │            │  into free RAM, patches a   │
  │   XT5MOD.BIN (settings)  │◀──saves────│  few functions, runs mods   │
  │   DIAG.TXT   (log)       │            └────────────────────────────┘
  └─────────────────────────┘
```

Everything is on the card. A normal boot without the card is completely stock.

## 1. Booting from the card

The X-T5 can load its main application ("APP_A") from an SD card instead of internal flash. We use
that path. Our `ffboot.bin` is the stock application with one tiny addition: a **loader stub**
wedged into unused space. `marble_init.bin` is a small integrity blob the boot ROM checks; we
regenerate it so the modified `ffboot.bin` passes.

Important constraint we learned the hard way: **only the main application comes from the card.** The
rest of the firmware still loads from internal flash. So all of our on-card changes have to live in
that one application image; anything else we need, we patch in RAM at runtime.

## 2. The loader

The loader stub does nothing until you open the menu for the first time after boot. Then it:

1. Reads `FUJIMOD/XCAPE.BIN` from the card into a free region of RAM.
2. Makes that region executable.
3. **Installs hooks** — it overwrites a few branch instructions in the stock firmware so that, at
   specific moments, execution jumps into our code instead. Each hook records the original
   instruction so we only ever patch the exact spots we mean to.
4. Flushes the CPU caches so the new code actually runs.

From then on, every time the relevant firmware function runs, our code gets a turn.

Two rules that cost us several camera freezes, now baked in:
- The firmware restores some of those patched instructions on its own: about 21.5-25 seconds after
  power-on it reloads a whole block of its code (section 5, `0x28eb000..0x3400000`) from flash, and 14 of
  our 15 hooks are in it (opening MODS, its buttons, every still effect). The one hook outside it, the
  on-screen display hook, asks the loader to check the others on every displayed frame. A hook seen back
  at its stock value twice in a row is installed again, with the same checks as the first install. The
  loader also checks on every camera mode change and whenever the menu opens. DIAG.TXT counts the
  reinstalls (`rehook`), and the emulator check simulates the reload.
- APP_A's memory pages are read-only by default. The loader must explicitly make any page a mod
  writes to writable first.

## 3. The hooks — where our code runs

There are three moments we hook into:

| Hook | Fires when… | Used by |
|---|---|---|
| **Menu** | the firmware looks up a menu page/row | the MOD MENU itself, settings |
| **Still save** | a photo has been developed and is about to be JPEG-encoded | Light Leaks, Halation, Film Borders, Date Stamp, JPEG Ultrafine |
| **OSD** | the live-view / menu overlay is composited | Framing Guideline, any on-screen overlay |

### The MOD MENU

The camera's menus are a tree of nodes looked up by numeric id. We inject a new "MOD MENU" branch
into the SET UP tab by handing the firmware our own nodes when it asks for them, while leaving every
stock menu untouched. Sub-categories (FILM LOOK / IMAGE / COMPOSE) are just more nodes. Menu text
that isn't in the firmware's string table is written into a pool of scratch text slots, refreshed
for whatever is currently on screen.

Menu rows are defined in [`mod/xt5-setup-category/items.c`](../mod/xt5-setup-category/items.c) — a
plain table of labels and choices. Adding a row is editing that table.

### Photo effects (still-save hook)

When you take a photo, the firmware develops the raw sensor data into a full-resolution image buffer
and then JPEG-encodes it. We hook the moment **between** those two steps, so we can paint directly
into the final image. That's how Light Leaks, Halation, Film Borders and the Date Stamp get baked
into the JPEG.

The one hard limit on this body: the image buffer is **uncached and 40 megapixels**, so touching
every pixel is too slow — the save stalls. Effects that worked all read/modify the pixels sparsely
or only in a small region (a border band, a highlight bloom computed on a coarse grid). "Touch the
whole frame per pixel" is the thing to avoid.

### Live-view overlays (OSD hook)

The overlay layer (grids, icons, focus aids) is a separate set of planes composited every frame. We
hook the compositor and draw our own lines and fills into those planes. Because we draw *after* the
stock overlay is built, there are no ghost artifacts — every frame starts clean. The Framing
Guideline mod is built entirely on this.

## 4. Settings that persist

Mod settings (which effect, what strength) are stored in `FUJIMOD/XT5MOD.BIN` on the card. They load
once when the menu first opens and save whenever you change a value, so your choices survive a power
cycle. The file is versioned; a format change just resets everyone to defaults once.

## 5. Safety model

- **Reversible:** nothing touches internal flash. No card = stock camera.
- **Fail-safe:** if the loader can't read or verify the mods, it leaves the firmware alone and the
  camera runs stock until the next reboot.
- **Observable:** a `FUJIMOD/DIAG.TXT` log is written each time the menu opens, so a camera that
  misbehaves can still tell us what happened.
- **Recovery:** battery out, card out, power on.

## Why RAM patching instead of editing the firmware?

Because only the main application loads from the card — the rest comes from flash, which we don't
touch. So anything outside that one image has to be changed live, in RAM, after boot. That's also
what keeps the mod reversible: the patches exist only while our code is running.
