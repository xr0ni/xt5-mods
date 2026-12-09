# The movie pipeline: how a mode, a format and a codec are picked

Traced from `xt5-431.elf` (X-T5 4.31) against `xh2s-730.elf` (X-H2S 7.30). Every claim below is either
**decompiled** (function named with its address) or **measured** on the camera (labelled). Nothing here is
inferred from a table alone.

This exists because six open-gate patches changed nothing. The trace explains why, and it is not the reason
anyone assumed.

---

## 1. The chain, end to end

```
stock menu (XPP)
   │  properties: 1558 movie resolution, 1564 companion, 1570 frame rate, + compress
   ▼
config block 0x23C2378  ──sub_14DEE00──▶  movie state struct   ([ctx+0x350])
   │                                       +0x674 path      +0x684 variant
   │                                       +0x11C aspect family
   │                                       +0x114 size class
   │                                       +0x650/+0x654/+0x688 keys
   ▼
sub_2D04A18  reads those 7 fields, calls the selector
   ▼
sub_14E6CB4 (0xdc)  walks the MASTER table 0x1AC4D38 (358 x 60 B)
   │  returns index 0..357, or 358 = "not found"
   ▼
sub_2D04A18  CMP W0,#0x166 ; CSEL -> a miss becomes 0
   │  then indexes TWO parallel dword arrays at [X19+0x358]+0xE4C and +0x13E4
   │  (358 entries each, 0x13E4-0xE4C = 358*4), sums them, stores the result, returns 4
   ▼
sub_2D9E68C (0x7d0)  the commit: sets +14784 (state id), +14816, +14824 (scale selector)
   ▼
sub_2D129BC (0x454)  derives every surface size from the cached geometry block
   ▼
recording: geometry handed out by sub_2D0E1D0(ctx, which), sizes by sub_2D21860
```

Two things in that chain are worth stopping on.

**`sub_14E6CB4` is a table walk, not a decision.** It compares and returns an index. It has no branch that
could produce a different geometry — which is why patching around it never moved a pixel.

**`sub_2D04A18` treats 358 as a miss and silently uses index 0.** A mode whose row does not exist does not
error; it gets row 0. That is the fail-open that made the first table patch look plausible.

---

## 2. The master record (60 bytes, 358 rows)

Two match paths, both from `sub_14E6CB4`:

| | `a1 == 2` (the 6.2K / 8K family) | `a1 != 2` |
|---|---|---|
| variant | `rec[2] == a2` | — |
| aspect family | `rec[4] == a3` **or `rec[4] == 8`** | — |
| size class | `rec[6] == a4` (with `a4==9 → 7`) | `rec[6] == a4` |
| key | `rec[8] == 255 or a5` | `rec[8] == 255 or a5` |
| key | `rec[10] == 255 or a6` | `rec[10] == 255 or a6` |
| other | — | `rec[12] == a7` |

`rec[4] == 8` is a wildcard family. `rec[8]`/`rec[10] == 255` are wildcards. The record is 15 dwords:
`[0..1]`, variant `[2]`, `[3]`, aspect family `[4]`, descriptor aspect code `[5]`, size class `[6]`,
group `[7]`, key `[8]`, fps `[9]`, key `[10]`, `[11]`, other-path key `[12]`, `[13..14]`.

---

## 3. The descriptor record (64 bytes) — this is the UI, not the geometry

`sub_14F40C4` walks `0x1AD1D48` (220 rows) matching `(group, fps, variant, aspect)` and returns
`sub_14951B0(i[9] or i[10])` — a **string id**. So:

- `+0x10` width, `+0x14` height, `+0x20` bit depth are real and are used by the menu;
- `+0x24` / `+0x28` are the two **codec-name string ids** for that (mode, fps) row, not codec codes. They
  increment by 2 per fps step (36445 @ 29.97p, 36447 @ 25p, 36449 @ 24p) and `+0x28 = +0x24 + 8`. A codec
  code would not move with frame rate.

**Consequence:** rewriting the descriptor rows to the X-H2S's open-gate values is correct for making the
*container* 6240x4160 — and that was measured working — but it cannot move the readout, because the
descriptor is not what the readout is built from.

---

## 4. Format: the scale selector at `+14824`

`sub_2D9E68C` sets `+14824`, and `sub_2D129BC` uses it to derive the secondary surfaces from the active
size:

| `+14824` | height = | ratio |
|---|---|---|
| 0 | `4 * v11 / 3` | 4:3 |
| 1 | `2 * v5 / 3` | **3:2** |
| 2 | `9 * v5 / 16` | **16:9** |
| 3 | `v11` | identity |
| 5 | `5 * v11 / 4` | 5:4 |

**But this only applies when `v2 != 30`.** `sub_2D129BC` begins:

```c
v2 = 30;
if (predicates all 0) { v2 = (sub_2D124C0(a1) != 0) ? 30 : 2; }
```

and the height derivation is inside `if (v2 != 30)`. For 6.2K (`v2 == 30`) the height is taken **straight
from the geometry block**. So setting the aspect family to 3:2 cannot fix 6.2K — that is a dead end, and it
is now explained rather than guessed.

---

## 5. Geometry: four builders, one aggregator, and a one-shot cache

`sub_2D0E094` (0x13c) assembles a 240-byte block by calling four builders and copying their output:

| builder | size | writes |
|---|---|---|
| `sub_2C384D0` | 0x624 | 160 B: crop offsets, active at `+16/+20`, totals at `+40`, `+64`, `+88`, `+136` |
| `sub_2C38D20` | 0x1ec | 6 dwords at `+72`: margins + total |
| `sub_2C38AF4` | 0x22c | 12 dwords at `+168`, `+192` |
| `sub_2C38F0C` | 0x44c | 12 dwords at `+144` and `+216`: margins, active, total |

For 6.2K (key 2 of `sub_2C3802C`, i.e. mode 30) the block reads:

| offset | value | meaning |
|---|---|---|
| `+16 / +20` | 6240 / **3510** | **ACTIVE** — what `sub_2D129BC` reads as `v5`/`v6` |
| `+40 / +44` | 6240 / 3512 | active + 2 |
| `+64 / +68` | 6264 / 3548 | active + 38 |
| `+88 / +92` | 6264 / 3548 | active + 38 |
| `+96 / +100` | 6264 / 3548 | active + 38 |
| `+136 / +140` | 6308 / 3614 | active + 104 |
| `+160 / +164` | 6336 / 3629 | active + 119 |
| `+232 / +236` | 6240 / 3510 | ACTIVE again |

### The one-shot cache — the reason six patches did nothing

`sub_2D129BC`:

```c
if ( *(_QWORD *)(a1 + 13832) == 0 ) {          // only when nothing has been built yet
    sub_2D0E094(&mode, a1 + 13840);            // block 1: ctx mode, variant 0
    sub_2D0E094(&v2,   a1 + 14080);            // block 2: fallback mode
    sub_2D0E094(&mode, a1 + 14320);            // block 3: ctx mode, variant 1
    *(_QWORD *)(a1 + 13832) = a1 + 13840;      // and never again
}
v5 = *(_DWORD *)(a1 + 13856);   // block1 + 16  -> active width
v6 = *(_DWORD *)(a1 + 13860);   // block1 + 20  -> active height
```

The blocks are assembled **once**, at mode establishment, before the mod is installed. Every later commit
re-derives the scaled surfaces from the cached numbers and does **not** rebuild the block. Hooking the
builders therefore cannot work — measured as `GA0 GB0` through a full 6.2K recording *and* through a mode
change, with `WA1 WB1` proving the hooks were still installed.

**The earlier patch bug.** The first `og_cache.c` rewrote `+236/+164/+92` and left `+20` alone. Even had it
found the block, `v6` would still have read 3510 and nothing would have moved. `+20` is the field that
matters; the rest are consistency. Fixed in the current version, which rewrites all eight heights keeping
each total's stock margin.

---

## 6. Codec

**Both bodies ship an identical codec enum**, 11 entries, in the same order:

```
H264_ALLI_MOV  H264_LONGGOP_MOV  H264_LONGGOP_MP4
H265_420_ALLI  H265_420_LONGGOP  H265_422_ALLI  H265_422_LONGGOP
PRORES_HQ  PRORES  PRORES_LT  NONREF
```

The list is a string registry in both images and the ordering matches exactly, so **the codec capability is
not where the two bodies differ.** Nothing needs porting there.

The choice itself is the property `UI_SETP_MOVIE_RECORED_COMPRESS`. `sub_2D9E68C` consumes it and writes:

- `+24068` — a code in the set `{10, 11, 12, 25}`, following the branch taken on the incoming value;
- `+24024/+24026/+24028` — three 16-bit values copied from per-mode tables at `+17792/+17798/+17804/+17816`.

`sub_2D9E68C` also switches on `a2[104]` to set `+14876/+16880/+24072/+16184` to `1..4`, and on `a2[56]`
for values `8/9/11/12` — those four cases are what select the per-mode triple. **The exact mapping from the
11-entry codec enum to `+24068` is not yet pinned down**; the code values seen are 10, 11, 12 and 25, which
does not line up 1:1 with 11 enum entries, so there is a second table in between that this pass did not
locate. Marked open rather than guessed.

---

## 7. Recording and saving

What consumes the geometry, traced:

| consumer | what it does |
|---|---|
| `sub_2D0E1D0(ctx, which)` | hands out a sub-rect of a geometry block; `which 0/1/2/3/5/6/7/8/11 → +0/24/48/72/120/144/168/192/216` |
| `sub_2D21860` | computes a buffer size from block differences (`a1[3472]-a1[3460]`, `a1[3464]-a1[3524]`, …), scaled by a factor at `a2+32` |
| `sub_2D17D24` | writes a metadata header into a buffer at `[a1+24008]+30758820`, including `*(a2+13840)` (the block's active width) as a 16-bit field |
| `sub_2D129BC` | `+14584/+14588` (active w/h) then `+14616..+14708` — the 2/3, 9/16, 3/4, 5/4, 4/3 family of scaled surfaces |

So the geometry block feeds three separate things: a size calculation, a metadata header field, and the
scaled-surface table. That is why the content band is a real 3629 rows rather than a padded guess — the
readout total is copied into the file's own metadata.

**Not traced:** the exact call that starts a recording and the point where the ISP/sensor mode is programmed.
The sensor-side readout geometry was not found in the movie module at all, which is consistent with the
measured behaviour: changing these numbers changes what the encoder is told, and the recorded content band
follows the *total* at `+164`, not the active size.

---

## 8. X-T5 vs X-H2S — where they actually differ

| | X-T5 4.31 | X-H2S 7.30 |
|---|---|---|
| codec enum | 11 entries | 11 entries, **identical** |
| master table | `0x1AC4D38`, 358 x 60 B | `0x1DF75F0` |
| descriptor table | `0x1AD1D48`, 220 x 64 B | `0x1E03388`, 84 x 64 B |
| geometry builders | **four**: `0x624 + 0x1ec + 0x22c + 0x44c`, assembled by `0x13c` | **one** `sub_3010368` (0x400) plus an aggregator `sub_3010A10` (0x29c) that writes most fields inline |
| 6.2K 16:9 active | 6240 x **3510** | 6240 x **3512** |
| 6.2K 3:2 active | **absent** | 6240 x **4160** (default branch of `sub_3010368`) |
| mode-key mapper | `sub_2C3802C` | `sub_300FF94` |

The two geometry implementations are **not the same function**. The X-H2S collapses four builders into one
plus an aggregator, and its case ordering differs (its open gate is the default branch; the X-T5's default
is 7728 x 5152). Porting code between them is therefore not a copy — but it does not need to be, because
the number we want is 4160 and the X-T5 already has every mechanism that carries it.

**The real difference is one row that was never shipped:** the X-H2S has a 6.2K 3:2 mode entry and the X-T5
does not. Everything downstream of that entry — descriptor, master row, geometry block — is generic code
that would produce the right answer if the entry existed and the block were rebuilt.

---

## 9. What this changes about open gate

> **Superseded — see [`opengate-verdict.md`](opengate-verdict.md).** The conclusions below were written
> before the last two experiments. Point 4 is now known to be wrong: correcting the cached block does move
> the encoder canvas, but not the captured image, because the capture window is fixed at 16:9. The pipeline
> description above remains accurate and is why the verdict is what it is.

1. **Hooking the builders is dead.** The block is built once, before the mod loads. Measured, twice.
2. **The aspect-family word cannot fix 6.2K.** Height derivation is skipped for `v2 == 30`. Decompiled.
3. **The descriptor tables only fix the container.** Measured working, measured not sufficient.
4. ~~**The cached block is the only remaining lever**~~ — measured, and it moves the canvas only.

If the cache patch moves the content band, the readout follows this block and the work is done. If it does
not, then the readout is programmed outside the movie module entirely — and the `sub_2D21860` size
calculation and the `sub_2D17D24` metadata field are the two places to instrument next, because both are
downstream of the block and both were traceable.
