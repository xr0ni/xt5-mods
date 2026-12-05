# X-T5 4.31 — Menu lock/greyed "reason" text: RE findings

Scope: how the stock firmware decides a menu row is locked/greyed and whether it
exposes a reusable *reason* ("SET BY ANGLE") we can surface in the custom menu.
Read-only investigation via idalib. Imagebase 0x40000.

## TL;DR

- **`ui_setting_availability` does NOT return a reason code.** Its nonzero return
  is a small **display-state enum** (0/1/2/3): 0 = selectable, 1/2 = shown-but-
  disabled (greyed), 3 = hidden/excluded from the list. The *same* code is
  returned no matter *why* a setting is locked — the "why" lives only in the
  branch logic (nested dependency checks), with no text id emitted.
- **There is no reusable "reason text" function.** The row-draw path never looks
  up an explanation; greyed rows are just drawn dim with their normal name/value.
- The only reason *text* the stock UI ever shows is a **pop-up/guidance balloon
  fired when you press a locked item** (not inline beside the row). It is posted
  via a UI-event call with a **hard-coded message number per handler**, not via a
  per-setting reason API.
- **"SET BY ANGLE" is our own design paraphrase** (see `design/SPEC.md` L56/L71),
  not a firmware string. No firmware string matching that wording exists.
- **Feasible support:** a generic "LOCKED" label (and hiding state-3 rows) is
  trivial and reliable from the availability call. Real per-reason text must be
  re-implemented by us per high-value setting (replicate the dependency check);
  it is not recoverable as data from the firmware.

Confidence: **high** for the enum/no-reason-API conclusion (verified in the
availability function, two row-descriptor builders, and three draw/consumer
paths). Medium for the exact 1-vs-2 distinction (both are "disabled" display
states; not load-bearing for us).

---

## 1. `ui_setting_availability` return value — state, not reason

`sub_2BDCBFC(int setting, int key)` @ **0x2bdcbfc** (imagebase-relative; this is
the file offset IDA shows). Giant hand-written nested switch:

- Phase A: `switch(setting)` via `jpt_2BDCC94` @ 0x32e48fc.
- For container settings (e.g. `setting==0xA`) it falls to a `switch(key)` via
  `jpt_2BDCCB8` @ 0x32e5bb4, then a further `switch(key)` via `jpt_2BF0528` @
  0x32e63a0.
- Result is accumulated in **W20** and returned at the shared epilogue
  `loc_2BF0508`.

Observed return constants (W20): **0, 1, 2, 3** (`MOV W20,#0/#1/#2/#3`, plus
device-state-computed 0/2). Not a bitfield of reasons — a graded state:

| code | meaning (derived from consumers) |
|------|----------------------------------|
| 0 | **Selectable / enabled** |
| 1 | Shown but disabled (greyed) — special case |
| 2 | Shown but disabled (greyed) — common "locked" result |
| 3 | **Hidden** — excluded from the list, not drawn |

Evidence the codes are *display state*, not reason:

- `sub_29395D8` @ **0x29395d8** = the boolean wrapper:
  `return (unsigned)sub_2BDCBFC(a1) == 0;`  (true ⇒ selectable).
- Row-descriptor builder `sub_2930604` @ **0x2930604** stores the result into a
  7-dword row struct field **[4]** (default-initialised to `3`):
  `a3[4] = sub_2BDCBFC(child_setting)`. So the value is a per-row attribute.
- `sub_2930748` @ **0x2930748** counts visible rows: `if (state != 3) ++count;`
  → **3 = not shown**.
- Main list painter `sub_2B9EB20` @ **0x2b9eb20**: after `sub_2930604(...)`,
  `if (state==3) goto skip;` → state-3 rows are dropped; 0/1/2 rows are drawn
  (dimming handled by the draw style, no text).
- Per-option builder `sub_2930A10` @ **0x2930a10** and the option-state table
  builder `sub_293DBB0` @ **0x293dbb0** likewise store the raw code per option
  into an array (`0x23AA73C + 4*idx`) for the picker to grey entries.

Because the per-setting cases that lead to a given code are many different
device-state branches all funnelling to the same `MOV W20,#2` / `#3`, **the
cause is not encoded in the value.** Example branches in the tail
(`loc_2BF0544`+): checks on `MEMORY[0x25BCB88]` (movie-mode flag; `==45`),
`MEMORY[0x25E3760+0x117B8]`, `sub_12E726C(...)`, `sub_113360C()` etc., each of
which can yield code 2 or 3 — no text produced on any path.

### Signatures
```
int  sub_2BDCBFC(int setting, int key);   // 0x2bdcbfc  availability/display-state
bool sub_29395D8(int setting);            // 0x29395d8  == (sub_2BDCBFC(setting)==0)
__int64 sub_2930604(uint setting, uint row, _DWORD *out7);  // 0x2930604 row descriptor
__int64 sub_2930748(uint setting, uint *out);               // 0x2930748 row/page counts
```
Row descriptor (`out7`, from sub_2930604): `[0]=?`, `[1]=text/id`, `[2]=value`,
`[3]=converted/display value (via sub_2BF188C)`, **`[4]=availability state`**,
`[5],[6]=flags`.

## 2. Is there a separate "reason" function? — No (reusable one)

Searched all 7 external callers of `sub_2BDCBFC`
(`sub_2930604`, `sub_2930A10`, `sub_293DBB0`, `sub_29395D8`, `sub_293DBB0`,
`sub_29BD398`, `sub_29BEBF8`) and the row-draw/paint functions
(`sub_2930748`, `sub_2B542D4`, `sub_2B9EB20`, `sub_2B544D8`). Every one uses the
return purely as an **enable/visibility flag** (`==0` gate or `!=3` skip). None
fetches or draws an explanatory string next to the row.

The only place reason *text* is emitted is the **press-blocked pop-up** path, in
the per-setting input handlers (`sub_29BD398` @0x29bd398, `sub_29BEBF8`
@0x29bebf8 — these handle setting id 10 / shutter). When the item is locked they
post a guidance balloon via a UI-event dispatcher:

```
sub_12E6748(evt=50, 1, msg_id, 0, 0)   // 0x12e6748  generic "show message" event
sub_2BAF34C(msg)  // 0x2baf34c -> sub_12E6748(50,1,msg,0,0)   e.g. msg 86, 121
sub_2B924AC(a,4)  // 0x2b924ac -> sub_12E6748(52,a,4,0,0)     e.g. a=0x54/0x55
sub_2B92810(x)    // 0x2b92810 -> sub_2B924AC(0x54|0x55, 4)
```

The `msg`/`a` numbers (84, 85, 86, 121, …) are **hard-coded per branch** in the
handler, i.e. the mapping "this lock ⇒ this message" is baked into the button
logic, not a `reason_for(setting)` lookup. They are also *press-time*
notifications, not the inline "beside the row" reason our design wants.

## 3. The reason strings

- **No firmware string = "SET BY ANGLE" or equivalent inline reason.** That
  wording is ours (`design/SPEC.md` L56, L71; `tokens.json` "reason notes").
  In the stock UI the greyed SHUTTER SPEED row in movie mode simply shows the
  computed Tv (e.g. `1/48`) dimmed, with no explanatory label.
- Firmware lock-related strings that *do* exist are **press-blocked warnings**
  (`WRN_*`, resolved through `atlas/id-keys.tsv`), not inline reasons. Samples:
  `eb WRN_REDEYE_NOT_PB`, `ed WRN_REDEYE_NOT_MOVIE`, `ef WRN_REDEYE_NOT_RAW`,
  `13f WRN_CANNOT_TRIM_RAW_F`, `196 WRN_CANNOT_SET_DPOF_F`,
  `700 MSG_MSG_TTLLOCK_ERR`. These are feature-specific caution popups.
- Angle/shutter keys found are **labels/values**, not reasons:
  `2aa X_REC_MD_P360_SET_ANGLE`, `6c5 MSG_TITLE_STROBE_FLASHANGLE`,
  `UI_MENU_KIND_REC_TURNING_ANGLE`, `UI_SETP_TURNING_ANGLE`.
- The press-time guidance message numbers in §2 (84/85/86/121) are indices into
  the firmware's notification/guidance table, **not** `id-keys.tsv` text-ids, so
  they don't resolve 1:1 to a MSG_* key without decoding that table (not done;
  low value for inline display).

Text-id → key resolution (for the labels you *do* draw): `handler(id) =
0x11A0708 + (id-0xCF)*0xC`, then look up `research/xt5-431/atlas/id-keys.tsv`
(`id  KEY`). This is how row names/values become strings — it is not involved in
any lock reason.

## 4. Runtime recipe (what a custom-menu caller can actually do)

To know a row's lock state at runtime:
```
int st = sub_2BDCBFC(setting_id, option_key);   // 0x2bdcbfc
// st == 0 -> selectable
// st == 3 -> hide the row (stock does)
// st == 1 or 2 -> draw dimmed / "LOCKED"
// or boolean: sub_29395D8(setting_id) != 0  -> selectable   (0x29395d8)
```
For a value row, build the descriptor and read field [4]:
```
_DWORD d[7];
sub_2930604(setting_id, row_index, d);   // 0x2930604
int st = d[4];                           // same enum as above
```
There is **no** `get_reason_text_id(setting)` to call — the enum is all you get.

### To display real reasons: re-implement per setting (no firmware data path)
Because the firmware only encodes "why" as branch logic, surfacing e.g.
"SET BY ANGLE" means we replicate the specific dependency check ourselves and
emit our own string. The ingredients are visible in `sub_2BDCBFC`'s branches:

- **Movie-mode gate:** `MEMORY[0x25BCB88] == 45` is the recurring "in movie/video
  mode" discriminator (used across `sub_2BDCBFC`, `sub_2B542D4`, the handlers).
  `MEMORY[0x25BCC94]`, `MEMORY[0x25E3760 + 0x117B8]` (==7), and
  `MEMORY[0x25E3760 + 0x181D2C]` are secondary movie-state gates.
- **Shutter container = setting id 10 (0xA).** Its availability is delegated to
  sub-settings: cases call `sub_2BDCBFC(0x738,8)`, `(0x73E,8)`, `(0x823,2)`,
  `(0x824,2)`, `(0x7DF,6)`, `(0x7E0,6)` (movie shutter-speed / angle option
  groups). The "SET BY ANGLE" condition corresponds to the movie **shutter-unit
  = ANGLE** toggle being on while in movie mode — read that config var (locate it
  from the SHUTTER ANGLE / shutter-unit menu setting) and, when true, render our
  own "SET BY ANGLE" beside the dimmed SHUTTER SPEED row.

Recommended plan for the mod:
1. **Phase 1 (free, reliable):** generic treatment — use `sub_2BDCBFC` state to
   dim rows (1/2) and hide rows (3). Optional generic amber "LOCKED" label.
2. **Phase 2 (opt-in, a few high-value rows):** a small hand-authored table
   `{setting_id -> reason_string}` where we reproduce the stock dependency check
   (shutter-speed↔angle, items locked by F-Log/HLG, bit-rate/file-format locked
   by movie mode). Each entry is a few lines reading the relevant `MEMORY[...]`
   gate; the strings are *ours*, since firmware has none.

## Unknowns / not pursued
- Exact 1-vs-2 display distinction (both render as disabled; not needed).
- Full decode of the press-time guidance table (msg #84/85/86/121 → wording).
  Only needed if we want to mirror stock *pop-ups*, not inline reasons.
- The precise config address of the movie "shutter unit = ANGLE" toggle (knowable
  from the SHUTTER ANGLE menu setting id when Phase 2 is implemented).

## Key addresses
| addr | name | role |
|------|------|------|
| 0x2bdcbfc | sub_2BDCBFC | availability / display-state (setting,key)->0..3 |
| 0x29395d8 | sub_29395D8 | bool selectable wrapper (==0) |
| 0x2930604 | sub_2930604 | build row descriptor; [4]=state |
| 0x2930748 | sub_2930748 | row/page counts; state!=3 counts |
| 0x2930a10 | sub_2930A10 | build per-option descriptor; [1]=state |
| 0x293dbb0 | sub_293DBB0 | build per-option state array @0x23AA73C |
| 0x2b9eb20 | sub_2B9EB20 | main list painter; skips state==3 |
| 0x2b542d4 | sub_2B542D4 | a drawer; uses sub_2BDCBFC==0 as gate |
| 0x29bd398 / 0x29bebf8 | handlers | setting-10 press; fire guidance popups |
| 0x12e6748 | sub_12E6748 | UI "show message" event dispatcher |
| 0x2baf34c | sub_2BAF34C | posts guidance msg (hard-coded #) |
| 0x32e48fc / 0x32e5bb4 / 0x32e63a0 | jump tables | the 3 switch tables |
