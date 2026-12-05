# SD-card boot speed (~80 s) — root cause and levers

The Fuji Xcape card boots the X-T5 in ~80 s. This documents *why*, with byte/code evidence, and
what can and cannot change it. Short version: the camera's SD loader reads the **entire** 96.7 MB
`ffboot.bin` into DRAM; at this body's pinned SD clock that is ~1.2 MB/s, so ~80 s. No build flag
changes how many bytes are read.

## The loader reads the whole file (request ABI 1)

The startup for `xt5-431` is a **stock-selector** startup (recipe `xp5.stock_selector`, no
`card_boot`): the card carries the RAM image, the loader streams it into DRAM, and the running
firmware then reloads a few overlay/cache extents from the installed flash (recipe `cleared`,
14.8 MB total). The loader is `firmware/x-processor-5/sd-boot-v1-loader/loader.c`,
`setup_sd_initialize()`:

```c
if (setup_sd_request.abi != 1 || ...) FAIL(-100);      // ABI must be 1
...
while (setup_sd_progress.loaded < setup_sd_request.bytes) {   // read the WHOLE file
    f_read(&file, bounce, sizeof(bounce), &received);          // 4 KiB at a time
    crc = x70_crc32_update(crc, bounce, received);             // CRC over all of it
    a64_copy_to_physical(loaded, bounce, received);            // file offset -> DRAM 1:1
}
if (crc != setup_sd_request.crc32) FAIL(-800);
```

The request struct lives in `marble_init.bin`: `setup_sd_request { u64 abi, bytes, crc32,
startup_ms, poll_limit }`. In the deployed card:

| field | value |
| --- | --- |
| `abi` | **1** |
| `bytes` | `0x05c44000` = 96,747,520 (= full file size) |
| `crc32` | `0x8730fb54` (= CRC-32 of the whole file) |

There is **no** zero-run / scatter / sparse read anywhere in the loader. The SD bus is already
4-bit (`sd_card.c` ACMD6 arg 2); the clock divider is pinned at **4** by the recipe
(`stock_selector.transfer_clock_divider`) because divider 1 failed on the X-T5. 96.7 MB ÷ ~80 s
≈ 1.2 MB/s, consistent with 4-bit at that slow clock.

## Why the documented "fast boot" never worked

`builder/build_card_v8.py` contains an "ABI 3" zero-extent mechanism and `XCAPE_LEAN=1` blanking.
Both are inert on this camera:

* The ABI-3 code runs only `if u64(marble, req) == 3`. `req` is exactly the `setup_sd_request.abi`
  field, whose value is **1**, so the zero-run table is never written. Worse, the loader *rejects*
  ABI ≠ 1 with `FAIL(-100)` — an ABI-3 request would not boot at all.
* `XCAPE_LEAN=1` zeroes three section ranges in the file. Zeroing bytes does not shorten the file
  or the loader's read (`bytes` is unchanged and the loop reads all of it), so boot time is
  identical. The blanked ranges (0x580000, 0xEA0000, 0x28EB000) are also **not** the recipe's
  flash-reloaded `cleared` extents (0x4e70000, 0x10c0800, 0x18000), so the lean card can zero data
  the firmware does *not* reload — a latent correctness risk, not a speed win.

This is why the plain card and the lean card both boot in ~80 s.

## What the image actually contains

`ffboot.bin` is a flat DRAM image copied 1:1 from file offset to physical address:

* non-zero bytes: 24.3 MB (25 %); last non-zero byte at `0x37a42c3` (58.3 MB)
* pure-zero tail after that: 38.4 MB
* large *internal* zero runs: 13.2 MB @ `0x1c40000`, 5.4 MB @ `0x60000`, 2.2 MB @ `0xc80000`, …

Because the loader reads a contiguous file, only the **trailing** zeros can be dropped; internal
zero holes cannot be skipped without a scatter/sparse loader.

## Levers (and ceilings)

1. **Faster SD clock** — pinned at divider 4 because lower failed on the X-T5. Not safely available;
   even divider 1 (≈4×) only reaches ~20 s and reportedly does not read reliably on this body.
2. **Read fewer bytes = smaller file.** This is the only real lever.
   * *Truncate the trailing zeros* (build-only): cut the file at ~58.3 MB → read 58.3 MB → **~48 s**.
     Risk: the loader does not zero-fill the cut region, so DRAM there holds post-DDR-training
     garbage instead of the zeros the card used to serve. Safe only if the firmware never reads that
     region as zero. This is the `tools/truncate_tail.py` candidate and the decisive on-camera test.
   * *Skip internal zero runs too* (needs a new loader): a scatter/zero-fill loader reading only the
     24.3 MB of non-zero content → ~20 s at the current clock. Reaching ≤5 s would need that **and**
     a ~4× faster clock, i.e. the non-zero payload down to ~6 MB or the clock up to divider 1.

## Bottom line

**≤5 s is not reachable with the shipped loader on this body.** The payload the card must serve
(the modified DRAM image the firmware does not reload from flash) is ~24 MB of non-zero content
spanning 0–58 MB; at the pinned 4-bit/÷4 clock that is ~20 s even with a perfect sparse loader, and
~48 s with the contiguous loader after dropping the zero tail. A true ≤5 s boot needs a new loader
(scatter read + zero-fill, and/or a validated faster clock) — a loader-development task, not a card
rebuild. The practical, build-only improvement available today is the tail truncation (~80 s → ~48 s)
in `tools/truncate_tail.py`, pending the on-camera test that the firmware tolerates the un-served
tail.
