> **This is the raw engineering log** — every experiment, address, and camera result in
> chronological order. It's deliberately dense and byte-level; it exists so we don't repeat failed
> approaches. **If you just want to understand the system, read [HOW_IT_WORKS.md](HOW_IT_WORKS.md)
> instead.** Come here only when changing low-level behavior.

# X-T5 4.31 MOD MENU from an SD card: what works, what failed, and why

Status 2026-11-28: **v4 is camera-confirmed.** A MOD MENU category below SAVE DATA SET-UP in the
wrench (SET UP) tab opens like a stock section, shows a DEMO TOGGLE row with stable labels, opens
the stock OFF/ON choice and keeps the value. Nothing is written to internal flash; a normal boot
without the card is stock.

Firmware: X-T5 4.31, update `FWUP0030.DAT` sha256 `790d6dee…5421724e`.

---

## 1. Quick start (reproduce the working card)

```sh
# in xt5-sd-mod-pipeline/
# 1. cave program (WSL: clang 14, ld.lld, llvm-objcopy)
wsl bash mod_menu_v2/build_cave.sh            # -> mod_menu_v2/cave.bin/.sym/.dis (refuses > 788 bytes)
# 2. card from the stock pair in this folder (ffboot.bin + marble_init.bin, CRC 0x8730fb54)
python -X utf8 scripts/build_mod_menu_v4.py . mod_menu_v2/cave.bin output_mod_menu_v4
# 3. copy ONLY ffboot.bin + marble_init.bin to the SD card root (label FUJIMOD), verify SHA-256
```

Boot: hold front dial + back dial at power-on, about 80 s. Recovery from any hang: battery out,
card out, normal boot (verified twice). Never put `FWUP*.DAT` on the card; never confirm an update.

Card outputs kept: `output_setup_v1b` (data-only, stable), `output_mod_menu_v2f` (last pre-v3
fallback), `output_text_slot_probe` (diagnostic), `output_mod_menu_v4` (**working**). The
`DO-NOT-BOOT-sd-card-setup-category-*` folder one level up is unsafe (code in syslog RAM).

---

## 2. Facts that everything rests on (verified)

### SD boot
- With the stock startup card (selector 1, section 4 redirected by `0x2ec4 = 0xd2a40000`) **only
  APP_A (section 4, `0x1101000..0x1c340e0`) comes from the card**. Section 0 and the later sections
  (APP_B `0x28eb000+`, the lazy text/UI stream `0x4e70000`) are loaded from internal flash
  (`x70view firmware/x-t5/4.31/sd-stock-selector-startup.json`). **Card patches must be in APP_A;**
  anything elsewhere is patched at runtime.
- `ffboot.bin` file offset == RAM address. Marble CRC: find `u64 len(ffboot)` in marble_init.bin,
  CRC32 of ffboot.bin is the u64 at +8 (offset `0x1c758`). The pipeline's stock pair equals the
  repo tool's (`tools.sd_boot.xp5_mods`) startup card byte for byte apart from mod bytes.
- APP_A code ends at `0x15ed2a7`. The **p4 cave `0x15ed2a8..0x15ed5c4` (796 B) is the only free
  executable space on the card** (we link at `0x15ed2b0`, limit 788 B).
- Zero run **`0x199d0e8..0x199fbc0`** (APP_A data, RW-NX): no ADRP/ADR/pointer from any code
  (loader, APP_A, APP_B) — used for all menu tables and data.
- `0x4c0000` (the old mod arena) is **kernel syslog bank 1**: `sub_56C48` zeroes
  `[0x4be034,0x4ddff4)` at kernel init and logging overwrites it. Never place SD code/state there.

### Menu engine (XP5 LP64 tree, same shape as X-H2S 7.30)
- Node 0x38 B `{index, kind, setting, rows_per_page, flags, pad, parent*, children*, records*, u16 ordinal}`;
  child rows `{int key; pad; node*}` ending key `0x7ffffffe`; records 0x60 B
  `{u64 title-template, u64 labels[3], …}`, record tables end with an all-0xFF sentinel record.
- **SET UP (wrench) = node `0x1bc7340`, registry id 128, root 0 key 294, 6 sections**
  (USER SETTING … SAVE DATA SET-UP; network is its own tab). Children `0x1bc1958`, records `0x1bc19c8`.
  *Not* `0x18607b8` (old H11 target, wrong node).
- POWER MANAGEMENT section `0x1bc5e40` (id 191, setting 327, keys 0,3,7,8). Its leaves carry index
  191 (stock rule: **a setting leaf carries its section's id**).
- `menu_registry_lookup 0x12e4b88` (APP_A; id kept in `w4` until its RET `0x12e4bc8`).
  **Stock resolves pages by id**, not only by child pointers.
- Cursor `0x23aa718`: node +0, ordinal +8, position +0xc, saved keys +0xfd4, depth +0x1a34,
  node history +0x1a40, active flag +0x1ab8 (`0x23ac1d0`). Differs from X-H2S.
- **Rows are found by key** (`sub_293C2C4`): two rows with the same key in one page break cursor
  movement. Every SET UP key and any key > 597 take the default case of
  `ui_setting_availability`.
- Page/leaf classification: `ui_menu_uses_cached_report 0x1133bc8` structural fallback =
  `parent && parent->index != index && (child || parent->setting != 10)` → page; else leaf.

### Hook sites (X-T5 ⇄ X-H2S, matched by masked signatures; entry words checked)
| X-T5 | role | stock entry word |
|---|---|---|
| `0x2bc8618` | ui_apply_property_option (setting, row) | `stp x29,x30,[sp,#-0x80]!` `a9b87bfd` |
| `0x2bd5cb8` | ui_property_current_option (setting) | `stp …#-0x90!` `a9b77bfd` |
| `0x2bd3678` | ui_classify_shooting_property_update (mode, setting, row) | `stp …#-0x20!` `a9be7bfd` |
| `0x2bdcbfc` | ui_setting_availability (setting, key) | `sub sp,sp,#0x440` `d11103ff` |
| `0x1133bc8` | ui_menu_uses_cached_report | `mov w6,w0` (do **not** hook, see §4) |
| `0x293df70` | menu_cursor_change_level (stores +0x7c/+0x134/+0x1a0, page offset 0x718) | |
| `0x113465c` | ui_setting_kind_cache_reset | |

### Runtime services (APP_A unless noted)
- Mapper **`0x14c9a18(addr, size, flags)`**: flags 1 read, 2 write, 4 execute (7 = RWX accepted
  on camera); takes kernel lock 95, cleans D-cache, edits tables, cleans `0xbe000..0x4be000`.
- D-cache clean `0x14c97ac`; **I-cache invalidate `0x5b890`** (`IC IALLUIS; DSB; ISB`).
  (`0x9c890` in older notes is the X100VI address — wrong for X-T5.)
- `malloc 0x15e1c58` (X-Turbo fact, unused so far).

### Text
- Label draw (`0x524e7c0`, lazy stream) reads per id: style, size, string, attributes; menu rows
  use variant 0.
- Language bank: **runtime table `[0x5696bd0] = 0xe40000`**, 384 KiB per language loaded from flash
  (`0x2a60000 + lang*0x60000`); records ids 1..`0x141c`, 16 B `{u16 style, s8 count, pad, variants*}`,
  variant entries `{UTF-16 string*, u64 metrics}`; **every pointer lies inside the bank. There are no
  free ids** — `0x1414..0x1417` are live pairing messages.
- **Runtime text slots `0x141d..0x1429`**: inline entries of the RAM table `0xbc35f8`, 0x42 B each
  (UTF-16 text +0..+0x37, sizes +0x38/+0x3a), handled natively by every accessor. On X-T5 they show
  `?MSG_…` placeholders for absent features (camera probe):
  `141d ?AM?, 141e/141f H264ALLIM, 1420/1421 H265ALLIM, 1422 FTPSET_CAPTION9, 1423 VLOG_MSELF,
  1424 VLOG_FACEDETECTIO, 1425 VLOG_ISMODE, 1426 VLOG_HIGHSPEED, 1427 COPYRIGHT,
  1428 9LEVER_TILT, 1429 10LEVER_TILT`. **8-byte aligned entries: slots 0,4,8,12** (`0x141d`,
  `0x1421`, `0x1425`, `0x1429`).
- Stock strings: **ON `0xcf`, OFF `0xd0`**; SET UP section label POWER MANAGEMENT `0x5eb`.

---

## 3. The working design (v4)

Card (APP_A data, `build_mod_menu_v4.py`):
- SET UP's children/records move to `0x199d100`/`0x199d180`: 6 stock rows + **row key 2600 → page**
  + stock end row; 6 stock records + `{0x353, labels[0]=0x1425}` + stock 0xFF sentinel.
- **Page `0x199d480`: POWER MANAGEMENT's header unchanged (id 191, setting 327)**, parent SET UP,
  1 row `{key 0 → leaf}`, record `{0x35a, labels[1]=0x1429}` + sentinel.
- **Leaf `0x199d5a0`: copy of POWER OFF TEMPERATURE's leaf `0x187be50` (kind 10, 8 rows/page),
  index 191, setting `0xe02`** (virtual), choices with stock OFF/ON text.
- Label table `0x199d740` `{slot entry, our text}` ×2; padded UTF-16 texts at `0x199d780`.
- `menu_registry_lookup` RET `0x12e4bc8` → `b 0x15ed2b0`; cave.bin at `0x15ed2b0`.

Runtime (`mod_menu_v2/cave.S`, 700 B):
1. **id 191 → our page only while the cursor is on our page or leaf**; otherwise stock POWER MANAGEMENT.
2. With the menu open: if `0x2bc8618` still holds its stock word → install (3 passes: verify every
   site holds stock or our branch; map cave page + every site page RWX; write all branches; D-clean;
   I-invalidate).
3. Every lookup with the menu open: copy "MOD MENU"/"DEMO TOGGLE" into the text part of slots
   `0x1425`/`0x1429` (`0xbc3808`/`0xbc3910`) when their first 8 bytes differ.
4. Gates for setting `0xe02`: apply stores the row (0/1) in `toggle`, value returns it, valid =
   mode 1 && row < 2, availability = 0. Every other setting replays the stock entry instruction.

DEMO TOGGLE is its own setting: its value lives only in the cave's `toggle` word (RAM, resets to
OFF at boot) and nothing stock reads it.

---

## 4. What failed, and why (do not repeat)

| Card | Change | Camera result | Real cause | Lesson |
|---|---|---|---|---|
| H11 (old) | Tree injection on `0x18607b8` | nothing visible | wrong node (not SET UP), malformed node (index 0x1000, no rows) | verify node identity (X-H2S page keys, roles) |
| xp5_mods card | mod region `0x4c0000` | not booted (caught) | syslog bank zeroed/overwritten | check placement against syslog/BSS research |
| card-mode plan | donor `0x2c88e1c` in APP_B | not built | APP_B is reloaded from flash on SD boot | only APP_A survives |
| v1 | new row reused key 165 | row drawn; SAVE DATA + new row unreachable | rows are found by key | unique keys (2600) |
| v1b | unique key, POWER copy | **works** (data only) | — | baseline |
| v2 | text hook + gates, ★ label | label OK, page showed POWER rows; ★ blank | stock resolves page id 191 → stock page; font has no ★ (◆●■▲ neither) | answer ids in lookup; ASCII labels |
| v2b | own ids 203/223 | 2 pages, jumps to IMAGE QUALITY | template leaf has 1 row/page; leaf needs section's id | copy a section leaf; leaf id = page id |
| v2c | leaf id 203, rpp-8 donor | value works; inline edit; page drawn late; label vanishes | shutter-angle's report gate made the leaf a page | **no report gate on X-T5** |
| v2d–v2f | text ids moved, reload hook | label still vanishes | **page id 203 itself** (not text) — not tested in isolation | isolate before fixing |
| v3/v3b | seed text records in bank `0xe40000` | **froze on MENU** (twice) | out-of-bank pointers; ids were live pairing messages | never write the language bank; check id usage across all messages |
| probe | 13 rows labelled with slots, no writes | placeholders shown, then all blank | proved vanish = page id 203; showed free slots | **read-only probe first** |
| **v4** | id 191 answered in context, slot labels | **perfect** | — | — |

Process rules learned:
- When a symptom appears after changing two things, **build a read-only probe that isolates them
  before changing anything else.** Four cards (v2d–v3b) chased text while the cause was the page id.
- Check "unused" ids against **every** consumer (messages, not just menu records).
- Never place pointers outside the region stock expects them in (text bank).
- Old pipeline notes (H9–H12, `build_autonomous.py`, `0x9c890`, `0x18607b8`) are leads, not facts.
- Copy a stock node of the same role (section header, section leaf) and change as little as possible.

---

## 5. Known limits and next steps

- The page shares id 191 with POWER MANAGEMENT: the camera may remember one cursor position/kind
  cache for both (harmless so far).
- No slide-in investigation needed any more (v4 behaves like stock).
- DEMO TOGGLE value is RAM only (OFF after reboot).
- Cave space left: ~88 B. Bigger features: map part of the data cave RWX with the mapper.
- Free text slots for more labels: aligned `0x141d`, `0x1421` (or unaligned slots with byte copies).
- To make the toggle do something: find where the feature lives, hook it, read `toggle`, fall through
  to stock when OFF.

## 6. Files

| Path | What |
|---|---|
| `mod_menu_v2/cave.S`, `build_cave.sh` | runtime program (v4) and its build/checks |
| `scripts/build_mod_menu_v4.py` | working card builder (imports `build_mod_menu_v2.py` helpers) |
| `scripts/build_setup_category_v1.py` | data-only v1b builder |
| `scripts/build_text_slot_probe.py` | read-only slot probe |
| `../notes/xt5-menu-phase-a.md` | menu RE notes and hook-site map |
| `../notes/xt5_stream_00f20274.bin`, `xt5_text_bank0.bin` | decoded lazy stream, English text bank |
| the local x70view clone, branch `xr0ni/xt5-431-setup-category` | repo-side research note `research/xt5-431/menu-edits.md`, 13 symbol rows (uncommitted) |

## v5: C mod + SD loader (Phase 0, item 1). Built 2026-11-28, NOT YET CAMERA-TESTED
- The mod is C (x70view `decomp/mods/aarch64/xt5-setup-category`: menu.c + menu_hooks.S), built with `mod.py build --target xt5-431 --mode card`.
  - `xt5-431.json` now has `card_region` 0x1b98000/16 KiB. It is an APP_A zero run with no code or pointer refs from the loader, APP_A, APP_B or the stream.
  - It also has `card_bss` 0x199e000.
  - Build script: `notes/wsl_build_loader_mod.sh`.
- Loader: `mod_menu_v2/loader.S` at 0x15ed2b0, 372 B. It is built by `build_loader.sh` with `MOD_LOOKUP` = the override address.
  - The card branches menu_registry_lookup's entry (`mov w4,w0`) to the loader. While the menu is closed, the stock lookup runs.
  - The first lookup with the menu open does the load:
    1. Verify the runtime word table at 0x199d800. Each word must be old or new.
    2. Map RWX: the cave page, the region and every word page.
    3. Write the words.
    4. Clean the D-cache and invalidate the I-cache.
    5. Set `loaded`. From then on every lookup tail-calls the mod.
- Card builder: `scripts/build_mod_menu_v5.py STOCK MOD_BUILD LOADER_BIN OUT`. It reuses v4's tables and drops v4's cave and label data.
  - Words in APP_A are written on the card. All others go in the runtime table.
- To add a mod: add C to the mod, rebuild it, copy `manifest.json`, `ram-patches.json` and `region.bin` into `mod_builds/<mod>/`, rebuild the loader, then rebuild the card.
- Fallback: `output_mod_menu_v4`.
- **v5 camera result 1 (2026-11-28):** the menu, page and labels worked. Clicking DEMO TOGGLE froze the camera.
  - Cause: the mod's `toggle` lives in card_bss 0x199e000, which is an APP_A data page that is **read-only**. Reads work and the first store faults. v4 kept `toggle` in its RWX-mapped cave page.
  - Fix (v5b): pass 2 of the loader also maps the card_bss page RWX. The card builder refuses a loader without CARD_BSS.
  - RULE: the loader must map every page a mod writes.

## v6: persistent settings (Phase 0, item 2). CAMERA-CONFIRMED 2026-11-28
- Uses the stock synchronous file wrappers. These were ported from X-H2S at delta -0x31ffd0, with a masked whole-body match and BL targets equal to the known libfuji_fs_* (`notes/xt5_fs_port.py`):
  - fs_path_mkdir 0x1122748, fs_file_open 0x1122a60 (mode 0 read, 1 create/truncate);
  - fs_file_read 0x1122b70, fs_file_write 0x1122ba4;
  - fs_file_close 0x1122bd8, fs_path_unlink 0x1122c50.
  - All are added to x70view `symbols.tsv`.
- File `A:\FUJIMOD\XT5MOD.BIN` (B: fallback) = `{u32 'FMX5', u32 version 1, u32 toggle}`. The firmware's own camera paths use A:\DCIM.
- Load: once, on the first value read (first page draw). Save: on each apply that changes the value, after load (it never overwrites the file with defaults).
- Proof on the card: `FUJIMOD\XT5MOD.BIN` exists after a toggle change, and the value survives a power cycle.
- Camera result: the toggle stayed ON after a reboot. The card holds `FUJIMOD\XT5MOD.BIN` = `46 4d 58 35 01 00 00 00 01 00 00 00`. The write from the menu task had no visible lag or fault.

## v7b: menu framework + shared text slots (Phase 0, items 3+4). CAMERA-CONFIRMED 2026-11-28
- **Items** are defined in x70view `xt5-setup-category/items.c`. Each has a label and 2..8 choices; a choice is a stock text id or a custom UTF-16 string. The current limit is 8 rows on one page (rpp 8).
  - To add an item: append it to items.c, raise `SETUP_CATEGORY_ITEMS`, rebuild the mod and the card.
- **Card:** `scripts/build_mod_menu_v7.py` reads `fm_items` from region.bin and `mods.sym.txt`, then generates:
  - the page: rows key i, labelled with slot pool_slot(i);
  - leaf i: index 191, setting 0xe02+i, choice rows, and an unused node ordinal (322, 323, 324, 329, 497, 498, 499, 508; stock ordinals are unique per node).
  - Leaf records point at the mod's `leaf_records[i]` in card_bss. The builder checks the per-screen text budget.
- **Text past 13:** the 13 inline slots are shared by context, rewritten on every lookup with the menu open.
  - 0x1425 always holds "MOD MENU", and each label owns one slot.
  - The remaining slots go to whatever the cursor's screen shows: each row's current value on the page, or every choice of the open leaf. Records are rewritten to name those slots.
  - Total texts are unlimited, at most 12 per screen. The demo has 16 custom texts.
  - Rejected: raising the stock bound. 0x1429 appears at 55 sites in the lazy stream plus 18 in flash, and the stream reloads from flash.
  - Re-diagnosis: the v3 freeze was probably the same read-only APP_A store as v5, since v3 wrote variant buffers at 0x199d800. The language bank itself was never proven unwritable.
- card_bss is now 0x199e000..0x199fbc0 (2 pages mapped RWX by the loader). The word table moved to 0x199df00.
- The value file is version 2: `{'FMX5', 2, count, u32 values[count]}`. A v1 file is ignored, so values reset to the item defaults.
- **Check before the camera:** `scripts/emu_mod_menu.py CARD MOD_BUILD` (Unicorn in a scratch venv) runs the linked mod against the card's APP_A and checks page and leaf contexts, gates, value follow-up and stock lookups. It passes for v7.
- **v7 camera result (2026-11-28):** the new items show. Values did NOT survive a reboot.
  - Cause: `fs_file_open` mode 1 (flags 0x32) adds a NEW directory entry even when the name exists. The card had 7 `FUJIMOD\XT5MOD.BIN` entries; reads open the first one, the old v1 file, which is ignored.
  - Fix (v7b): before the create, save unlinks every copy (`fs_path_unlink` 0x1122c50, up to 32 times). RULE: unlink before a mode-1 create.
- **v7b camera result:** values survive a reboot. The card holds ONE `XT5MOD.BIN` (the duplicates were removed) = `FMX5, v2, 4 items, values 1 2 0 3` (ON, HARD, RED, HUGE).

## v8: OSD drawing hook (Phase 0, item 5). CAMERA-CONFIRMED 2026-11-28 (works as intended; menu lagged with the frame on)
- **Hook:** the mod takes `osd_convert_install` 0x1478fec's call to `osd_install_plane` 0x1478dc8 (BL at 0x147912c, `X70_HOOK_CALL`). At that point the stock converter has finished encoding the GUI frame and the pair is not shown yet.
  - Args: row, buffer row (u16 width/height), primary (RLE lines, stride align16(width)*4), secondary (u16 byte length per line), arg5. Sources: research/xt5-431/display.md (X-T5 camera-verified records and lengths) and X-H2S camera results (bytes A,B,G,R + run-1, real alpha).
- **API:** `osd.h`, built on `fm_osd_span(osd, y, x0, x1, color)`. It splices one span into a line's records, keeps exactly `width` pixels, updates the length, and leaves torn or busy lines (>2048 B scratch) unchanged. On top of it: `fm_osd_fill` and `fm_osd_frame`; colors via `FM_OSD_RGBA(r,g,b,a)`.
- Drawing post-conversion means no ghosts: every frame is re-encoded from the GUI's untouched source.
- **Demo (`demo.c`):** DEMO TOGGLE ON draws a centred frame on every plane. COLOR sets its color, STYLE its opacity (SOFT 0x60, MEDIUM 0xb0, HARD 0xff), SIZE its extent (30/55/80/95%).
- **Builder rule:** every mod word now goes through the loader's runtime table. A card-written APP_A branch into the region would run at boot, before the region is executable.
- The emulator (`emu_mod_menu.py`) also checks the OSD: a blank 960x640 plane passes through the hooked BL and produces the exact frame. It passes.
- LIMIT: mods start at the first MENU open of each boot, which is when the loader runs.
- **v8b (lag fix, built, not yet camera-tested):** the OSD planes are non-cacheable, and v8 edited lines with byte accesses, one full pass per span.
  - `fm_osd_line(osd, y, runs, n)` now copies a line in with 64-bit loads, edits it in cached scratch (1536 B in/out), writes it back with 64-bit stores, and applies all of a line's spans in one pass. `fm_osd_frame` sides cost one pass per line.
  - The emulator adds 300 random busy lines with 1..3 spans against a Python reference. It passes.
  - RULE: never touch OSD planes byte-wise; batch per line.

## Phase 1: FRAMING GUIDELINE (framing_v1). Built 2026-11-28, NOT YET CAMERA-TESTED
- FujiMod framing-guideline's guides, redrawn on our OSD API with integer geometry (`framing.c`): GOLDEN RATIO (0.382/0.618); GOLDEN SPIRAL TOP LEFT/TOP RIGHT/BOTTOM LEFT/BOTTOM RIGHT; DYNAMIC SYMMETRY (diagonals, 4 reciprocals, eye lines, eye dots).
  - The spiral sits in a golden rectangle fitted to the frame (FujiMod's fit). Its quarter arcs run through squares cut left/top/right/bottom, and it is named for the corner it winds into.
- The image area is assumed to be a 3:2 rectangle centered on each plane (LCD 960x640 = whole plane). Check against stock GRID 9.
- Hidden while MENU is open (cursor active flag). The demo rows and demo.c are removed; MOD MENU holds one row, FRAMING GUIDELINE (OFF + 6). The FujiMod port puts these choices in the stock FRAMING GUIDELINE popup; here they are a MOD MENU row.
- Each plane row is edited once with all its spans, sorted and merged (`MAX_RUNS` 24).
- Emulator: every guide is checked on a blank plane, the four spirals are verified as mirrors, and nothing is drawn while MENU is open. `EMU_DUMP_DIR` writes a PNG per guide.
- **framing_v1 camera result (2026-11-28):** after selecting a guide, taking a picture and reopening MENU, the camera FROZE. The leaf list showed no OFF. The saved value was 2 (GOLDEN SPIRAL TOP LEFT) although the owner picked the row reading GOLDEN RATIO, so the list may be shown one row off.
  - Freeze suspect 1, fixed in framing_v1b: the OSD path used about 1.4 KB of the stock GUI task's stack (guide plan, row and span arrays; the demo used about 350 B). All of it is now static in card_bss, and one conversion at a time owns it (atomic `busy`; an overlapping plane is skipped). Stack is now about 400 B.
  - The display offset is open: a photo of the list is needed.
- **framing_v1b camera result:** the list is correct (photo: OFF first; the bar marks the saved value). The freeze was NOT the stack.
  - With the guide ON or OFF: MENU works only on its first open after boot. After leaving MENU and taking a picture, every MENU open goes black.
  - Cause (inferred): the stock code holding the gate words is restored after MENU/capture, and v5+ installed the words once (`loaded` flag). Reopening MENU on the MOD MENU page then passes settings 0xe02+ to stock owners. v4's cave reinstalled whenever its site read stock, and survived reopening.
- **framing_v1c:** on every lookup with MENU open, the loader scans its word table and reruns the install (verify old-or-new, map RWX, write, cache sync) when any word reads stock again.
  - The emulator now runs the loader stub itself: first-open install, reinstall after a restored word, closed-menu path, and a foreign word left alone.
  - RULE: hook words in stock code can be restored at run time. Re-check them before relying on them.
- **framing_v1c camera result:** still black on the first MENU open after a picture (MENU works until then). The reinstall alone did not fix it.
- **framing_v1d (diagnostic + fix attempt):**
  - On every lookup with MENU open, the loader first probes write permission on the region and card_bss (`AT S1E1W`, `PAR_EL1.F`), re-maps cave/region/card_bss RWX, reinstalls words, then passes flags to the mod (x1).
  - The mod appends one line per MENU open to `FUJIMOD\DIAG.TXT` before using its tables: open count, flags (1 region / 2 card_bss not writable before re-map, 4 re-mapped, 8 install ran), OSD planes seen, the lock, CRC32 of the mod image and of the menu tables, the value, and whether settings were read.
- **framing_v1d camera result:** MENU opened on boot. After entering REC (no picture needed), reopening MENU went black.
  - DIAG.TXT held only `open 1 flags a frames 0 busy 0 ...`: card_bss not yet writable and the install ran, as expected at the first open. No line for the reopen, so it crashed before the log.
  - The "after a picture" link in earlier reports was a coincidence: leaving MENU at all is enough.
- **Cause (fixed in framing_v1e):** v7 changed the cursor test from comparing the pointer (v4–v6) to reading through it (`at->parent`). Stock calls the lookup while MENU reopens, before the cursor holds a node, and the read faulted.
  - v1e recognizes our page and leaves by address ([fm_page, 0x199df00)) and never dereferences the cursor otherwise. The speculative re-map is removed; the probe flags and DIAG.TXT stay.
  - The emulator now runs lookups with stale cursor values (0x19, unmapped, all-ones), MENU open and closed.
  - RULE: never read through stock pointers that can be stale. Compare them, or range-check them against our own memory, first.
- **framing_v1e camera result:** still black on reopen. DIAG.TXT again held only `open 1`, so the reopen crashes before any mod code runs, in stock code.
- **framing_v1f:** leaf ordinals are now those of POWER MANAGEMENT's own leaves (817, 814, 815, 816), as v4 used (817) and reopened fine. From v7 to v1e, leaves had ordinals no stock node uses (322...), and a reopen restores straight into the last node.
- **Owner finding (framing_v1f):** leaving MENU with BACK keeps reopening fine (DIAG: opens 2 and 3 logged, frames rising, CRCs unchanged, so nothing was corrupted). Leaving MENU with a **half-press**, from any page including stock ones, makes the next MENU open black.
  - The v1d/v1e log could not see this: it only started a session after a lookup with MENU closed, and a half-press exit may make none.
- **framing_v1g (diagnostic):**
  - The OSD hook counts planes converted with the MENU flag clear, so a half-press close is seen.
  - DIAG.TXT logs the 1st, 8th and 32nd lookup of each MENU session: id, stock caller, cursor node, depth, closed-frame count, flags and value.
  - The loader's AT probe is removed: AT S1E1W overwrites PAR_EL1, which stock translation reads after its own AT.
- **framing_v1g camera result:** DIAG.TXT shows boot session 1 (root → SET UP → page → leaf) and session 2 after a BACK exit (resumed at SET UP, depth 2). The half-press exit's reopen wrote no line. The guide was still drawn after the half-press, so MENU really closed.
  - So the reopen dies in stock code before the menu's first lookup, when MENU resumes deep (depth ≥ 3, stock pages included).
  - Bisecting with existing cards: v4 (same static menu edit, cave only), then v1b (data-only SET UP row, no code).
- **Bisect result (v4 SD card):** a half-press exit from stock POWER MANAGEMENT reopens fine; a half-press exit from MOD MENU goes black. So the bug is in the static menu nodes and has been there since v4.
- **Cause:** stock keeps `node_by_ordinal[ordinal] = node` at **0x1bb9288** (1,619 entries, APP_A). The MENU resume after a half-press exit restores the saved position through it, not through lookups.
  - v4/v1f: our page and leaf carried POWER MANAGEMENT's ordinals (530/817), so resume landed on the stock nodes.
  - v7–v1e: gap ordinals (322…) whose entries name nodes no menu reaches, e.g. 322 → 0x181af28.
- **framing_v1h:** the page has ordinal 322 and the leaves 323, 324, 329, 497, 498, 499, 508. The SD card image rewrites those table entries to name our nodes. Those entries belonged to nodes absent from every menu. The builder checks the table and the entries.
  - RULE: every injected menu node needs its own ordinal, with node_by_ordinal pointing at it.
- **framing_v1h camera result:** still black after a half-press exit from MOD MENU. DIAG: sessions 1 and 2 normal, no session 3. node_by_ordinal entries alone are not enough (kept anyway).
  - New suspect: the menu task dies at the half-press EXIT, not at the reopen. The guide keeps drawing because the GUI task is alive.
- **framing_v1i (full event log):** every lookup with MENU open, the first closed one, and every gate call for our settings (A apply / V value / C classify(mode) / S availability, with the stock caller) go to DIAG.TXT. The file is written at once for gate calls, session starts, closes, and lookups with the cursor on our nodes. The availability gate now goes through C to log.
- **framing_v1i log:** a normal session on our page (653 lookups, value gate calls), then `2 close i0 c1133b8c n199d480 d3 a0`: the half-press exit is clean (no gate calls, closing lookup from 0x1133b8c with the cursor still on our page). No session follows: the resume dies in stock code before any active lookup.
- **framing_v1j (workaround):** `fm_menu_park` (called from the OSD hook) runs after MENU has been closed for 3 planes. If the cursor is on our page or a leaf, it walks it up as stock BACK does.
  - Stock BACK is menu_cursor_change_level 0x293df70 with level 0x17: node = history[depth-1] (C+0x1a40) and its ordinal (C+8); saved[depth] (C+0x1944+16*d) = position (C+0xc, 16 B); depth-1 (C+0x1a34); position = saved[depth-1]. Its redraw calls are skipped.
  - The next MENU opens on SET UP with MOD MENU highlighted, the state a BACK exit leaves (proven safe).
  - The emulator checks page/leaf parking, stock nodes untouched and open MENU untouched.
  - DIAG.TXT is reduced to session opens (with the park count) and closes.

## KNOWN GOOD: framing_v1j (camera-confirmed 2026-11-28; git tag `known-good-framing-v1j`)
- The owner confirmed "perfectly working". DIAG.TXT showed 9 MENU sessions, all reopened. Every close inside MOD MENU (depth 3 page / 4 leaf) was followed by an open at SET UP depth 2 (parks +1 / +2).
- A saved SD card image and mod build with SHA256SUMS sit next to the pipeline: `xt5-sd-mod-pipeline/KNOWN-GOOD-framing-v1j/`. ffboot.bin `b0d66b7f…`, marble_init.bin `8fb9df95…`.
- Contents:
  - MOD MENU with FRAMING GUIDELINE (golden ratio, 4 spirals, dynamic symmetry) on live view;
  - values in `FUJIMOD\XT5MOD.BIN`;
  - the cursor park after half-press exits;
  - the reinstalling loader;
  - DIAG.TXT session logging (still on).
- Restore it by copying both files from that folder to the SD card root.

## Phase 2: film/image mods. Still-path probe (still_probe1), built 2026-11-28, NOT YET CAMERA-TESTED
- Research (docs/research-still-plane-hook.md): the still save sequencer runs on recb* tasks.
  - Step 0x26 (`still_step_preview_resize` 0x2d81e2c) resizes the developed main plane into the large preview and the thumbnail.
  - `still_compress` (0x2d82b6c) encodes the components through `still_jpeg_encode_start` (0x2d14a38). The primary is component 0, index 0.
  - Plane descriptor: +8 address, +0x20 pitch bytes, +0x24 width bytes, +0x28 height, +0x2c flags. Probably packed 8-bit YCbCr 4:2:2.
- Read-only probe: hooks on BL 0x2d81fd8 (B: main → preview resize) and BL 0x2d83314 (A: JPEG encode start).
  - Each records 48 descriptor bytes into a ring (card_bss) and calls stock with x0–x7 unchanged. The next MENU open logs `P<site>` lines to DIAG.TXT.
  - No pixel reads and no I/O on the capture path. Hooks install at the first MENU open (loader).
- **still_probe1 camera result:** both hooks work, photos are normal, no crash.
  - Primary = A component 0 / index 0. L 3:2 = 7728x5152: width 15456 B, pitch 15744, buffer 0x4d5b000 = pitch × height.
  - Thumbnail 160x120 (component 1), preview 640x480 (component 2). FINE+RAW adds index-1 images (160x120 and 4432x2944).
  - B fired on the main plane before the encodes, at the same address as the primary. 1:1 (3648x3648) is a window: address +0x720 (912 px) at the full 15744 pitch.
  - 2 bytes per pixel, one plane.
- **still_probe2:** hook B paints three 192x192 byte-pattern squares at the top-left (80ff80ff / ff80ff80 / 80ff8000), then DC CVAC + DSB, to settle the 4:2:2 byte order from their colors. The emulator checks the painting.
- **still_probe2 camera result:** the photo's squares showed neighbouring pixels alternating, which fits only **packed Y0 Y1 Cb Cr** (two luma bytes, then the pair's chroma). That is FujiMod's raster format. Writes at hook B reach the JPEG.

## LIGHT LEAKS (leaks1). Built 2026-11-28, NOT YET CAMERA-TESTED
- MOD MENU rows (FujiMod light-leaks choices): LIGHT LEAKS OFF/SUBTLE/STRONG, LEAK COLOR WARM/RED/RAINBOW, EXPIRED FILM OFF/ON.
- `leaks.c` runs at hook B with lib/light-leaks (AArch64 build). Each shot gets a plan seeded from cntvct.
  - Cache: DC CIVAC over the span's rows before reading, DC CVAC after writing, then DSB.
  - OFF/OFF returns before reading the plane.
- Memory layout:
  - code region grown to 28 KiB (0x1b98000..0x1b9f000; 0x1b9c000.. checked clean);
  - data arena 0x1b76000..0x1b79000 (12 KiB; APP_A zero run, no code refs or pointers; the loader maps it RWX) for the plan and field (~10 KB);
  - code-region tail 0x1b9de00..0x1b9f000 for OSD line scratch and the DIAG log text (the builder keeps code below 0x1b9de00);
  - card_bss keeps the named variables.
- The mod builds at -Os. lib/light-leaks keeps its own -O2: x70_leak_plan_draw alone is 8.5 KB.
- The emulator checks: STRONG+EXPIRED changes every row, padding stays untouched, OFF leaves the plane alone. `EMU_DUMP_DIR` renders the leaks as PNGs. The lookup address now comes from the symbol, not 0x1b98000.
- Open: continuous drive is not detected yet (FujiMod skips leaks in burst). HEIF and mode 27 do not run step 0x26.
- **leaks1 camera result:** shots work while every setting is at its default. After changing ANY MOD MENU value, FRAMING GUIDELINE included, the next shot hangs in processing (LED blinking green/red). FRAMING alone uses the same immediate-return path as the defaults, so the effect itself is not the trigger.
  - Separately: lib/light-leaks' -O2 build had 206 NEON/FP instructions (plan_draw and field_build). It is now vendored into the mod at -Os -mgeneral-regs-only. No SIMD/FP is left in the mod, and it shrank from 24 KB to 14 KB.
  - RULE: no NEON/FP in code that runs on stock tasks. Check the linked mod for SIMD after every build.
- **Bisect T1:** this build with only the FRAMING GUIDELINE row (ordinals 322/323 as v1j), keeping the still hooks, light-leaks code, 28 KiB region and arena. A hang means hooks or memory layout; fine means the three new rows (their ordinals 324/329/497 pointed table entries of hidden stock settings at our leaves).
- **T1 camera result:** with only the FRAMING row, changing it and shooting works. So the three new rows caused the hang.
- **Cause and fix (leaks2):** leaks1 rewrote node_by_ordinal entries 324/329/497. Those belong to hidden stock settings (internal 1920/1940/1912) that stock evidently reads through the table after a setting change.
  - Now only the page's (322) and the first leaf's (323) entries are rewritten (proven v1j/T1). Later leaves keep their own ordinals with the stock entries untouched; fm_menu_park keeps resume away from them. The builder checks both.
  - RULE: never repoint node_by_ordinal entries beyond the two proven ones. Hidden stock nodes are still in use.

## KNOWN GOOD: leaks2 (camera-confirmed 2026-11-28; git tag `known-good-leaks2`)
- The owner confirmed "works perfect": LIGHT LEAKS (all levels and colors), EXPIRED FILM, FRAMING GUIDELINE, setting changes and shooting.
- The SD card image, mod build and SHA256SUMS are saved in the pipeline's `KNOWN-GOOD-leaks2/`. Restore by copying both files to the SD card root.
- Known limits: continuous drive is not detected (every burst frame gets the effect); HEIF and mode 27 skip step 0x26; mods start at the first MENU open; DIAG.TXT session logging is still on.

## HIGH ISO NR BELOW -4 (nr1). Built 2026-11-28, NOT YET CAMERA-TESTED
- MOD MENU row OFF / -5 / -6 / -7. It acts while the stock HIGH ISO NR is -4.
- `nr.c` hooks the 13th BL from still_nr_group1 (0x2e689f0) to cfg_read (0x149519c), at 0x2e69104: the group-1 gain read keys[row*9 + nr] (table 0x3370690).
  - Key 0x9621 (normal row, index 0, factory 16) returns 8 / 4 / 0. Gain scales the curve by gain/64; 0 = flat (group 1 off). Every other key and OFF pass through.
  - No index outside 0..8 enters the pipeline. EXIF still records -4.
- Group 2 and the other NR stages are unchanged (true "all NR off" is not reachable through this setting, per the research).
- The emulator checks the wrapper per level and key.
- **nr1 camera result:** NR works. Shots are slow even in single drive.
- **nr1t (timing):** for each LIGHT LEAKS run, fm_leaks_apply records generic-timer ticks for the stages (plan+field, DC CIVAC before, effect, DC CVAC after) and the rows touched. The next MENU open logs a `T runs N rows R us plan civac apply cvac` line in DIAG.TXT.

## v8: mods load from the SD card (xcape1). Built 2026-11-28, NOT YET CAMERA-TESTED
- Memory (docs/research-heap-allocator.md): the stock newlib malloc heap is only 2 MiB. The kernel page-table arena 0xbe000..0x4be000 is nearly empty: the allocator 0x58bc0 bumps an index [0xa4338] from the bottom, ~29/1023 pages used.
  - 0x400000..0x600000 is one EL1 RWX write-back block, within ±128 MiB of all hooked stock code. So mods link at a fixed address with direct branches: no relocations, no veneers.
- **Core** (`mod/xt5-core`, card mode in the APP_A region, ~1.1 KB): the loader stub branches the lookup here. At the first MENU open it:
  - checks the table index leaves 64 KiB below 0x440000 and that 0x440000..0x4bc000 is all zero;
  - maps it RWX and reads `FUJIMOD/XCAPE.BIN` (A:, then B:) straight into 0x440000;
  - DC CIVACs the range, installs the file's hook words (verify old-or-new, map, write, whole D-clean 0x14c9780, I-inval 0x5b890) and forwards lookups;
  - re-checks the words on MENU-open lookups.
  - Any failure: stock lookups, not retried until reboot.
- **XCAPE.BIN** (`builder/build_xcape.py`): header {'XCP1', 1, base, image bytes, region bytes, lookup, words}, the hook words (all but the lookup override), then the image-mode build at 0x440000..0x4bc000 (`tools/build_mod_sd.sh`; code, data and bss together, raw-pointer memory removed).
- The SD card image builder is `builder/build_card_v8.py`: tables from the arena build. Everything runs through `tools/build_sd_card_v8.sh`.
- The emulator runs the real core with emulated file wrappers: refusals (index, used page), load, hooks, then every check on the loaded image.
- Hook words now total 8. Adding a mod means rebuilding XCAPE.BIN; the SD card image changes only for new menu rows.
- **xcape1 camera result:** loading from the SD card works ("works perfectly"): menu, framing, leaks and NR all run from XCAPE.BIN. EXPIRED FILM (first real test) hangs the save in image processing.
- **xcape2:** the effect now runs row by row through a cached 16 KB row buffer.
  - Each row: DC CIVAC, 64-bit copy in, x70_leak_rows, 64-bit copy out, DC CVAC.
  - The plane is very likely uncached like the OSD planes. light-leaks touched it a byte at a time, and EXPIRED touches all 40 MP rows. The same cause probably explains the earlier "slow even on single".
  - The per-stage timing now reports copy-in / effect / copy-out.
- **xcape2 camera result:** EXPIRED FILM still hung, and the owner asked to remove it. It is gone (rows, code path).
  - Saved values are now version 3 (the item order changed), so values reset once.
  - Lesson: full-frame per-pixel work outruns the still save step on this body. The plane is uncached, there is no cached alias (`uncached_alias 0`), and the CPU is slow over 40 MP. HALATION (full frame) needs a speed plan before it is built.

## DATE STAMP (xcape3). Built 2026-11-29, NOT YET CAMERA-TESTED
- FujiMod date-stamp's renderer (stamp.c + header-only seven-segment, vendored) draws the camera date or time bottom right in the plane window, last at hook B.
- Rows: DATE STAMP OFF / ORANGE LED / WHITE / YELLOW; STAMP FORMAT YY MM DD / DD MM YY / MM DD YY / TIME. The corner is fixed at BOTTOM RIGHT, because the flat page's text budget is full at 6 rows.
- Clock: `fuji_native_rtc_read` 0x13dc8cc (X-Turbo label, now given a verified extent). out = year-2000 (u16 year low byte + 48 wraps), month, day, hour, minute, second; returns -10 when not ready.
- Cache: DC CIVAC over the bottom eighth before drawing, DC CVAC over the drawn box after. Cost is the stamp box only.
- The emulator emulates the clock, checks only the bottom-right corner changes and OFF is untouched, and renders `'26 11 29` (orange) as a PNG.
- **xcape3 camera result:** DATE STAMP and LIGHT LEAKS work on the first shot. The second shot froze in processing. The owner is unsure whether this started with xcape3.
- **xcape4:** fuji_native_rtc_read (power-MCU exchange) is no longer called on the still task. fm_clock_sync reads it on the menu task at each MENU open, with cntvct/cntfrq beside it. A shot's time = that reading + elapsed ticks (civil/days arithmetic, 2000..2099). With no reading, no stamp is drawn. The only RTC call site is fm_clock_sync (checked in the disassembly).
  - If shots still freeze: test 2 shots with DATE STAMP OFF + LIGHT LEAKS STRONG, then 2 with LIGHT LEAKS OFF + DATE STAMP ON, to isolate.
- **xcape4 camera result:** LIGHT LEAKS now works across multiple shots (the second-shot freeze is gone), but DATE STAMP was never drawn.
  - Stock never uses the generic timer: there is no CNTFRQ/CNTVCT access in the image or the stream. CNTFRQ_EL0 is likely 0, which the code treated as "no clock".
- **xcape5:**
  - Dates are drawn from the latest MENU-open RTC reading.
  - With CNTFRQ 0, the timer rate is measured from two readings at least 60 s apart, and then the time advances between MENU opens.
  - TIME is drawn only once a rate is known.
  - The DIAG.TXT session line now logs `clock rtc<result> hz<rate> ticks<cntvct> syncs<n>`.
  - RULE: do not rely on the ARM generic timer on this body without checking it ticks and has a rate.

## KNOWN GOOD: xcape5 (camera-confirmed 2026-11-29; git tag `known-good-xcape5`)
- Contents: mods load from FUJIMOD/XCAPE.BIN (core + arena); FRAMING GUIDELINE; LIGHT LEAKS (multiple shots); HIGH ISO NR BELOW -4; DATE STAMP (menu-task RTC).
- Restore: copy ffboot.bin, marble_init.bin and FUJIMOD/XCAPE.BIN from `KNOWN-GOOD-xcape5/` to the SD card.

## FILM BORDERS (xcape6). Built 2026-11-29, NOT YET CAMERA-TESTED
- FujiMod lib/film-border is vendored (fonts included; mod ~93 KB) and drawn at hook B after LIGHT LEAKS and before DATE STAMP. DATE STAMP takes the border's thickness as insets.
- Row FILM BORDERS: OFF / 35MM NEGATIVE / 35MM SLIDE / INSTANT / THIN BLACK / 35-TO-120. Only border pixels are written. Cache work: DC CIVAC/CVAC over the band rows and side columns only.
- Edge print: "FUJIFILM ▸ nA" / "▸ n", with frame n = shots since boot, 1..36. The X-T5 film-simulation name is not wired yet.
- To fit the flat page's text budget, LIGHT LEAKS and LEAK COLOR are one row: OFF / SUBTLE WARM / RED / RAINBOW / STRONG WARM / RED / RAINBOW. Saved values are version 4 (they reset once).
- Emulator: every style writes only its bands and columns, OFF is untouched, and each style is rendered as a PNG. Tests set rows by name.

## DATE STAMP merged + JPEG MAX (xcape7). Built 2026-11-29, NOT YET CAMERA-TESTED
- DATE STAMP is one row like LIGHT LEAKS (value = format * 3 + style + 1): OFF / ORANGE, WHITE, YELLOW DATE ('YY MM DD) / ORANGE, WHITE, YELLOW TIME. DD MM YY and MM DD YY wait for MOD MENU sub-pages. STAMP FORMAT row removed.
- NEW: JPEG MAX (jpeg.c; research-nr-jpeg-quality.md). ON sets every still profile's FINE first-attempt quality scale from 31 to 16 (the quantizer's floor; nothing below 16 is better) in both limits tables, just before the shot's encode; OFF restores exactly those. NORMAL, RAW and stock SUPER FINE (slot 2 trap) untouched; stock retries handle a size overflow.
- Row order now: FRAMING GUIDELINE, LIGHT LEAKS, HIGH ISO NR BELOW -4, DATE STAMP, FILM BORDERS, JPEG MAX. Saved values version 5.
- Emulator: JPEG MAX writes only the 55 FINE entries of both tables, OFF restores, nothing before the tables are built.

## HALATION (xcape8). Built 2026-11-29, NOT YET CAMERA-TESTED
- FujiMod lib/halation (aarch64: halo_core/extract/setting) vendored, drawn at the preview-resize hook after LIGHT LEAKS and before FILM BORDERS. A warm/red glow bleeding from clipped highlights; reduced-resolution extraction + lit-tile compositing, so cost follows the lit area, not the 40 MP frame.
- Row HALATION: OFF / SUBTLE / MEDIUM / STRONG / RED (each a strength+color+size preset of the setting resolver).
- Memory: the plane is uncached, so the 68 KB tables and the reduced-res workspace live in the mod's BSS (the core zero-maps the whole 0x7c000 arena; region now ends 0x48b1d4, ~200 KB margin). To bound the workspace on any aspect ratio the cell is forced to the coarsest (reduction 64, <= 128x128 cells ~= 131 KB) and the glow's pixel size is preserved through config.scale; a plane exceeding MAX_CELLS is skipped. The cubic B-spline compositing hides the coarse grid (emulator renders are smooth).
- memcpy vendored (mem.c, -fno-builtin); memset is a stock ledger symbol. mod.json libs unchanged (color); flags gained -fno-strict-aliasing -fno-builtin.
- ROW BUDGET: the flat page holds 6 rows (13 text slots, exactly full). HALATION temporarily REPLACES JPEG MAX for this build; jpeg.c stays on disk, unreferenced, to return once MOD MENU sub-pages exist. Saved values version 6.
- PERF RISK: extraction reads every other plane row uncached (~20M reads on L); expect the save to be noticeably slow. fm_halo_ticks (cntvct) is recorded; add to DIAG if needed. If a shot hangs, pull the battery and report the preset.
- Emulator: SUBTLE/MEDIUM/STRONG/RED each add a local glow (lit cells > 0), OFF is a no-op, glow concentrated at the highlight; PNGs rendered.

## HALATION speed fix (xcape9). Built 2026-11-29, NOT YET CAMERA-TESTED
- xcape8 on the camera: a shot with HALATION never saved (2+ s) — the library's extraction reads every other row of the whole uncached plane (~10M+ reads on L), the same full-frame-on-uncached wall EXPIRED FILM hit.
- Fix (halo.c extract_sparse): the highlight map is built from an 8x8 grid per cell (~1/32 of the reads) instead of the full-frame read, filling plane[0]/plane[1] with the same averages the library's x70_halo_extract writes (per-pixel chroma-weighted excess + extract table, matched exactly). Then x70_halo_mask and x70_halo_composite (lit tiles only) unchanged. Emulator glow is visually identical to the full extract.
- Composite still reads+writes the plane per lit pixel, so a frame full of highlights (bright sky) can still be slow; a lamp-in-dark scene touches few tiles. Extraction, the guaranteed cost, is now cheap.
- DIAG.TXT now logs `halo st<status> cells<n> lit<tiles> ticks<cntvct>` so the camera reports whether it ran and how long. If the generic timer does not tick, ticks is 0 but status/lit still confirm it ran.

## SUB-CATEGORIES + JPEG MAX back (output_subcat). Built 2026-11-29, NOT YET CAMERA-TESTED
- MOD MENU is now nested: MOD MENU -> FILM LOOK (Light Leaks, Halation, Film Borders, Date Stamp) / IMAGE (High ISO NR, JPEG Max) / COMPOSE (Framing Guideline). All 7 settings, JPEG MAX restored.
- ABI: a node is a page only when parent->index != index (notes). MOD MENU keeps id 191 (POWER MANAGEMENT); the sub-category pages use section 192's id, and their leaves carry 192. menu_registry_lookup resolves id 191 -> MOD MENU and id 192 -> the cursor's category (leaf -> parent); when the cursor is not ours, 191/192 return the real stock sections unchanged.
- Builder (build_card_v8): tables() builds MOD MENU -> category pages -> leaves; MOD MENU's records (SECTION, category names) stay in the card region; each category page's records are in the arena (cat_records, filled once by the mod); leaf records are leaf_records. Category ordinals 532/533/538 (unreferenced, self-consistent). Only the MOD MENU page (322) and first category ordinal are rewritten in node_by_ordinal, mirroring v1j's page + first child. Card tables 0x199d100..0x199dc70 (fits under WORDS 0x199df00).
- Runtime (menu.c): refresh is per-screen (category names on MOD MENU; item labels + current values on a category; the leaf's choices in a value list). A category is identified at runtime by its first leaf's setting (no hard-coded addresses). fm_menu_park walks the cursor out from depth 5 (leaf) on close.
- Saved values version 7 (reorder + JPEG MAX). Slots: a category screen uses labels pool_slot(0..n-1) then values pool_slot(n..); max FILM LOOK leaf = 4 + 6 = 10 < 12.
- Emulator: MOD MENU page, all three categories, every leaf, the gates, stock-section preservation, and park-out from the depth-5 leaf all pass; still/nr/stamp/borders/halation/jpeg all pass.
- RISK: the emulator does not run the full stock menu renderer; the nested page/leaf classification and navigation are only proven on-camera. Fallback: KNOWN-GOOD-xcape10.

## MIST + JPEG ULTRAFINE (output_mist). Built 2026-11-29, NOT YET CAMERA-TESTED
- MIST / MIST STRONG added to the HALATION row (FILM LOOK): neutral-tint, wide, soft diffusion bloom from highlights (the Pro-Mist / black-mist look). Reuses the camera-proven halation engine (sparse extract + lit-tile composite, same threshold as halation), so no new full-frame perf risk. HALATION row now OFF / SUBTLE / MEDIUM / STRONG / RED / MIST / MIST STRONG (7 choices). halo.c presets[4]=MIST (MEDIUM,NEUTRAL,LARGE), presets[5]=MIST STRONG (STRONG,NEUTRAL,LARGE).
- JPEG MAX renamed to JPEG ULTRAFINE (same behaviour: FINE encodes at the quantizer floor).
- Saved values version 8.
- Emulator: both mist presets add a local neutral glow; render confirms white (vs halation warm). All other checks pass.
- NOT done (and why): Film Grain + Clarity are native X-T5 features (redundant + full-frame perf risk). Noise-reduction "improve" is ambiguous (direction unclear) — left for confirmation. Recipes-to-C1-C7 is the FujiMod `recipes` mod: 12 sources + ~25 lib deps + X-T5 custom-settings storage RE; a multi-session subsystem, not attempted unattended.

## PARTY FLASH: brightness-scaled green cast (2026-12-08)
- The first fixed green offset held to the deep shadows made direct-flash shots look "like the Matrix": 75-80 % of such a frame is luma 0-16, and an offset of ~8 codes on luma ~10 clips red and blue to zero (pure green). Measured on the camera's JPEGs (Cb/Cr -5/-8 over luma 8-16 for STRONG).
- Now offset = S * luma * (1 - luma/96)^2 (S 0.14 WEAK, 0.20 STRONG): at most 1 code near black, peak 2 codes around luma 32, nothing from 96 up, luma never changed. Chosen by rendering candidates on the camera shot with the old tint removed (the old tables invert exactly); the C tables match that render exactly.
- Then a bit stronger, per the owner: WEAK S 0.234 (a touch above the previous STRONG), STRONG S 0.30 with a fade-in over lumas 0-8 so the blacks stay black. Peak Cr 3 / 4 codes around luma 32; lumas below 12 at most 2.
