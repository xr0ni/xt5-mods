# X-T5 4.31: where to modify a still's developed plane before the JPEG encode

Static analysis only (IDA session on `xt5-431.elf`, llvm-mc on `ffboot.bin` and the
decoded stream `xt5_stream_00f20274.bin`). Nothing was run on a camera.
Tags: **VERIFIED** = read from instruction bytes / decompiled code at the cited address;
**INFERRED** = interpretation that fits the code but is not proven.

## 1. Pipeline map (still record, "recbf" = record back frame)

| What | Address | Evidence |
|---|---|---|
| recb task body (message loop) | `0x2d8c9f0` | VERIFIED; created by `0x2d77734` (`sub_14C5DF4`, entry `0x2d8c9f0`, field 10240 = stack size INFERRED) for task ids 5..20 from table `0x3326b48` (names `recbcpu`, `recbppfp`, `recbiifp`, `recbkb`, `recbrecc`, `recbresz`, `recbjpeg`, `recblsraw`, `recbmedia`, `recbtpsp`, `recbpr`, `recbmix`, `recbmap`, `recbblm`, `recbrszl2`, `recbdsp` at `0x3142920..`) |
| step sequencer | `0x2d8ba4c` | VERIFIED; runs a step list chosen by mode from table `0x3330ba0` (16-byte rows `{mode, 0, list*}`, list ends with 150) and dispatches each step id in a switch |
| step 0x26: build preview + thumbnail planes from the main plane | `0x2d81e2c` (called at `0x2d8bf7c`) | VERIFIED (see §3) |
| step 0x30: `recbfCreateExifHead` | `0x2d8335c` | VERIFIED (string ref `0x33304e8`) |
| steps 0x29..0x2F: `recbfCompress` (component, image) | `0x2d82b6c` | VERIFIED: 0x2B=(0,0) 0x2C=(1,0) 0x2F=(2,0) 0x29=(0,1) 0x2A=(0,2) 0x2D=(1,1) 0x2E=(1,2) |
| JPEG compress of one component | `0x2d14a38` | VERIFIED; only caller is the BL at `0x2d83314` |
| JPEG request init (stream code) | `0x569a308` | VERIFIED BL target from `0x2d14d34` |
| JPEG compression start (stream code, message-request state machine like X70 `metadata_start_compression`) | `0x569c018` -> `0x569bf28` | VERIFIED BL target from `0x2d14d68` (w0=2 priority, x1=request `0x3d985c0`, x2=callback `0x2d0da58`, w3=kind) ; waits on event flag 16 afterwards (`0x2d14d78`) |
| JPEG request struct (static) | `0x3d985c0` | VERIFIED (default when `a2->+0x10 == 0`, always 0 from this caller) |
| JPEG source descriptor (static, rewritten per component) | `0x38ab288` | VERIFIED |

Typical still step lists (VERIFIED from `0x3330ba0`):

```
mode 36: 7 1f 20 16 17 18 19 1a 21 26 30 2c 3a 2f 2b 38 94
mode  4: 48 44 26 30 2c 3a 2f 2b 38 8f 3f
mode 27: 30 2c 3a 2f 2b 38            <- no 0x26 (planes resized elsewhere; RAW CONVERSION? INFERRED)
mode 28: 31 2d 3b 29 8e 35            <- image index 1
mode 38: ... 23 28 33 24 34 2e 2a 39  <- image index 2
```

Order inside a shot: 0x26 (resize main -> preview -> thumbnail), 0x30 EXIF head,
0x2C thumbnail encode, 0x3A, 0x2F preview encode, **0x2B primary encode**, 0x38.
So the thumbnail and the large preview are encoded **before** the primary, from
separate resized planes made in step 0x26. A hook at the primary encode changes only the
primary image; playback / EXIF thumbnail / MPF preview would still show the stock image.

The X-Turbo labels `fuji_jpeg_encode_*` (`0x2c42a68` etc.) are NOT the still path: their only
callers are the movie task `recmb` (`0x2db6fa8` REC_TH thumbnail, `0x2db71fc`) and
`0x2dd8124` (160x120 / 640x480 encodes). VERIFIED by xrefs.

## 2. Plane descriptor (48 bytes, copied as 6 qwords everywhere)

| Off | Meaning | Confidence |
|---|---|---|
| +0x08 | plane base address (u64) | VERIFIED (used as JPEG source `0x38ab2a0` and resize source) |
| +0x18 | buffer size in bytes (u32) | INFERRED (`0x2d83440`: `size - 4096` after `addr + 4096`) |
| +0x20 | pitch in bytes (u32) | VERIFIED as pitch: encoder gets `(+0x20>>1) - width` as row padding (`0x38ab294`) |
| +0x24 | width in bytes (u32) | VERIFIED: encoder width = `+0x24 >> 1` |
| +0x28 | height in lines (u32) | VERIFIED |
| +0x2c | format flags (u32) | VERIFIED as flags; `0x14ec294` maps `(f & 0xff0fff)`: `0x100402`->0, `0x080402`->1, `0x100802`->2, else 3. Meaning INFERRED: bit1 = YC, `0x100000` 4:2:2 vs `0x080000` 4:2:0, `0x400` 8-bit vs `0x800` deeper. Step 0x26 ORs `0x08000000` into its private copy before resizing (`0x2d81fb0`). |

**Pixel format:** the primary JPEG gets `width = bytes/2` and a single source pointer, so the
plane is **2 bytes per pixel, one plane** -> packed 8-bit YCbCr 4:2:2 (INFERRED, same as X70
where pitch 9792 = 2 x 4896). Byte order (Y0 Cb Y1 Cr vs Cb Y0 Cr Y1 ...) is **unknown**:
probe it. Not NV12 / planar (no second plane pointer for component 0; `+0x20` of the JPEG
descriptor is 0 for the primary, VERIFIED `0x2d14c20`).

Which descriptor is the primary plane (shot context `S = *task_ctx`, VERIFIED `0x2d82c0c..`):
`S+0x39b8 (dword 3694) == 1 ? S+0x30c8 (12488) : S+0x2ee8 (12008)`. Step 0x26 picks the same
slot for the non-HEIF path (VERIFIED `0x2d81e2c` decompile), so the plane resized in 0x26 is the
plane encoded in 0x2B. The meaning of `S+0x39b8` is unknown.

JPEG source descriptor `0x38ab288` for the primary (component 0), VERIFIED `0x2d14bf0..0x2d14c30`:
`+0 = 0, +4 = 0, +8 = width px, +0xc = pitch px - width, +0x10 = height, +0x18 = src addr,
+0x20 = 0, +0x48 = 4`. +0/+4 are presumably x/y offsets (INFERRED): the whole plane is encoded,
no crop window like X70's Resize packet was seen on this path.

## 3. Recommended hook sites

### Hook B (preferred): step 0x26, the first resize of the main plane
- Site: `BL 0x2d1d914` at **`0x2d81fd8`** (stock bytes `4f 6e fe 97` = BL `0x2d1d914`, VERIFIED).
- Registers at the BL (VERIFIED `0x2d81fb8..0x2d81fd4`): `x0 = S` (shot ctx), `x1 = sp+208` =
  48-byte copy of the main plane descriptor (with `0x08000000` OR'd into +0x2c), `x2 = sp+48`
  destination (preview plane, buffer id 37), `x3 = sp+96`, `w4 = 3, w5 = 0, w6 = 1, x7 = 0`.
- This runs after the step's dependency wait `0x2d7899c` returned 0, so prior steps that write the
  plane are finished (INFERRED from the sequencer design; the wait is inside the step, so do
  **not** hook the step entry `0x2d81e2c` / the dispatch BL `0x2d8bf7c`).
- Effect lands in primary, MPF preview and EXIF thumbnail (all derive from this plane).
- Wrapper: run passes on `(x1)->addr/pitch/width/height`, clean caches, then tail-call `0x2d1d914`
  with the original registers.
- Limits: in HEIF mode (`S+16268 == 1 && S+14960 != 1 && S+16228 - 4 > 1`) the source at this BL
  is the HEIF-resized plane `S+12392`, not `S+12008`; skip HEIF in the first version.
  Mode 27 has no step 0x26 (Hook A must cover it).

### Hook A (fallback / guaranteed): the primary JPEG compress call
- Site: `BL 0x2d14a38` at **`0x2d83314`** (stock bytes `c9 45 fe 97`, VERIFIED), single caller.
- Registers (VERIFIED `0x2d832e4..0x2d83310`): `x0 = S`, `x1 -> {u32 component, u32 image_index, u64 0}`,
  `x2 = plane descriptor`, `x3 = output buffer descriptor (id 44)`, `x4 = sp+172` (error out),
  `x5 = S + 0x6e00 + 64*index` (result record).
- Primary = `component == 0 && image_index == 0`. component 1 = 160x120 EXIF thumbnail
  (VERIFIED: forced 160x120), component 2 = large preview (MPF, INFERRED), index 1/2 = other
  images of the shot (RAF-embedded preview / secondary image, INFERRED).
- `0x2d14a38` itself returns early without encoding if `0x2d121f8()` != 0 (VERIFIED).
- If Hook B already processed the same plane address in this shot, Hook A must skip (record the
  address in B, consume it in A), otherwise the effect is applied twice.

Both sites are ordinary BLs in APP_B code (offset == address in ffboot.bin), so they suit a
BL-redirect hook kind. Check the stock word before patching, as for every X-T5 hook.

## 4. Task, stack, caches

- Runs on a `recb*` task (body `0x2d8c9f0`; which instance runs the compress list is not
  determined; `recbjpeg` is the natural guess, INFERRED). Task stack field = 10240 bytes
  (INFERRED meaning): keep pass stack use small, no large locals.
- The plane is written and read by hardware (development engine, resizer `0x2d1d914`, JPEG engine
  in stream code). No stock CPU code touches the pixels on these paths (none seen). Memory type of
  the plane is unknown (the XT5 display work found some buffers mapped non-cacheable, others
  cacheable; not established for image buffers).
- Required maintenance regardless of type (AArch64, by VA, inner-shareable broadcast):
  `DC CIVAC` over `[addr, addr + pitch*height)` before the CPU reads (drop stale lines from an
  earlier shot), `DC CVAC` over everything written after the passes, then `DSB SY` before returning
  into the stock BL. ~80 MB for L 3:2 is ~1.2 M lines; budget tens of ms. If a pass uses other
  cores, each core's writes must be cleaned before the join.

## 5. Open questions

1. YCbCr byte order inside each 4-byte pair; full vs studio range.
2. Actual pitch / padding for L 3:2 (expected width 7728, height 5152), M, S, aspect crops,
   digital teleconverter (does it crop before step 0x26 or in the resizer?).
3. Whether the plane address is inside the ff80 read window `[0x4000, 0x60000000)`.
4. Meaning of `S+0x39b8` (alternate plane slot 12488) and of image indices 1 and 2.
5. Which normal-shooting mode list is used (36 vs 4 vs 27) for JPEG, RAW+JPEG, HEIF, burst.
6. Whether the JPEG HW reads through a cached or uncached alias of the same address.

## 6. Read-only camera probe

After one JPEG-only L 3:2 shot, with the camera idle, ReadMemory (all inside the ff80 window):

1. `0x38ab288`, 0x50 bytes: last JPEG source descriptor. Since 0x2B runs after 0x2C and 0x2F, for a
   JPEG-only shot this should be the primary: expect `+8 = 7728`, `+0x10 = 5152`, `+0xc` = padding,
   `+0x18` = plane address, `+0x48 = 4`.
2. `0x3d985c0`, 0x40 bytes: request; `+0x00` (u64) / `+0x10` (u32) should be the produced JPEG's
   address / size (compare size with the file's main image size).
3. If the plane address is in the window: read 2 rows (e.g. 2 x pitch bytes from the top and the
   middle). Decode the saved JPEG on the host and compare to the 4 candidate byte orders; this
   settles the format and confirms the buffer still holds the developed plane after the shot.
4. Stream sanity: read 16 bytes at `0x569c018` and `0x569a308` and compare with the decoded stream
   file (`ff 7b bf a9 fd 03 00 91 ...` at `0x569c018`), confirming the stream addresses are live.
5. Repeat 1 for RAW+JPEG and HEIF to see which index/component wrote last.
