# X-T5 4.31: HIGH ISO NR and JPEG quality (static)

Static analysis only (2026-11-28). Inputs: `xt5-sd-mod-pipeline/ffboot.bin` (file offset == RAM),
lazy stream `notes/xt5_stream_00f20274.bin` (base `0x4e70000`), `notes/xt5_menu_tree.json`,
English bank `notes/xt5_text_bank0.bin`, IDA session on `xt5-431.elf`, and the factory cfgdata
block from `firmware/x-t5/4.31/original/FWUP0030.DAT`. No camera, SD card or repo was touched.

Tags: **V** = verified from bytes/disassembly here. **I** = inferred (structural match to X100VI
1.31 research or X70 jpeg-max notes, not traced end to end on X-T5).

## 0. Shared facts

- **Factory cfgdata (V)**: DAT `0xC0274`, XOR `0xff`, `0xC6C00` bytes; key `0x202` = `55 aa`.
  Derivation: `cfg_initialize` `0x1495594` (active base `[0x2066d90] = 0x7008000`, copies
  814080 = `0xC6C00` bytes) -> flash reader `0x1496468` (flash page base `0xC0000`) + the X-T5
  DAT/flash delta `0x274` (same as the text bank at DAT `0x2a60274`). Reader: `cfg_byte_read`
  `0x1494efc` (`0x149519c` is a tail wrapper). These are factory defaults; the live RAM copy at
  `0x7008000` can come from saved flash (`0x7500000` path) and is not measured.
- Do not patch the RAM cfgdata to change behavior: it is the persisted settings store.

## 1. HIGH ISO NR

### Menu (V)

Text ids: `0xce9` "HIGH ISO NR" (row title), `0xcd9`/`0xcda` (Q/Fn tile), `0xcea` movie
variant. Value labels `+4..-4`: compact `0x3b1..0x3b9`, full `0x3a8..0x3b0`.

| Node | Kind | Setting | Parent (row key) | Use |
|---|---|---|---|---|
| `0x1861778` | 0 | `0x5dd` (1501) | IMAGE QUALITY SETTING page `0x1835bb0` (key 57) | SHOOTING MENU |
| `0x18617b0` | 0 | `0x5dd` | `0x17f30a0` (key 57) | second copy (custom-setting edit, I) |
| `0x1811758` | 2 | `0x5dd` | `0x1804638` (key 57) | Q menu, rpp 5 |
| `0x1861708`/`0x1861740`/`0x1811720` | | `0x5de` | key 58 | the movie/other NR twin (not analyzed) |

Shooting node `0x1861778`: index 123, rpp 8, 9 rows, children `0x1860e48`, records `0x1860ee8`,
ordinal 461. Row keys top-down `8,7,6,5,4,3,2,1,0`; key 0 = `-4`, key 4 = `0`, key 8 = `+4`.
Records: word0 0, word1 compact label, word2 full label. The stored value is the key (0..8).

### Value encoding through the pipeline

- Recording context **`+0x3a20`** (14880) = NR index 0..8, written by `develop_inputs_apply`
  `0x2d9e68c` at `0x2d9e780` from development input word `0x16` (`[a2+0x58]`). This routine is
  a line-for-line match of X100VI `0x306ecbc` (`+0x4008 = param_2[0x16]`) (V for the store, I for
  the name). Other stores to `+0x3a20`: `0x304d964`, `0x304d9b0`, `0x304e2b4` (image), stream
  `0x59e0d24` (not analyzed).
- EXIF `0x100e` map `0x2d8f5d8` (V): idx 0..8 -> `2e0 2c0 200 280 0 180 100 1c0 1e0`; any other
  index -> 0.
- RAW development word `0x2da14e0..0x2da176c` (V): 0..8 -> `8000 7000 4000 3000 2000 1000 0
  6000 5000` (stored at `x19+0x24d`); any other index logs an error (`0x2d9403c`, table
  `0x3339958`) and stores `0x2000` (level 0). As on X100VI, −4/−3/+3/+4 are appended codes on an
  older five-level scale.
- Processing request builder: `0x2d2edf4` copies `+0x3a20` to request word 10 (`+0x28`) (V).
- Processing context **`+0x1a0`** holds the index for every NR reader below (V: the readers).
  Default init at `0x2e73c50` stores 4. **The X100VI-style 0..8 clamp writer was not located on
  X-T5** (open; scans for `ldr [#0x28]`/`cmp #8`/`str [#0x1a0]` found nothing).

### Engine readers (V: addresses, key tables, factory values; I: what each stage does)

Every reader indexes a cfgdata key table `keys[row*9 + nr]` and reads one byte through
`0x149519c`. There is no bounds check at the readers.

| Reader | Key table | Row | Factory gain −4..+4 |
|---|---|---|---|
| Group 1 `sub_2E689F0` @`0x2e690e8` (row = ctx `+0x134`, ACROS) | `0x3370690` | 0 keys `0x9621..0x9629` | 16 28 40 52 64 72 80 88 96 |
| | | 1 keys `0x962a..0x9632` (ACROS) | 0 0 0 0 0 0 22 44 64 |
| Group 1, mode path @`0x2e698e0` (when `0x1529698(ctx+0xf4)==1`) | `0x33706d8` | keys `0x9647..0x964f` | 0 16 32 48 64 72 80 88 96 |
| Group 1 fixed: ctx `+0x2b4 == 7` -> key `0x9634` | | | NR ignored |
| Group 2 gain `sub_2E6AC68` (row from `0x2e6a8f0`; 64 when `ctx[0x198]==2 && ctx[0x2ac]`) | `0x3375828` | 0 keys `0xc4b8..0xc4c0` | 128 112 96 80 64 48 32 16 8 |
| | | 1 `0xc4c1..` | 64 64 64 64 64 56 48 40 32 |
| | | 2 `0xc4ca..` | 64 x9 |
| | | 3..7 | repeat row 0 (rows 8, 9 are not NR rows) |
| Live path `sub_2E60C54` @`0x2e61204` | `0x3367150` | keys `0xe498..0xe4a0` | 0 16 32 48 64 72 80 88 96 |
| `sub_2E66C88` @`0x2e66d08` | `0x336d618` | 4 rows, keys `0x1f0f3..` | 1 at every level (no effect) |
| Others reading `+0x1a0`: `0x2e5c320`, `0x2e69450`, `0x2e699ac`, `0x2e6cbc0`, `0x2e6cc58`, `0x2ea6ae4`/`0x2ea6c74` (`<<2`), `0x2e9196c`, `0x2eef650` | | | not decoded |

Group 1 arithmetic (V, `0x2e69168..0x2e691ac`): `seg = clamp((gain * m * 64 * slope) >> 18,
-512, 511)` with `m = 64` by default, i.e. `slope * gain / 64`. Gain 0 makes the stage flat.
The values and table shapes match X100VI 1.31 exactly (16..96 / 128..8 / ACROS rows), so the
X100VI interpretation applies (I): −4 still runs group 1 at 25 %; there is no NR-off switch; the
register units these feed are not identified on XP5.

### What a "below −4" mod would change

- Menu: add rows (e.g. keys 9..12, or names `nr_m5..nr_off`) to `0x1861778`, `0x18617b0` and Q
  `0x1811758` through the stock-choice framework, keeping stock `0x5dd` at key 0 (−4) underneath,
  as the X70 sibling keeps −2. **Never let an index > 8 reach `+0x3a20`/`+0x1a0`**: the readers
  would read the next row's keys (row 0 idx 9 = ACROS row key `0x962a`), EXIF writes 0 and the RAW
  word path logs an error.
- Engine: while a mod level is active and the index is 0, replace the gains the readers return:
  group 1 row 0 key `0x9621` (stock 16; extrapolating the −2..−4 step of 12 gives −5 = 4, −6 = 0),
  group 2 key `0xc4b8` (stock 128; extrapolated 144, 160, ... up to the u8 limit 255), mode path
  `0x9647` and live `0xe498` are already 0 at −4. Hook the reads in `sub_2E689F0` (group 1
  `bl` at `0x2e69104`), `sub_2E6AC68` (group 2) and `sub_2E60C54` (live) rather than the global
  `cfg_byte_read`; the exact group-2/live call-site words still need checking before patching.
- Representability: gains are u8 and 0 is a valid "stage flat" value, so −5/−6/"group 1 off"
  is representable in group 1; group 2 accepts values above 128. True "NR OFF" of all filters is
  not representable through this setting: other NR stages do not read it (I, from X100VI).

Confidence: menu, encodings, key tables, factory values, group-1 math V; stage meaning I.

## 2. JPEG quality

### Menu and enum (V)

IMAGE QUALITY setting **`0x685` (1669)**. Nodes: shooting `0x1868858` (parent `0x1835bb0` key
106; children `0x18685b8`, records `0x1868618`), copy `0x1868890`, Q `0x1812868`, Fn `0x17d5750`
(kind 3). Keys: 1 FINE (`0x3f9`), 2 NORMAL (`0x3fa`), 4 FINE+RAW, 5 NORMAL+RAW, 6 RAW.

Enum name tables (V): `UI_QUALITY_*` at `0x3167720`: SUPER_FINE 0, FINE 1, NORMAL 2,
SUPER_FINE_RAW 3, FINE_RAW 4, NORMAL_RAW 5, RAW 6. So keys 0 and 3 (**SUPER FINE**) exist in the
enum but have no menu row. `UI_JPEG_QUALITY_*` at `0x315ede0`: NORMAL 0, FINE 1, SUPER_FINE 2.

### Request and slot selection

`sub_2D14A38` (capture compression setup, V): `slot = (q == 1) ? 0 : (q == 2) ? 2 : 1` where
`q = ctx[0x3a04]` (or `ctx[0x3a10]` for request kinds 1..3), i.e. the UI_JPEG_QUALITY value (I).
Request kinds `*a2`: 0 primary, 1 thumbnail 160x120, 2 secondary. `ctx[0x3a04]` is written at
`0x2d9e7f0` from capture input word 0. It then calls the lazy-stream lookup
`0x569eb08(table_kind, w, h, format, slot, ...)` and the request init `0x569a308` (attempts 10).

**Stock trap (V)**: `0x569eb08` at `0x569eb50..0x569eb5c` does `ands w1,profile; ccmp slot,#1;
b.le ok; b .` — a slot > 1 (SUPER FINE) or an unknown size **hangs the task forever**. Slot 2
limits are also never initialized. Do not expose stock SUPER FINE.

### Limits / quality tables (V)

Built once by `0x569e4a0` (guard byte `0x4d9c7f1`), all lazy-stream code, RAM tables:

| Table | Address | Layout |
|---|---|---|
| limits, table kind 0 | `0x4d9d688` | 55 profiles x 3 slots x 20 B; `+0` u32 first-attempt quality, `+8` = 2560 (Q10 exponent), `+16` size limit (lazy) |
| limits, table kind 1 (`0x569eb08` arg0 2 or 3) | `0x4d9e8e8` | same |
| size factor | `0x4d9c878` | `[(profile*3+slot)*2] = {size byte, 10}` |
| geometry | `0x4d9ca30` | 55 x 3 x 12 B |
| profile list | stream `0x56a0668` | 55 x `{u16 w, u16 h, u32 format, u8 profile}` (lookup `0x569e418`; format 4 -> profile 54) |
| descriptor list | stream `0x56a0a00` | 172 x `{kind, slot, profile, cfgidx}` |

First-attempt quality = cfg u16 big-endian at keys `0x1269d+3i` (hi) / `0x1269e+3i` (lo); size
byte at `0x1269f+3i`; profile 1 (160x120 thumbnail) is fixed 64 / 40. Factory values: **FINE
(slot 0) = 31, size byte 48; NORMAL (slot 1) = 80, size byte 32** for every still profile
(L 7728x5152 = profile 5, M 5472x3648 = 6, S 3888x2592 = 7, other aspects 2..4, 8..21).
Small sizes use 130 (size 25) and 4416x2944 format 3 uses 436 (size 12). Same numbers as X70.

Size limit (V, `0x569ebc8..0x569ec18`): `limit = size_byte * w * h / 80`. L FINE:
`48*7728*5152/80 = 23,888,793` bytes. In the secondary paths (`0x2db6fa8`) the encoder gets
`2*limit` capacity and a target of 95 % of `limit`.

### Table generation (V)

Base tables (bytes, APP_B): zigzag `0x32ec070`, chroma Annex K `0x32ec0b0` (entry 0 stored as 1),
alternate chroma `0x32ec0f0` (when channel `choice`, `+0x24`, is set), luma Annex K `0x32ec130`.
Scaler **`0x2c23b5c`** `(base, out, scale, option)`: `out[0] = 1`; `out[i] = clamp(base[zz[i]] *
scale * option >> 10, 1, 255)`. Callers: primary path in the stream `0x569cfbc` (from
`0x569d058`, which takes `scale = limits[0]` on attempt 1, else `jpeg_compute_scale` `0x2c23d28`),
outputs luma `0x4d9d640`, chroma `0x4d9c9e0`; secondary/preview paths `0x2db628c` (outputs
`0x3d96ae0`/`0x3d796a8`) and `0x2dd8124` (`0x3cc6cd0`/`0x3a88a90`). Encoder hardware calls:
`0x2c42f44` init, `0x2c42eac` setup, `0x2c42a68` start.

Max base value 121 (luma) / 99 (chroma): **scale 16 gives all-ones tables** (`121*16>>10 = 1`);
scale 31 (FINE) gives luma 1..3, chroma 1..2; anything below 16 is identical to 16. DC is always 1.

### What a "jpeg-max" mod would change

- Simplest (data only, after `0x569e4a0`): set the slot-0 `+0` quality of the still profiles in
  both limits tables (`0x4d9d688 + p*60`, `0x4d9e8e8 + p*60`) to 16. This makes FINE itself max.
- A separate ULTRAFINE row (X70 design): stock-choice keys on `0x685` with stock FINE underneath,
  plus an entry hook on `0x569d058` (stream code: needs the lazy-stream patch path) or on the APP_B
  scaler `0x2c23b5c`, discriminated by output buffer `0x4d9d640`/`0x4d9c9e0` (primary path),
  attempt 1 and a still profile; set scale 16 and leave retries to stock.
- Do not use stock SUPER FINE (slot 2 hangs, see the trap).

### Risks

- Output size: all-ones tables on a 40 MP 4:2:2 frame exceed the 23.9 MB FINE limit; X70 needed a
  RAF-sized reservation and capacity rewrite. The X-T5 primary output capacity/allocation and the
  remaining-shots estimator were not traced. A larger `+16` limit alone is not proven sufficient.
- On overflow the stock retry (`jpeg_compute_scale`, up to 10 attempts) rescales, so a capacity
  bound that is too small silently gives a coarser table rather than a crash (I, from X70).
- Burst/buffer arena pressure with larger JPEGs (I).

## Open questions

1. X-T5 0..8 clamp of processing `+0x1a0` (X100VI `0x314f004` equivalent) not found.
2. Menu value (setting `0x5dd`) -> development input word `0x16` path not traced.
3. Primary JPEG output capacity, file reservation and remaining-shots estimate on X-T5.
4. Which capture mode selects limits table kind 1 (`0x4d9e8e8`; `sub_2D14A38` v14 = 3 when
   `ctx[0x3a00]` is in mask `0x3C790` or mode 32 with `ctx[0x3a24]` 6..11).
5. Meaning of the unlabelled engine readers of `+0x1a0` and the XP5 register units.
