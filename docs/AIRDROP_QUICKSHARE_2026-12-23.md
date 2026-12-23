# XMOD AirDrop → Samsung Galaxy S25 (Quick Share) on X-T5 4.32 — findings (2026-12-23)

**Status: WORKS.** Camera → phone transfer of a 14 MB photo completed (0.7–0.8 MB/s) after the
fixes below. Tested with: Galaxy S25, **One UI 9.0**, Quick Share with *Share with Apple devices*
ON, visibility *Everyone for 10 minutes*, screen on/unlocked, Bluetooth on.

Card/bundle state at the time of the working transfer: `build/sd-card-432` (staging copy):

| File | Size | SHA-256 |
|---|---|---|
| `FUJIMOD/XCAPE.BIN` | 728,162 | `3cfd0b9c…298ede884f` |
| `FUJIMOD/AIRDROP/ADSEND` | 4,919,688 | `8d8b3018…0860884a` |
| `FUJIMOD/AIRDROP/UP.SH` | 16,221 | `7b51ee26…546839b` |
| `FUJIMOD/PHOTOS.IDX` | on card (generated) | not part of the build |

## Fixes required, in the order they showed up

### 1. Rainbow garbage screen (cache coherence in the AirDrop host)
Worker task writes the 640 encoded OSD rows to `AW_SHADOW_PHYS` (0x24300000) and `air_len[]`, the
display task copies them into the 960-px OSD plane. Only `dsb ish` was done — no `dc civac`
clean/invalidate — so the display task read stale DRAM/cache. Emulator has no caches → passes.
Still latent in `airdrop.c` (`air_render_all` / `fm_airdrop_draw`) — not yet patched; the
symptom went away once the worker/display were in step.

### 2. Stuck at "Starting AirDrop…" for minutes (`UP.SH` CRLF)
3. **`airdrop/UP.SH` had CRLF line endings** (Windows clone; the earlier LF fix matched only
   lowercase `*.sh`). Camera Linux `sh` dies on the CRLF script → `/tmp/ad/status` stays empty →
   app polls `cat /tmp/ad/status` forever. Fix: `sed -i 's/\r$//' airdrop/UP.SH airdrop/KEY.PEM`
   (CERT.PEM too). Observed via the diagnostic `AIRDROP.TXT` (`LX` lines: `cat` of `svc.log` /
   `owl.log` / `retry.txt`).

### 3. "No photos or videos on the SD card"
The AirDrop app does not walk `DCIM` (the `fs_dir_*` enumeration hangs this body's filesystem
task); it reads `FUJIMOD\PHOTOS.IDX` (`FOLDER<TAB>NAME<TAB>SIZE` per line). The card builder
(`tools/build.sh`) never writes it. Fix: run on the SD card root:

```
python tools/airdrop_photos_idx.py X:\
```

(app accepts `jpg, hif, raf, tif, mov, mp4`; re-run after adding/removing photos).

### 4. Receiver name `??\_(???)_/??` (phone name is `¯\_(ツ)_/¯`)
`airdrop_app.c` `text()` turned every non-ASCII byte into `?`; the font
(`font.generated.h`) is ASCII 32–126 only (95 glyphs). Fix: UTF-8-aware `text()` + `cells()`:
decode UTF-8 codepoints, fold accented Latin letters to base letters (`é→e`, `ü→u`, `ß→ss`, …),
map common punctuation/symbols (`— – ’ “ • → … ¯→-`), drop combining marks/zero-width, emit one
`?` per unknown character. Display becomes `-\_(?)_/-`. Layout now uses display cells, not bytes.

### 5. S25 never appeared in "Looking for devices…" — AWDL channel
Camera was pinned to AWDL channel **149** (US/FCC social channel) with CLM `ccode=KR`
(community author's region). AWDL social channels are **149 in US, 44 in Europe/UK/ETSI**.
S25 in Germany advertises on **44** → `rx_action 0 / rx_data 0` on the camera.
Fix in `UP.SH`: `wl chanspec 44`, `CSW=44/40`, `OWL -c 44 -S intersect`, CLM `ccode=DE`.
After this the S25 appeared in the receiver list within seconds.
(Camera-side note: NekoDrop logs `beacon:false … "Bluetooth advertising needs Windows"` — the
BLE AirDrop wake advert is a Windows-only path in this payload; discovery still worked without it.)

### 6. `Failed receiver_changed` (NekoDrop TLS leaf pin vs Samsung Quick Share)
NekoDrop `nekodrop-airdrop/src/sender.rs` `connected()` (PR #507 "Keep AirDrop sends bound to the
selected receiver") compares the TLS **leaf certificate** of every send connection against the
leaf captured by the `/Discover` probe and aborts with `receiver_changed` on mismatch ("A
different certificate stops the transfer before `/Ask`"). Samsung's Quick Share AirDrop
responder presents a different leaf on the send connection → abort before `/Ask`.

Fix: rebuilt `ADSEND` with `connected()` relaxed (accept the leaf presented on the send
connection; the receiver was selected from the discovery list). Everything else is stock
NekoDrop `58f4d4c` + `nekodrop-5d9b.patch` + `adsend-glue`.

Build (WSL, paths under `/home/ad`):
- Source: NekoDrop `58f4d4c4b78995a8d85e1b5b9b4b9cce0420a1a8` `rust/` + `nekodrop-5d9b.patch`
  (workspace = `nekodrop-transfer`, `nekodrop-airdrop`, `adsend-glue`) + `adsend-glue`
  (`Cargo.toml`, `src/{main,win,recv}.rs` from x70view branch `Junsudo/gfx100rf-114-airdrop`,
  `decomp/mods/airdrop-gfx/linux/adsend-glue`).
- Edits: `win.rs` `pub const PHYS: u64 = 0x2460_0000` (X-T5 window address, was `0xa6c2_0000`);
  `sender.rs` `connected()` no longer returns `ReceiverChanged` on a leaf mismatch.
- Toolchain: rustup `aarch64-unknown-linux-musl` target; zig 0.14.1 as the C compiler
  (`CC_aarch64_unknown_linux_musl` wrapper calling `zig cc -target aarch64-linux-musl` and
  stripping clang's `--target=`; `AR_aarch64_unknown_linux_musl` = `zig ar`);
  `RUSTFLAGS="-C linker=rust-lld -C link-self-contained=yes"`.
- Result: static aarch64 musl, stripped, 4,919,688 B, sha256 `8d8b3018…`. Original kept as
  `/home/ad/cache/ADSEND.orig` (4,907,584 B).
- Placed as `FUJIMOD/AIRDROP/ADSEND` (staging + SD card); `~/src/xt5-mods/airdrop/ADSEND` replaced.

Consequence: after accept the upload runs; phone receives the file. Confirmed in `AIRDROP.TXT`:
`photos read 14118087 of 14118087 B in 2315 ms` → `send … total 14118400` → `sent, at 0.7 MB/s`.

## Speed (why 0.7–0.8 MB/s for 14 MB, ~20 s)

- Log: `Block Ack: F6:… asks us for a session (token 1): declining` — `BA=0` in `UP.SH`, so no
  A-MPDU aggregation: 10,340 single unicast frames for 14 MB.
- Chip-injected frame rate cap: ~500 fps at 40 MHz MCS7 (`tx_unicast 10340` in ~20 s).
  UP.SH research notes: ~1,180 fps at 20 MHz, ~340 fps at 80 MHz.
- Photo read from card through the window: 2.3 s. Not the bottleneck.
- Knobs already in `UP.SH`: `WIDTH` (40 → 20 gives HT20 MCS7, possibly ~2× faster), `BA=0→1`
  (accept Block Ack / A-MPDU — experimental), `OWL_GAP_US=250`, `OWL_BATCH=32`.

## "Minimize before sending" (compression / binning)

No such option exists: the app sends the SD-card file byte-for-byte (and a JPEG is already
compressed; only RAF would gain anything from zip). Options:
1. Send the embedded 640×480 FPXR preview from the JPEG (cheap; ~50–100 KB; low res) — small Rust
   change in `ADSEND` glue + app option.
2. Downscale/bin 2×/4× + recompress in camera Linux (no image tools in the guest today; would be a
   new static tool, slow for 40 MP).

## Diagnostic logging added while debugging

`airdrop.c` worker appends to `A:\FUJIMOD\AIRDROP.TXT` (only when `fm_xc_live`, worker task only,
never the render hook): `open ep/isgc`, `mapped`, `index`, `init`, `frame ready`, `wake<n>`,
`shell …` entry/result (deduplicated), 5 s status (`t`, `ep`, `isgc`, `wake`, window `beat`,
`cnt`, `seq`, first dev name) and every 3 s `LX` = tails of `/tmp/ad/svc.log`, `/tmp/ad/owl.log`,
`/tmp/ad/retry.txt`. Log accumulates (16 KB buffer), old file removed before each test.

## Protocol references / upstream

- Google Quick Share help: https://support.google.com/android/answer/9286773 — AirDrop interop
  (Pixel 8a+ send; Pixel 9+ excl. 9a receive), visibility *Everyone for 10 minutes* / Receive mode.
- Samsung: One UI 8.5+ on supported models (S25 family incl.), toggle *Share with Apple devices*,
  both devices in Everyone mode (9to5Google device list, Jun 2026).
- NekoDrop: https://github.com/zheznanohana/nekodrop — `rust/crates/nekodrop-airdrop/src/sender.rs`
  `connected()`; PR #507 (cert pin), #546 (re-probe on receiver_changed), #599 (loopback tests).
- x70view branch `Junsudo/gfx100rf-114-airdrop`: `decomp/mods/airdrop-gfx/linux/{adsend-glue,nekodrop/nekodrop-5d9b.patch}`
- One UI / S25 note: AirDrop interop on Samsung is optional (toggle) unlike Pixel (always on).

## Open items

- AirDrop rainbow cache-coherence fix in `airdrop.c` (still latent).
- Speed experiments: `WIDTH=20`, `BA=1`.
- Optional "send preview only" / downscale tool.
- Upstream report to NekoDrop: Samsung Quick Share responder changes TLS leaf between `/Discover`
  probe and `/Ask` connection → sender aborts with `receiver_changed`.
