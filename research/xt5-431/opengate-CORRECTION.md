# CORRECTION: open gate IS achievable — the capture window is reachable

**This supersedes the verdict in `opengate-verdict.md`.** That document concluded open gate was not
achievable from the SD card because the capture window was fixed at 16:9 and unreachable. The first half is
right; the second half is **wrong**. The capture window is a well-defined set of RAM words, and a working
implementation exists.

Found 2026-12-09 in the x70view tree (justjake/x70view), not derived here:

- facts: `firmware/x-t5/4.31/open-gate-facts.json`, schema `xp5-open-gate-facts-v1`
- library: `decomp/mods/lib/open-gate/` (`FM_OpenGate_*`)
- runtime module: `decomp/mods/xt5-431-payload-runtime/modules/open_gate/`
- branches: `yannickpulver/xt5-431-open-gate`, `yannickpulver/xt5-431-open-gate-mod`,
  `yannickpulver/xt5-431-open-gate-module-on-2697`, `immanuel-lam/xt5-open-gate-og`

Their facts file pins `firmware_sha256 790d6dee...`, which is the same `FWUP0030.DAT` this repo uses.

## Verification done here

Every one of their **37 stock words matches our image exactly** (checked against `xt5-431.elf`):

```
stock words verified: 37   mismatched: 0   not in ELF: 0   (total 37)
```

So the facts file is accurate for X-T5 4.31, not a different build.

## What they actually patch

37 words across 11 groups, plus one `BL` hook for the live-view display rectangle.

| group | words | what |
|---|---|---|
| `readout_20_windows` | 5 | sensor readout window heights, `0x03381f70..0x03381f90`: 3512/3548/3612/3614 → +648 |
| `sensor_template_8` | 4 | sensor register script `0x037958f4..0x0379590c`: V start 1690→1042, V count 3560→4208 |
| `capture_window` | 1 | `0x03381ae8` full height 3614 → 4262 |
| `timing_tables` | 6 | `0x036da7a8`, `0x036db428`: V total 4048→4560, and two more timing fields |
| `readout_20_aspect` | 1 | `0x03381f94` aspect (16,9) → (3,2) |
| `aspect_resolver_bounds` | 2 | `0x02ec06e4`/`0x02ec06e8` bounds widened |
| `isp_mode_13_geometry` | 2 | `0x0378d90c`/`0x0378d910` half-res ISP geometry: (3120,1755) → (3120,2080) |
| `standby_4khq_readout_rows` | 4 | `0x03393958..` readout row indices 221/222 → 213/214 |
| `movie_output_width` | 1 | `0x01acef50` = tier 9 aspect 2 width: **3840 → 3264** |
| `ccdrw_height_immediates` | 10 | `0x02c38878..0x02c392f8` `movz` immediates in `sub_2C384D0` |
| `movdc_ldc_fallback` | 1 | `0x02e83388`: `bl 0x1483414` → `mov w0,#0` so non-16:9 passes |

Plus `display_rect_hook`: `BL` at `0x01534674` → `0x015778a0`, choosing rect column `1` (3:2) when the
movie profile is 4K HQ (`0x04ab70a0 == 0x0d`) and the live-view row index (`0x04ba0f78`) is ≤ 282.

**36 of the 37 words are in section 5** (`0x028eb000..0x037a6000`), which the firmware reloads 21.5–25 s
after power-on — so this is a runtime patch with per-second re-check and re-apply, not a build-time edit.
That is consistent with everything measured in `movie-pipeline-trace.md`.

## Why their approach clears the buffer wall that stopped us

**Readout and output are decoupled, and only the readout grows.**

| | readout | encoder output | buffer at 1.399 B/px |
|---|---|---|---|
| stock 4K HQ | 6240 x 3510 | 3840 x 2160 | ~11.6 MiB |
| theirs | **6240 x 4160** | **3264 x 2160** | ~9.9 MiB — *smaller* |

The 6K open-gate attempt here failed because it asked for a 6240x4160 **output** (34.6 MiB) in a 29.2 MiB
channel. They enlarge the capture and then *shrink* the encode canvas to a 2160-tall 3:2 (3264x2160,
1.51:1 after 16-alignment). The extra 648 rows are captured, downscaled, and the result fills the frame —
no letterbox, and the encoder buffer never has to grow.

## The mistake worth remembering

`sub_2C384D0` is the function this repo hooked as `og_geom.c` and measured **`GA0`** — never called during
recording. Their `ccdrw_height_immediates` group patches the *`movz` immediates inside that same function*
(`0x02c38878: movz w1,#3510 → #4158`, and nine more).

Both observations are true and they are consistent: the function runs at **mode establishment, before the
mod is installed**, so a hook is useless — but patching its immediates works, because the patched values are
what it writes whenever it does run.

**General rule: for code that runs before your hook can install, patch its immediates, do not hook it.**
That single lesson would have saved most of the boots spent on this.

## What is verified, per their own limits

Verified on a physical X-T5 4.31, 4K HQ 24p: clean 3264x2160 3:2 HEVC recording, zero-bar 3:2 LCD/EVF
standby **and** recording live view, no freeze across MOVIE/STILL/MOVIE, clean runtime revert to 16:9.

Not verified: 25p/29.97p standby rows (pairs 233/234), 23.98p end-to-end, HDMI output under 3:2, in-camera
playback.

## Why this is not being ported into Xcape

Xcape has no runtime word-patching provider comparable to FujiMod's payload runtime: it hooks functions at
fixed sites through `X70_HOOK_*` and writes single words, but it has nothing that synchronises a 37-word
fail-closed table with per-second section-5 re-checking. Building that is a project in its own right, and
the implementation already exists and is camera-verified in x70view.

**Open gate on this body is a FujiMod/x70view feature, not an Xcape one.** Anyone wanting it should use
that tree. What this repo keeps is the analysis that explains why the naive approaches fail.

---

## 6K open gate: the cell I patched was the right cell

`open_gate_6k` (2026-12-09) adds exactly **one record** on top of the 28 recording words:

```
height cell [10][2]  0x1ACF2D0   3510 -> 4160
```

`0x1ACF2D0` is `qword_1ACF188 + 10*32 + 2*4` — **precisely the cell this repo patched**. So the table edit
here was aimed at the right address. What it lacked was the other half.

Their note states the mechanism exactly:

> 6.2K's drive rows 207-210 use readout 20, so MOVIE 6.2K already reads the taller window, but its size
> cell stays 6240x3510

So the size cell is the **container**; the 28 recording words make the **capture** taller. Patching the cell
alone produces a 4160-row container holding 3510 rows of content — which is the measurement recorded in
`opengate-verdict.md`, twice, from two directions. The container followed, the content did not, and that was
correct behaviour for a cell-only edit.

## Their open question about 6K is answerable from the numbers in this repo

Their 8K/6K note leaves this unresolved:

> sized for 6240x3510 they would be **18.5 % short** for 6240x4160; sized from the cell or for 8K (the X-T5
> keeps the 8K class and encoder rows) they fit. Not known; only a camera clip tells.

The 18.5 % matches the measurement here exactly:

```
pool 9 (mode 10 = 6.2K) ch22 block : 30,642,176 B = 29.22 MiB
6240 x 4160 at 1.39871 B/px         : 36,316,653 B = 34.63 MiB
short                               : 5.67 MB      = 18.5 % of 34.63
```

So on the *stock* 6K ring a full 6240x4160 output does not fit — the block is sized for 3510 rows with zero
slack (30,642,176 / (6240 x 3510) = 1.39871 exactly). Whether 6K is routed to a differently sized pool when
the cell changes is the part that needs the camera.

## A gap worth flagging to them

`0x2C391C0` is `movz w0, #3510` (verified in the image) and their 28 words leave it alone. It sits in
`sub_2C38F0C`, the same function whose other immediates they *do* patch (`0x2C39010` 3510->4158,
`0x2C39040` 3629->4277, `0x2C392F8` 3510->4158). If any 6K path reaches that case, it will still report
3510.

## 6K status, per their own document

Emulator: `open_gate` INSTALLED, state 29, 43/43 words including the cell (read back 4160), 6.2K picked,
size code 0xF, REC starts on drive row 207 — then the emulator exits `unsupported RIFP RAW movie mode`.
Stock 6.2K exits identically, so the emulator proves the words install and REC starts as stock does, and
**nothing about the recorded clip**. The camera card `K2-6k-og` is staged but not reported as run.

**So 6K is not yet camera-verified** — 4K HQ is. Live view also stays 16:9 in 6K, because the display-rect
hook only acts on 4K HQ.
