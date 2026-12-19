# AirDrop port plan — x70view PR #3235 → openfugaku/xt5-mods (X-T5 4.32)

Status: plan only, nothing implemented yet.
Written: 2026-12-19

## 0. Sources and scope

| Thing | Where |
|---|---|
| Port from | `justjake/x70view` PR **#3235**, head `c51f8801ffe`, branch `airdrop-gfx` (local clone `C:\Users\Rayan\x70view`) |
| Port to | `openfugaku/xt5-mods`, `main` `3649ad9` (local clone `C:\Users\Rayan\Desktop\xt5-mods`) |
| Target firmware | **X-T5 4.32** (`firmware/xt5-432`; update `FWUP0030.DAT`, sha256 `99b8b716…85f9`) |
| Prior 4.31 work | `C:\Users\Rayan\Desktop\xcape-ad-main`, branch `airdrop-main` + uncommitted Dec-14 edits — **never worked on camera**. Use its comments as a failure catalogue, not as proof. |

Scope: make AirDrop reachable from the XMOD menu on 4.32 and complete one photo → Mac send. The
NekoDrop whole-port Linux line is optional at the end; the PR's own status (2026-12-19) says the older
BCM/OWL line (`frozen-5e2`) is still the fastest and most stable (5.8–6.1 MiB/s vs 0.4 MB/s for NekoDrop
port12; port14 built, never run).

## 1. What PR #3235 supplies (camera side)

All under `decomp/mods/airdrop-gfx/` at `c51f8801ffe`:

| File | What |
|---|---|
| `airdrop_app.c` (52,965 B) | The app. No camera addresses. Implements a `gb_payload` table (`airdrop_payload`) with `init(host, bytes, date, clock)`, `step(clock)`, `key_down/key_up`, `line(y, out, force)`. |
| `airdrop_window.h` (4,249 B) | Shared 64 KiB window contract + `struct airdrop_host` (`magic = 0x53484441 "ADHS"`). |
| `font.generated.h`, `gen_font.py` | Roboto Mono 16x32 glyphs used by the app (64 cols x 20 rows at 1024 wide). |
| `tests/host_test.c`, `build_payload.sh`, `payload.ld` | Host-side test and standalone payload build (`AIRDROP.BIN`, linked at a chosen BASE). |
| `linux/` | Linux guest sources/patches: `adsend` (Rust), `owl` patches, `memcat`/`memblk`, `nexmon286`, `neko-port`, `tcp_awdl/`, `up.sh`, `make_airdrop_folder.sh`. No built binaries are in git. |

**The PR does NOT contain the resident side.** README names GFX100RF's `doom-gfx`
(`doom_host.c`/`doom_menu.c`) as the host that supplies the services, opens the menu row and writes the
BLE advert; `doom-gfx` is not in the PR tree. xt5-mods therefore has to provide the host itself.

### App behaviour we must satisfy

- Screen: 1024x640 in upstream (`WIDTH = 1024`, `OSD_WIDTH = 1024`); X-T5 panel is 960x640 → set both
  to 960 and keep `LINE_BYTES = 4096`. `encode_line` emits 5-byte runs `{A,B,G,R,len-1}` — the same
  record shape as xt5-mods' OSD plane (`osd.h`), so presenting is a row copy.
- Modes: photo list → receiver list → send. Keys: arrows, OK = A, BACK = B, Q opens receivers from the
  marked-photo screen, Fn clears marks; BACK/Q leaves. (Confirm exact mapping in `airdrop_app.c` key
  handler before wiring.)
- `host->version >= 2` enables the Linux bring-up; with version 1 the app only lists photos.
- `init` validates `bytes >= sizeof(host)`, `magic == ADHS`, `window != NULL`; it scans photos and clears
  the window up to `AW_DATA`.

### Window contract (PR head)

- `AW_PHYS` in PR = `0xa6c20000` (GFX100RF). X-T5 must pick its own physical address; the Linux binary
  must be built/patched for the same number.
- `AW_SIZE = 0x10000` (64 KiB), `AW_DATA = 0x1000`, `AW_CHUNK_MAX = 0xf000`.
- Linux half `0x000..0x7ff`: `MAGIC`, `BEAT`, `COUNT`, `LIST_SEQ`, `STATE`, `DONE`, `BYTES`, `ACK`,
  `MSG[64]`, `UP` (0x60), `FULL` (0x64), `PRE` (0x6c), `PRE_ST` (0x7c), `DEV[12]` at 0x100.
- RTOS half `0x800..0xfff`: `MAGIC`, `SCAN`, `SEND`, `DEVICE`, `TOTAL`, `CHUNK`, `OFF`, `LEN`,
  `NAME[32]`, `STOP`, `COUNT`, `LIST` (0x880), `ENT = 20`, `MAX_SEND = 64`, `PRE` (0x848).
- Start pool: `AW_START_SIZE = 0xe0000` right after the window, used only before `up.sh` writes.

### Host services (`struct airdrop_host`, version 2)

`window`, `dir_open/dir_read/dir_close`, `file_open/file_read/file_close`, `flush(from,to)`,
`ble(apple)`, `shell(cmd,out,cap)`, `linux_start()`, `wifi_power()`, `ble_ready()`.
`dir_read` returns raw entry: name at +0, u64 size at +0x30, attr byte at +0x40 (0x10 = directory).
`shell` must run one command up to 0x7ff bytes in camera Linux and copy back up to `cap` bytes of output.

### Card folder the app copies to `/tmp/ad`

Required 11 (`UP_FILE_REQUIRED`): `MC`, `TUN.KO`, `NEX.BIN`, `RPI.CLM`, `OWL`, `ADSEND`, `CERT.PEM`,
`KEY.PEM`, `MB`, `TCPAWDL.KO`, `UP.SH` (upstream `linux/README.md` table omits `TCPAWDL.KO`; trust the
app's `up_files[]`). Optional: `NEKOSVC`, `RADIO`, `APPLEID\CERT.DER`, `APPLEID\KEY.DER`,
`APPLEID\RECORD.CMS`. `CHIP.BIN` head `NEKOSVC <bytes>` is read back into `/tmp/ad/svc.json` if present.

## 2. Gap against xt5-mods

`grep -ri airdrop xt5-mods` = 0 hits. xt5-mods is a fork of Xcape with a rewritten 5-tab XMOD menu
(`xcape.c`, `items.c`); its hooks are: input (`fm_input_hook`), OSD plane conversion
(`fm_osd_install` → `fm_osd_draw` → `fm_xcape_draw`), menu nodes/rows, still-save, movie words.
Build: `XCAPE_TARGET=xt5-432 bash tools/build.sh STOCK_DIR OUT`; runs its Unicorn emulator on every build.

Needed additions:

- New sources: `airdrop_app.c`, `airdrop_window.h`, `font.generated.h`, `airdrop.c`, `airdrop.h`; register
  them in `mod/xt5-setup-category/mod.json`.
- xcape.c: an AirDrop entry in XMOD + key routing while active.
- framing.c/osd.c: full-plane takeover when AirDrop is active (or a new `AIRDROP` tab page), present
  path, repaint gate.
- firmware/xt5-432/fm_target.h (+ 431 if the sources become shared): every non-ledger address below.
- builder/emu_mod_menu.py + emu_ports.py: stubs for the host callbacks + an AirDrop check.
- tools/build.sh / card assembly: bundle `FUJIMOD/AIRDROP/*` and keep them out of git (binaries).

## 3. Address map — what is known, what must be re-found on 4.32

`firmware/xt5-432/symbols.tsv` has 407 mapped symbols; sections 0–2 are byte-identical to 4.31, section 4
shifts locally (+0x8..+0x198). **Do not copy prior 4.31 constants without the check below.**

| Role | 4.31 address | 4.32 status |
|---|---|---|
| fs_dir_open / read / close | 0x011225b0 / 0x01122630 / 0x01122728 | In 432 ledger, unchanged |
| fs_file_open / read / close | 0x01122a60 / 0x01122b70 / 0x01122bd8 | In 432 ledger, unchanged |
| FM_MAPPER_ADDR | 0x014c9a18 | 0x014c9a20 in 432 header (confirmed) |
| FM_DCACHE_CLEAN_ADDR | 0x014c9780 | 0x014c9788 in 432 header (confirmed) |
| FM_MALLOC_ADDR | 0x015e1c58 | 0x015e1c60 in 432 header (confirmed) |
| fuji_native_sleep | 0x014c6318 | 0x014c6320 in 432 ledger (confirmed) |
| FM_GUI_PAUSED / BUSY / PENDING | 0x025b0e3c / 40 / 54 | In 432 header (confirmed) |
| FM_GUI_FLUSH_ADDR / FNV | 0x0524f0a4 / 0x2b13… | 0x0524f0a4 / 0x0fd2ba86… in 432 header |
| FM_GUI_PRESENT_ADDR (`sub_1479554`) | 0x01479554 | Section 1 identical → same; verify word hash |
| FM_KERNEL_GET_TICK_ADDR | 0x014c66a8 | Candidate 0x014c66b0 (+8); not in ledger |
| kernel task create | 0x014c5df4 | Candidate 0x014c5dfc (+8); not in ledger |
| task event post (`0x10000000` on group 0xae) | 0x014c6898 | Candidate 0x014c68a0 (+8); not in ledger |
| cross-core cache request | 0x014c96a4 | Candidate 0x014c96ac (+8); not in ledger |
| task stack pool | 0x023a94c8 | Data word; not in ledger, not known to shift |
| Linux wake helper (`linux_start`) | 0x02df3750 | Not in ledger (`linux_load_wait_task_entry` moved 0x02df371c→0x02df37cc, +0xb0) |
| shell command (channel, buf, len) | 0x02e2db6c | Not in ledger; find by signature/xrefs |
| rpmsg send core | 0x02e2d63c | Not in ledger |
| rpmsg bridge state word (`BRIDGE_READY`) | 0x03a800f0 | Not in ledger; lazily loaded page, map before read |
| BLE advert len/data ptrs | 0 / 0 (never pinned!) | Calibration task; 0 disables Apple advert |
| wifi_power | no-op (never pinned!) | Calibration task |

For every "candidate": derive by masked instruction signature (`tools/xp5_port_sigs.py`) or cross-body
diff against 4.32 stock ffboot, record the hash of the matched bytes, and add a `tools/test_airdrop_addrs.py`
that re-derives each address/stock word from `STOCK_DIR/ffboot.bin` (same discipline as
`test_og_words.py`). The build must fail if any check disagrees.

## 4. Work packages (each ends with a verifiable gate)

### WP0 — baseline 4.32 build
- Prerequisite currently missing on disk: 4.32 **stock** `ffboot.bin` + `marble_init.bin` (only 4.31
  pairs were found). Obtain/extract the pair, put it in `C:\Users\Rayan\Desktop\xt5-mods-stock-432\`
  (outside the repo; no `FWUP*.DAT` inside).
- Gate: `XCAPE_TARGET=xt5-432 XCAPE_LEAN=1 bash tools/build.sh ../xt5-mods-stock-432 build/base432`
  completes and the emulator check passes; record the three output hashes.

### WP1 — app + contract into xt5-mods (no RTOS hooks yet)
- Copy PR-head `airdrop_app.c`, `airdrop_window.h`, `font.generated.h` (keep `gen_font.py` beside the
  source) and adapt: `WIDTH = 960`, `OSD_WIDTH = 960`; keep static asserts passing.
- Add `airdrop.c`/`airdrop.h` (x-T5 host, see WP3/WP5). Decide embed in `XCAPE.BIN` (as xt5-mods
  builds one mod image) vs separate `AIRDROP.BIN`: start embedded; if compiler flags (`-Os`,
  `-mgeneral-regs-only`, `-fno-builtin`) change app behaviour/size, give the app its own `file_flags`
  or compile as a separate payload linked into the image.
- Gate: host-side test (adapt `airdrop-gfx/tests/host_test.c` or an xt5-mods host test) runs
  `init → scan_photos → key → step → line` against a fake host, confirms 960x640 lines, run lengths,
  multi-photo marking and the window words. No camera.

### WP2 — pin 4.32 addresses
- Resolve the 8 non-ledger roles in §3; write them into `firmware/xt5-432/fm_target.h` with the 4.31
  value + match method in the comment; target-gate anything not true on 4.31.
- Add `tools/test_airdrop_addrs.py` (re-derive signatures/words from stock 4.32 ffboot).
- Gate: script passes; every address has evidence (instruction word match, caller, or string reference).

### WP3 — memory + worker task (the part prior work fought)
- Pick and verify the shared-window placement on 4.32: prior candidate is the hole above section 5
  (`0x037a6000` reload end): screen `0x03800000` (3 MiB), shadow `0x03b00000` (3 MiB), window
  `0x03e00000` (64 KiB + `0xe0000` start pool). Verify pages are free/writable on 4.32, do not overlap
  xt5-mods' arena (`0x400000..0x4bc000`) or loader caves, and are visible to Linux via `/dev/mem`.
- Runtime rules learned (treat as hypotheses to verify):
  - map **per 4 KiB page** (mapper rejects big ranges), flags 3 then 7; on every task that touches the
    window, then `dsb ishst; tlbi vmalle1is; dsb ish; isb` — mappings made on one task did not carry
    to another.
  - do not call the stock whole-D clean from the worker (cross-core request never returns there); use
    per-line `dc civac` + `dsb sy`.
  - no card I/O on the display or input task; all FS on a worker task.
  - worker task: create once from the display hook (`fm_osd_install`), not input; id from the free
    gap `0xB0..0xDF` of the kernel pool (`0x023a94c8`, 16 B/id, stack word at +8, state at +0x10),
    64 KiB stack, priority 10; `0xE8..0x105` is the dynamic region, `0xA4..0xAC` file/record pipeline,
    `0x62` taken.
- Gate: emulator covers create/map/task; camera marker shows task alive and window writes visible from
  the display task (no freeze over 60 s).

### WP4 — XMOD UI integration
- `items.c`/`xcape.c`: add an `AIRDROP` entry. Prefer a dedicated tab/page (like `TAB_RECIPE`) or a
  single action row; mind `SETUP_CATEGORY_ITEMS == 20` asserts and `MAX_ITEMS` in builder.
- Drawing: when AirDrop active, `fm_osd_draw` takes the full plane (960x640, line offset/size verified
  against the real plane) and copies each app line into the OSD plane's 5-byte records (`lengths[y]`);
  restore normal XMOD/live view on close.
- Input while active: arrows → app up/down/left/right, MENU/OK → A, DISP/BACK → B, Q → app Q; keep awake;
  BACK/Q or dial push exits. Because XMOD currently closes whenever `*UI_MODE != UI_REC`, start with
  opening from XMOD on the shooting screen; playback entry is a later option (needs the present-args
  capture + `FM_GUI_PRESENT_ADDR` path, only if 4.32 hash verifies).
- Repaint: reuse `fm_osd_repaint`; if used in playback, capture `(plane, arg)` in `fm_osd_install` and
  call present when no flip is in flight; bypass REC/PAUSED only while AirDrop is active. Make any GUI
  flush hash check non-sticky (section 6 loads late; a pre-load mismatch must not latch the path off).
- Gate: emulator draws the app screen into the plane (PNG), key routing reaches the app, close returns
  to live view.

### WP5 — host services (Linux bridge) + calibration
- `airdrop.c`: implement `shell` (bridge ready word, channel 0, 0x800 buffer, reply copy),
  `linux_start` (wake helper; poll bridge; ~20 s), `wifi_power`, `ble_ready`, `ble`.
- Keep all calls off the display/input tasks (the worker calls them while the app's `step` runs).
- Time-outs on shell/linux_start; if the bridge never comes up, app stays on the photo list rather than
  hanging.
- BLE: X-T5 advert buffer/len unknown; `ble_ready` returns true; on the first send attempt, if the Mac
  does not wake to an Apple advert, calibrate the adv length/data pointers (find the stock advert copy
  site via XMOD's BLE stack) and fill in `AD_BLE_LEN_PTR` / `AD_BLE_DATA_PTR`. Linux mDNS discovery can
  work without the BLE wake; do not block WP6 on it.
- Gate: camera shell round-trip (`echo ok`), then `/tmp/ad` files exist and `up.sh` status readable.

### WP6 — Linux bundle for X-T5 (PR's older/fast line first)
- Files (11 required + optional): as §1. Build per `airdrop-gfx/linux/README.md` and the matching
  branch sources:
  - `ADSEND`: NekoDrop `58f4d4c` Rust crates + `nekodrop-5d9b.patch` + `adsend-glue`, aarch64-musl,
    **window address patched to the RTOS AW_PHYS**.
  - `OWL`: `owl/README.md` (NekoDrop-patched OWL + glue), zig aarch64-musl static.
  - `TUN.KO`: Linux 4.9.92 `drivers/net/tun.c`, module; the camera's `struct device` is 8 bytes larger —
    pad it and check `sysfs_groups` 0x700 / `sysfs_rx_queue_group` 0x720 / `rtnl_link_ops` 0x728.
  - `TCPAWDL.KO`: `linux/tcp_awdl/` (in PR tree); build for 4.9.92.
  - `NEX.BIN`: start with the older proven public line — Kali `firmware-nexmon` 0.2 (Cypress 43455,
    7.45.206) as used by the 4.31 X-T5 bundle; the 7.45.286 patched image of the NekoDrop line is not
    published.
  - `RPI.CLM`, `CERT.PEM`, `KEY.PEM` (self-signed P-256), `MC`, `MB`, `UP.SH` (from PR, with AW_PHYS and
    X-T5 paths; check it does not assume GFX-specific addresses).
- Put the set in `FUJIMOD/AIRDROP/` on the built card (add to build script; `.gitignore` already ignores
  binaries). Card layout: `ffboot.bin`, `marble_init.bin`, `FUJIMOD/XCAPE.BIN`, `FUJIMOD/RECIPES…`,
  `FUJIMOD/AIRDROP/*`.
- Gate: static checks (all 11 present, sizes, `strings adsend | grep` window address, tun.ko vermagic
  `4.9.92 SMP preempt mod_unload aarch64`); on camera: Linux boots, files copy, `UP.SH` reaches its
  "receiver service" line.

### WP7 — camera verification ladder (one new fact per boot; card markers from the worker)
1. XMOD opens, AIRDROP entry appears, screen enters and exits cleanly (no freeze ≥ 60 s).
2. Photo list shows DCIM JPGs; scroll/mark works; line presentation has no tearing/grain.
3. Worker task stable; no card writes from input/display; kill switch `NOAD.TXT` honoured.
4. Linux start → bridge ready → files in `/tmp/ad` → `UP.SH` status; return to list fails gracefully on
   timeout.
5. Receiver list populated from Linux (`/Discover`), Mac visible; BLE advert check if not.
6. Send one JPG: status → accepted → file appears in Mac Downloads.
7. Multi-select + pre-copy (`AW_R_PRE`) send; several files arrive as one AirDrop.
8. Optional: NekoDrop whole-port bundle and speed comparison (expect ~0.4 MB/s until port14+).

Logging: one small card log written by the worker (never on the frame path): AIRDROP.LOG / ADBOOT.TXT;
keep `AIRDROP_STAGE` in RAM that a debug tool can read. Recovery: pull card = stock camera; battery out
if needed.

### WP8 — release
- `docs/MODS.md`/README update; emulator + all tests green; build card with recipes + AIRDROP folder;
  verify hashes; copy to SD card only when the user says.
- Do not regress the 4.31 target: gate any shared-code edit under `FM_TARGET_XT5_432` (or provide both
  targets' headers) and prove with per-target build/hash diff.

## 5. Risks / fallbacks

| Risk | Fallback |
|---|---|
| No 4.32 stock ffboot/marble pair on disk (blocks WP0) | Extract from `FWUP0030.DAT` (sha matches `firmware/xt5-432/target.json`) or produce with FujiMod SD startup for 4.32; keep outside repo |
| 4.32 shift not +8 for a role | Pattern search in 4.32 stock, confirm 3+ independent anchors (callers/strings/constants); fail-closed check in build |
| Window page not writable/free in the chosen hole | Test candidate regions with write/read pattern from the worker; choose another free region reachable by Linux `/dev/mem`; keep address in one macro shared with Linux build (-D) |
| A task mapping not visible on another core | Re-map on every task + `tlbi vmalle1is`; verify with marker from both tasks |
| App build flags change behaviour | Give app its own `file_flags` (upstream `-O2 -ffixed-x18 -fno-builtin -fno-pic`) or separate payload/segment |
| BLE advert / wifi_power unknown | Ship first with Linux path; BLE advert calibration as a separate test; wifi_power can be no-op if bcmdhd probes fine |
| Prior work never worked | Treat every prior address/behaviour (screen/shadow/window base, task id/stack, present addr, host.version) as unverified; WP2/WP3 evidence gates are mandatory |
| PR head Linux `NEX.BIN` unavailable (7.45.286 patches not published) | Use the older public 7.45.206 nexmon image with the old BCM/OWL line; NekoDrop line optional until its chip image is reproducible |

## 6. Definition of done

- [ ] 4.32 xt5-mods build passes with AirDrop sources + addresses verified by `tools/test_airdrop_addrs.py`.
- [ ] Emulator passes AirDrop screen/key/line checks; host test passes.
- [ ] Camera: XMOD → AirDrop → photo list → receiver list → one JPG lands on a Mac; no freezes; 60 s idle
      stable; NOAD.TXT and card-pull recoveries work.
- [ ] 4.31 build unchanged (byte-identical, gated).
- [ ] Release card (4.32, with recipes) includes `FUJIMOD/AIRDROP/` and all 11 required files.
