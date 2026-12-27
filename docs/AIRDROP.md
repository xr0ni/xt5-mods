# AirDrop port (x70view PR #3235 → XMOD, X-T5 4.32)

Implemented on top of `openfugaku/xt5-mods` (`main` at the time of the port) for **X-T5 4.32**.
The AirDrop app is upstream PR #3235 (`justjake/x70view`, head `c51f8801ffe`, `decomp/mods/airdrop-gfx/`):
- `mod/xt5-setup-category/airdrop_app.c` — PR-head app adapted to the X-T5: **960×640** panel
  (`WIDTH = OSD_WIDTH = 960`), framebuffer at `AW_FB_PHYS`, change shadow at `AW_SHADOW_PHYS`,
  payload table `airdrop_payload` (magic `ADGB`).
- `mod/xt5-setup-category/airdrop_window.h` — PR-head window contract with X-T5 placement below.
- `mod/xt5-setup-category/font.generated.h` — the app's 16×32 font (from the PR).
- `mod/xt5-setup-category/airdrop.c` / `airdrop.h` — the X-T5 host (the PR relies on GFX100RF's
  doom-gfx resident side; xt5-mods provides its own host with the same `airdrop_host` services).

## Wiring into XMOD

- XMOD has a 6th tab **AIRDROP** (`xcape.c`; tab width 160 so six fit in 960 px). Its one row
  `OPEN AIRDROP` calls `fm_airdrop_open()`.
- While open, `fm_osd_draw` (`framing.c`) gives the plane to `fm_airdrop_draw()`: the display hook
  only copies 640 rows of already-encoded 5-byte runs from `AW_SHADOW_PHYS` into the 960-px OSD plane.
- The app runs on its own worker task: `fm_airdrop_boot()` (called once from `fm_osd_install`,
  display task) creates a kernel task (task-create `0x014c5dfc`, id from the free `0xB0..0xDF`
  pool band, priority 10, 64 KiB stack). The worker owns `airdrop_payload.init/step/line`, file and
  dir access and all Linux shell calls; the input task only maps/signals/forwards keys.
- Keys while open: arrows, OK/MENU → A, BACK → B, dial push → SELECT (clear marks), Q → START
  (receivers/send), half-shutter / Record → close back to the AIRDROP tab.
- Input/display never do card I/O for AirDrop. `NOAD` style kill switch is not needed: closing or
  leaving XMOD just stops the worker; pulling the card returns stock.

## X-T5 4.32 platform addresses (`firmware/xt5-432/fm_target.h`)

All 4.32 values were derived by masked instruction matching (PLT/ADRP/PC-relative immediates
masked) of the 4.31 function against the 4.32 stock `ffboot.bin`:

| Role | 4.31 | 4.32 | Delta |
|---|---|---|---|
| task create | `0x014c5df4` | `0x014c5dfc` | +8 |
| sleep (`fuji_native_sleep`) | `0x014c6318` | `0x014c6320` | +8 |
| kernel tick getter | `0x014c66a8` | `0x014c66b0` | +8 |
| task event post | `0x014c6898` | `0x014c68a0` | +8 |
| Linux wake helper | `0x02df3750` | `0x02df3800` | +0xb0 |
| `SYSTEM` shell request (rpmsg id 0x75) | `0x02e23cf8` | `0x02e23dc8` | +0xd0 |
| lock `0x96` / unlock (shell wrapper) | `0x014c6b34` / `0x014c6b94` | `0x014c6b3c` / `0x014c6b9c` | +8 |
| RPMsg endpoint pointer (`u64`) | `0x03a7e100` | `0x03a7e100` | 0 |
| isgc layer word (`u32`) | `0x03a7f8b0` | `0x03a7f8b0` | 0 |
| task stack pool | `0x023a94c8` | `0x023a94c8` | 0 |

`fs_dir_open/read/close` (`0x011225b0/630/728`), `fs_file_*` (`0x01122a60/2b70/2bd8`), mapper
(`0x14c9a20`), D-cache clean (`0x14c9788`), malloc (`0x15e1c60`) are already in the 4.32 ledger/header.
The host calls the stock `SYSTEM` request directly (`0x02e23dc8(timeout, cmd, results)`, under
lock `0x96`, as the late-loaded stock wrapper `0x57c20e8` does). It waits until the guest has
announced itself by setting the RPMsg endpoint pointer (`0x03a7e100 != 0`) or the isgc word
(`0x03a7f8b0 != 0`); `SYSTEM` itself sleeps forever until the endpoint is set, so the host returns
"not up" without calling while the endpoint is zero. (The earlier host called `0x02e2dc3c`, a
different channel helper that reads `0x03a800f0` — never 1 — so `echo up` never succeeded.)

## Memory map (X-T5 RTOS; amp_shared at 0x5fe00000 was not writable from this RTOS)

- screen `0x24000000` (3 MiB), shadow `0x24300000` (3 MiB), shared window `0x24600000` (64 KiB) +
  start pool to `0x246e0000` (watcher blob at `0x24630000`). This is free DRAM inside
  `0x20000000..0x25c44000` (the range an X-T5 card loader wrote harmlessly), below the movie
  display buffers at `0x2c638000`.
- Do NOT use the old `0x03800000..0x03f00000` range: it is APP_B BSS (`0x037a6000..0x04e70000`)
  holding live-view/still working data (still JPEG source `0x038ab288`, request `0x03d985c0`,
  LUT buffers `0x04ba5e08`, ...). Overwriting it froze live view after leaving AirDrop.
- Every task maps the buffers with the kernel mapper in 1 MiB chunks (the mapper cleans a 4 MiB
  page-table arena + global TLBI per call) and issues `dsb ishst; tlbi vmalle1is; dsb ish; isb`.
  Cache flush is per 64 B `dc civac` + `dsb sy`.
- The BLE advert block (`0x021e8000`) is in normal main RAM and accessed directly (mapper calls on
  it fail and left the worker stuck before ready).

## Linux bundle (`airdrop/`, copied to `FUJIMOD/AIRDROP/` by `tools/build.sh`)

11 required files for `airdrop_app.c`'s `up_files[]`:

| File | Source |
|---|---|
| `MC` | `linux/memcat` (clang -c + mkelf.py), 357 B |
| `MB` | `linux/memblob` via `zig cc -target aarch64-linux-musl -static -Os`, 5,760 B |
| `TUN.KO` | Linux 4.9.92 `drivers/net/tun.c`, `CONFIG_TUN=m`, `struct device` padded +8 (sysfs_groups 0x700 / sysfs_rx_queue_group 0x720 / rtnl_link_ops 0x728), stripped |
| `TCPAWDL.KO` | PR `linux/tcp_awdl/tcp_awdl.c`, built against the same 4.9.92 tree |
| `NEX.BIN` | nexmon 7.45.206 (seemoo-lab/nexmon `fe7c748`, 43455c0) rebuilt with the `wl_send_hook` list-walk fix (stops the trap type 4 at `0x1aabb0`) and radiotap raw VHT/HT rate mapping in `inject_frame`; 624,943 B |
| `RPI.CLM` | Cypress 43455 CLM (7,163 B) |
| `OWL` | jedbillyb/owl + PR `owl-airdrop.patch` (static aarch64), 2,847,152 B |
| `ADSEND` | PR `adsend-glue` built with NekoDrop 58f4d4c + `nekodrop-5d9b.patch` for `aarch64-unknown-linux-musl`, `PHYS = 0x24600000` (window), default name `X-T5`, 4,907,584 B |
| `CERT.PEM`, `KEY.PEM` | self-signed P-256 pair |
| `UP.SH` | the OWL-line `up.sh` with the X-T5 window/blob addresses (`0x24600000` / `0x24630000`), `wl srl/lrl 1`, 149/40 VHT40 MCS7 (`OWL_RATE_RAW=0x97`) and 250 us unicast gap |

**This Linux side has NOT been exercised on an X-T5 camera yet** — it was built for the 4.31 port's
hardware setup and address-patched for this window. The RTOS app/host/menu path and the frame/input
behaviour are verified in the emulator (`airdrop ok: ...`).

## Receiver support

- **Mac / iPhone**: stock Apple AirDrop, no changes needed.
- **Android (Quick Share)**: works after small tweaks — Samsung Galaxy S25 (One UI 9.0) tested.
  In the EU set `UP.SH` to channel 44 with `ccode=DE` (AWDL social channel by region), use the
  `ADSEND` build with the receiver TLS-leaf pin relaxed (Quick Share presents a new leaf on the
  send connection), and generate `FUJIMOD/PHOTOS.IDX` for the card. Full findings and build steps:
  [AIRDROP_QUICKSHARE_2026-12-23.md](AIRDROP_QUICKSHARE_2026-12-23.md).

## Verification

```
XCAPE_TARGET=xt5-432 XCAPE_LEAN=1 bash tools/build.sh ../xt5-mods-stock-432 build/air432
```
runs the Unicorn suite; `airdrop_check` (`builder/emu_mod_menu.py`) stubs mapper/task create/sleep/tick/
fs_dir only and runs the app's real `init`/`scan_photos`/`step`/`encode_line` and `airdrop.c`'s
`fm_airdrop_*` path: worker creation (cfg id in 0xB0..0xDF, priority 10, 64 KiB stack), DCIM scan
finding 2 synthetic photos, 640 rows presented as full-width 960-px 5-byte run lists, Q→START→DEVICES
using the real input hook, and closing with half-shutter/Record. Both `xt5-431` and `xt5-432` builds pass.
