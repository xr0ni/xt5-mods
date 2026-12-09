# Open gate on the X-T5 4.31 — everything tested, and the verdict

> **CORRECTION (2026-12-09): the verdict below is wrong in scope.** Open gate IS achievable, by patching
> the **capture window** — 37 RAM words (sensor readout windows, sensor template registers, frame timing,
> ISP geometry) plus a live-view display-rect hook. A camera-verified implementation exists in x70view
> (FujiMod). This document's analysis of the *encoder canvas* and the *buffer* is still correct and still
> explains why every canvas-only patch fails; what it got wrong was concluding the capture window was
> unreachable. See [`opengate-CORRECTION.md`](opengate-CORRECTION.md) for the addresses, the arithmetic, and
> the one technique that was missed: patch `sub_2C384D0`'s `movz` immediates instead of hooking it.

**Verdict (as originally written): not achievable from the SD card.** The encoder *canvas* can be made 3:2 and the container comes out
3:2, but the image content stays 16:9 because the **capture window is fixed at 16:9** and is not reachable
from anything a card can change. This was proven twice, by two independent mechanisms, on the camera.

Parked 2026-12-08. This document supersedes `opengate.md`, `opengate-buffer-wall.md` and
`opengate-test-plan.md`, all of which are deleted.

---

## 1. The one-paragraph summary

The X-T5's movie pipeline has two independent geometry decisions. The **encoder canvas** comes from a table
in APP_A that a card patch can edit — and editing it works perfectly, the recorded file really is 6240x4160 or
3840x2560. The **capture window** comes from the ISP/sensor configuration, is 16:9 for every video mode on
this body, and is bound when the encoder-input channel is reserved. 3:2 needs 18% more rows than 16:9 at the
same width (`4160/3510 = 2560/2160 = 1.185`), so those rows are never captured and the encoder pads them. Every
card-reachable lever moves the canvas; nothing moves the capture.

---

## 2. Every attempt, and what the camera did

Ordered as they were tried. "measured" means a real clip was recorded and inspected.

| # | Attempt | Result |
|---|---|---|
| 1 | Descriptor table rows 84–95 → 6.2K 3:2 family | container 6240x4160, **content unchanged** |
| 2 | Master table rows 238–249 → size class 10, family 1 | same |
| 3 | Runtime aspect-family word `0x23C23B0` = 1 | selects the 3:2 descriptor — container only |
| 4 | Stills size table `0x18BA7C8` record 7 height | no effect |
| 5 | Movie geometry struct `0x205F578` | no effect |
| 6 | Size-class immediate `0x1482E30` | no effect |
| 7 | Replace `sub_1482DE8` (size class) | **`C0`** — never called |
| 8 | Replace `sub_2C38F0C` / `sub_2C38D20` (builders) | **`GA0 GB0`** — never called during recording |
| 9 | Replace `sub_2D0E1D0` (geometry accessor) | **`R calls 0`** — never called during recording |
| 10 | Patch the cached geometry block in the movie context | scan reported `S 0` (probe defects, twice) |
| 11 | Hook the derivation read at `0x2d12a6c` | built, not run — superseded by 12/13 |
| 12 | 6.2K table edit: tier 10 aspect 2 → 5232x3488 | **FROZE the camera** 1 s into recording |
| 13 | 4K table edit: tiers 7/8/9 aspect 2 → 3840x2560 | container 3:2, **content 2160 rows (16:9)** |

Attempts 7–9 are the important ones. Three separate hooks, each verified installed (`WA1`/`WB1` style word
checks), each reported **zero calls**. That is the measurement that says: this geometry is computed at mode
establishment, before the mod loads, and nothing on the recording path recomputes it.

---

## 3. The proof, in pixels

Two clips, two different mechanisms, identical failure shape.

**6K, tier 10 aspect 1 selected (6240x4160)** — DSCF1095/1096:

```
container 6240 x 4160   ratio 1.5000
y =    0 ..  262   263 rows   flat
y =  263 .. 3900  ~3629 rows  content
y = 3901 .. 4159   259 rows   smear
```

**4K, tiers 7/8/9 height raised to 2560 (3840x2560)** — DSCF1126:

```
container 3840 x 2560   ratio 1.5000
y =    0 ..  160   161 rows   flat
y =  163 .. 2370  ~2208 rows  content
y = 2398 .. 2559   162 rows   smear
```

Both containers are exactly 3:2. Both content bands are 16:9 (`6240x9/16 = 3510`, `3840x9/16 = 2160`).
The bottom band is a vertical edge-stretch of the last captured row, which is what an encoder does when told to
fill a canvas taller than its source.

**The 4K test mattered** because its arithmetic is completely different from 6K and it still failed:

- `3840 / 1.5 = 2560` exactly, so the **width never had to change** — the one property the 6K attempt broke.
- `3840 x 2560 x 1.39871 = 13.11 MiB` in the 4K encoder channel's `29.22 MiB` — **16 MiB spare**.

So the buffer was never the 4K blocker, the width invariant was never violated, and it *still* letterboxed.
That rules out both of the previous explanations and leaves only the capture window.

---

## 4. Why the 6K attempt froze the camera

The geometry tables are read by **40 call sites each** (`sub_14E8A60` for width, `sub_14E8B08` for height):
readout, scaler, YC extent, res type, buffer sizing, encoder, and more. Width is an invariant because the
capture, the row stride and the YC extent are all 6240 wide.

Changing tier 10 aspect 2 to 5232 wide made those consumers disagree with each other. Recording started, then
stopped, REC kept beeping, no file was written. Reverted; the camera was fine.

**Rule for anyone picking this up: never change the width.** 3:2 at a given width always means `width * 2/3`
height, and that is the only dimension worth touching.

---

## 5. The buffer wall (6K only — 4K does not have this problem)

Channel names come from `off_3322348`: **ch7 = `a265Ref`** (H.265 reference frames), **ch22 = `aEncYC`**
(encoder YC input). Mode→pool from `qword_333AAC0` (`{mode, pool}` pairs): **mode 10 (6.2K) → pool 9**,
confirmed by `sub_2D0CE10`'s own debug strings (`9 → "6k_0"`).

Pool 9, ch22, descriptor array at `0x3319B28`:

```
8 slots x 30,642,176 B, PACKED wall-to-wall, hardcoded physical bases
0x18E02000, 0x1AB3B000, ... 0x25A91000

30,642,176 / (6240 x 3510) = 1.39871 B/px
6240 x 3510 x 1.39871      = 30,642,176 exactly   <- sized for 16:9, zero slack

6240 x 4160 x 1.39871      = 36,316,653 per slot
8 slots                    = 277.1 MiB  vs  233.8 MiB available  ->  43.3 MiB short
```

No other pool can be borrowed. Only two pools carry these channels at all:

| pool | `a265Ref` | `aEncYC` | |
|---|---|---|---|
| 9 (6K's) | 53.2 MB | 29.2 MB | encoder buffer too small |
| 18 | **absent** | 57.0 MB | no H.265 reference buffer |

Six slots of 36.3 MB would fit (`207.8 < 233.8`) but needs the ring count (runtime only), six size fields in
section 5 (reloaded 21.5–25 s after power-on), six re-spaced physical base addresses, **and** the pool
allocator's bookkeeping to agree. Disagreement means buffers overlap other channels — arbitrary corruption,
not a clean stop. That is why this route was ruled out.

**This wall is 6K-only.** 4K's encoder buffer has 16 MiB spare, which is why the 4K test was worth running.

---

## 6. Address reference (all verified against `xt5-431.elf`)

### Geometry

| | address | notes |
|---|---|---|
| Width table | `0x1ACEE28` | `qword_1ACEE28`, stride 32 B, 8 aspects/tier |
| Height table | `0x1ACF188` | `qword_1ACF188`, same layout |
| Lookup | `sub_14E8A60` / `sub_14E8B08` | 40 call sites each — **width is invariant** |
| Master size set | `sub_2DABA34` | copies tier `rec+14820`, aspect `rec+14824`, then sets `rec+33696`/`33698` |
| Pitch | `rec+33708` | set by `sub_2DBD334` from mode fields `14856`/`14860`, **not** from master width |

Aspect 1 is the 3:2 column and is `1.500` on **every tier that has it**:

```
tier 0 (L)     7728 x 5152     tier 3 (6MP)  6000 x 4000     tier 7 (4K)      0 x 0
tier 1 (M)     5472 x 3648     tier 6 (FHD)  1620 x 1080     tier 8 (4K)      0 x 0
tier 2 (S)     3888 x 2592                                   tier 9 (4K HQ)   0 x 0
```

Tiers 7/8/9 are the only ones whose 3:2 entry was never filled in — and filling them still did not help,
because the capture is the limit, not the table.

### Buffers

| | address | notes |
|---|---|---|
| Mode→pool | `qword_333AAC0` | `{mode, pool}`; mode 10 → pool 9 |
| Pool index writer | `sub_2D0CE10` | writes `MEMORY[0x3C77E40]`; debug strings map 9→"6k_0", 16→"6k" |
| Pool table | `qword_331E5E8` | `[56*pool + 1 + 2*ch]` → per-slot descriptor array |
| Block size | descriptor `+48*slot+24` | low 32 bits |
| Channel names | `off_3322348` | ch7 `a265Ref`, ch20 `aRAW`, ch21 `aWorkYC`, ch22 `aEncYC`, ch23 `aMVREC` |

### Pipeline

| | address | notes |
|---|---|---|
| Mode → size class | `sub_2C3802C` | mode 30 (6.2K) → key 2 |
| Descriptor builders | `sub_2C384D0`, `sub_2C38D20`, `sub_2C38AF4`, `sub_2C38F0C` | assembled by `sub_2D0E094` |
| One-shot cache guard | `ctx+13832` | blocks built once, at mode establishment |
| Derivation | `sub_2D129BC` | reads `ctx+13856`/`+13860` as active W/H |
| Geometry accessor | `sub_2D0E1D0(ctx, which)` | sub-rects at `+0/24/48/72/96/120/144/168/192/216` |
| Commit | `sub_2D9E68C` | sets `+14784`, `+14816`, `+14824` |
| Codec select | `a2+56` → `+24068` | `5→7, 6→8, 7→9, 8→10, 9→25, 10→11, 11→12, 12→13, 13→34` |

### Facts worth keeping

- **Both bodies ship an identical 11-entry codec enum** (`H264_ALLI/LONGGOP_MOV/LONGGOP_MP4`,
  `H265_420_ALLI/LONGGOP`, `H265_422_ALLI/LONGGOP`, `PRORES_HQ/PRORES/LT`, `NONREF`). Nothing to port there.
- The descriptor record's `+0x24`/`+0x28` are **codec-name string ids**, not codec codes — they move with
  frame rate (`36445 @ 29.97p`, `36447 @ 25p`, `36449 @ 24p`) and `+0x28 = +0x24 + 8`.
- `sub_2D04A18` treats selector result 358 as a miss and silently uses index 0 — a fail-open, which is why the
  first table patch looked plausible.
- The X-H2S `sub_17A7B20` is the same 0xa4-byte function as the X-T5's `sub_1482DE8`, and its **default
  branch** is `6240 x 4160`. The X-T5's default is `7728 x 5152`. Different bodies, different defaults — but
  `sub_1482DE8` is dead on the X-T5 anyway (`C0`), so this was never the lever.
- Section 5 (`0x28EB000..0x37A6000`) is reloaded from internal flash **21.5–25 s after power-on**. Any hook
  there must be re-applied by a later menu lookup.
- The geometry block is built **once** (`if (*(ctx+13832) == 0)` in `sub_2D129BC`), at mode establishment,
  before the mod loads. That single guard explains all three zero-call measurements.

---

## 7. What would actually work

Not reachable from a card:

1. **Change the ISP capture window to 3:2.** The real fix. It is the sensor readout configuration, not a
   table the card carries, and the earlier session established that the codec data table which would hold it is
   write-protected RAM that hangs the camera on a CPU store.
2. **A body built with a 3:2 capture mode.** The X-H2S is one; its 6K 3:2 works because its firmware was built
   for it, not because of a flag.

If the goal is only the *look*, the Xcape framing features already provide it: record 6.2K 16:9 and use the
CROP / ASPECT RATIO overlay (2.39:1, 1.85:1, 7:6, 65:24, CUSTOM) — which is the shipped, supported path.

---

## 8. Things that are now known-dead — do not retry

- Patching descriptor rows, master rows, the stills size table, the geometry struct, or the size-class
  immediate. All measured, all inert.
- Hooking `sub_1482DE8`, `sub_2C384D0`, `sub_2C38D20`, `sub_2C38F0C`, `sub_2D0E1D0`, or `sub_2D0E094`.
  Measured zero calls.
- Scanning memory for the geometry block by signature. The base is `MEMORY[0x40F27A0]` and the live index is
  threaded from the movie task; every scan attempt reported `S 0`.
- Changing the geometry table's **width**. Froze the camera.
- Borrowing pool 18 for 6K. It has no `a265Ref`.

---

## 9. Repo state

The open-gate work is parked: no open-gate source is compiled into the mod, and no build step applies an
open-gate patch. `main` is the upstream release and builds clean. The only surviving artefact is
`tools/opengate_tables.py`, a read-only inspector for the tables above, so the numbers in this document can be
re-derived rather than trusted.
