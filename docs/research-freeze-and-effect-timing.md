# The save freezes and where the effects should run

Firmware 4.31. Notes from three studies, December 2026: firmware timing around hook B, where else the effects could run, and how fast they can get. The addresses are from `ffboot.bin`. Anything marked *inferred* has not been checked on the camera.

## What the freeze looks like

- The photo saves completely. After that, the stock UI never finishes a screen change, and the shutter stops working.
- `pending` (0x25f4f24) stays at 4, which means "screen change in progress". `current` (0x25f4f18) stays at 3, which means REC.
- Every task, `ui` included, is idle in an infinite receive. Nothing is stuck inside a call: a notification was never sent, or it was dropped.
- The `ui` event loop is 0x29777f0. It re-enters at 0x297782c and dispatches on the message in 0x25e3760.
- Some symbols.tsv names near it are wrong. `fuji_native_ui_stack_commit` and `set_osd_screen` are examples, and the deep frames on the ui stack are stale words.
- 0x145 is not a request id. It is the opcode for "blocking receive on box 1" (0x144 means "poll").

Who writes the two words:
- `current` is written only at 0x297b1d0.
- `pending` is written only inside 0x2b73878 (request a screen change; 839 call sites). It is gated by 0x2b73774, a "may change now" check.
- `pending` is read back at 0x29541e8 (the handler for msg 0xa005) and in 0x2b73878.
- Not found yet: the completion event that should move pending 4 to current 4.

## What completes a screen change (disassembly, December 2026)

- `0x1307940` commits the change: prev2 = prev, prev = current, current = pending, pending = 0.
  - Its only callers are `0x2b8ca98` and `0x1313640`.
  - `0x378046c` starts as 1 in the image, so it skips the commit only on the first call after boot.
- The commit is driven by a single **0xa005** message that the ui posts to itself.
  - The request function `0x2b73878` posts it at `0x2b73a00`, after it sets pending, through `0x12e80ac`. `0x2b77750` can post it too.
  - Nothing in the recb workers, the media code or the file code sends it.
  - If the post fails, `0x12e8114` stores the status in 0x2602ae8 and nothing retries.
- In the ui, 0xa005 is not in machine 0's code chain (`0x2940c94`). So it arrives as the default event 75, whose handler depends on the machine-0 state (u16 0x3ae1988).
  - In REC (state 3, `0x297af6c`), the handler calls the commit only when gate `0x2b8feb0` passes and the REC screen handler `0x2951554` returns 0x38.
  - That handler routes 0xa005 into GUI sub-machine 94. It returns 0x38 only when the sub-screen exits.
  - States 2 and 15 never commit.
- "Not now" from `0x2b73774` discards the request: pending is not stored and nothing is posted. That case is harmless.
- **Likely freeze (*inferred*):**
  1. pending=4 is stored and the one 0xa005 is posted.
  2. The 0xa005 is handled while the gate or the post-shot GUI state turns it down. A slow save keeps that state up for 0.5–2.5 s longer.
  3. The message is used up, nothing re-posts it, and pending stays 4.
- **A second possible mode (unproven):** while byte 0x25e8fb4 is set, the ui defers every message except 0x805d/0x805e into a queue at 0x25e37b0.
- The hang dump saves all of these words (5c88efd and later). fmhang prints the machine-0 state, its last event, the defer byte and the post status.
- **Candidate mitigation, not built:** when pending has been nonzero for N seconds with no still in flight, re-post 0xa005 as the ui does (`0x12e80ac(0xa005, 0)`). It needs the call's signature confirmed and a camera test. It must run on the ui task or be a plain mailbox send.

## Why hook B matters

- `0x2d77734` creates the `recb*` tasks. They share entry 0x2d8c9f0, and each task's id is its message box. When a job is in state 4, the worker runs the step interpreter 0x2d8ba4c.
- That interpreter calls resize (hook B) at 0x2d8bf7c, then compress and Exif. So the effects hold the recb worker, and the job's JPEG compress and Exif steps wait behind them. This matches the CL-burst stall: encode took 2–3 s instead of 55 ms.
- Message boxes are plain FIFOs. A reply that arrives after a timeout stays queued and is consumed by the next receive. 90 of 94 receive sites wait forever.
- Finite waits exist:
  - 1000 ms hardware-completion waits at 0x2dd8dd4, 0x2dd9bb8 and 0x2ddb728. On timeout they take error paths.
  - Longer waits of 2, 5, 9–10 and 30 s elsewhere.
  - None of them is tied to the screen change yet.
- Likely mechanism (*inferred*):
  1. A key press (PLAY, MENU) lands while a still is being processed.
  2. The UI records pending=4 and defers until the rec side is idle.
  3. The "done" event fires before the UI is ready for it, or in a state where the UI ignores it.
  4. The UI then waits forever.
- A longer hook B widens the window in which that press can land.

What not to do:
- Don't post fake messages to box 1: they are taken as the next UI event.
- Don't fire stock MENU or PLAY operations while `pending` is set or a still is in flight.
- Don't stretch stock finite waits until they time out.

## Camera tests that decide it

1. **Control: effects off.** In MODS, press Q to open All off, then OK. Shoot the same way that froze before. A freeze here means the effects themselves are not the trigger. Suspects would then be the MODS menu, the recipe and Exif step, or the card guard.
2. **Duration only.** Put `FUJIMOD/STALL.TXT` on the card containing `2500`. Settings can stay as they are. Hook B now waits 2.5 s on every shot and draws nothing (the effects are skipped); trace FX 15 shows that the wait ran.
   - If this freezes, the length of the stall is the trigger. Cap hook B at a budget of about 300–400 ms and skip anything over it (`FX_SKIPPED` already exists).
   - If it does not freeze, the stall length is a red herring. Bisect the effects instead: LEAKS and HALATION clean and invalidate stock buffers themselves, and the recipe and Exif steps are also suspects.
3. **When it freezes:** if USB is dead, press BACK five times within 4 s (outside the menus). The mods write `FUJIMOD/HANG.BIN`. Then pull the battery and run `python tools/trace/fmhang.py /Volumes/64GB/FUJIMOD/HANG.BIN`. A key press 15 s into a stuck screen change also writes the dump without BACK.

Delete `STALL.TXT` after test 2.

## Where the effects could run

| Option | Verdict |
|---|---|
| Inline in hook B, as now | Works, but holds a recb worker for 0.5–2.5 s |
| Inline with a time budget and faster passes | **Do next**, if test 2 shows that stall length is the trigger |
| Split between hook A and hook B | Same total stall in the same pipeline, so no gain |
| Deferred within the pipeline | Not possible: once the stock code encodes, the full plane is gone |
| Re-encode after the save (hardware JPEG decode 0x2c42720 with sync wrapper 0x2d75818, encode 0x2c42f44/eac/a68) | Possible long term. Argument formats are unverified, mutex 9 failure paths spin forever, and a 40 MP 4:2:2 plane is about 80 MB against about 6 MB of free mod memory, so it has to work in strips. Write a new file, never overwrite in DCIM. |
| Playback "Process" key | Uses the same engine as re-encode. The safest first use, because the card and pipeline are idle and the user chose to wait. Must not run on the `ui` task. |
| Batch at power-off or idle | Power-off has no known hook and too little time. Idle needs a preemptable thread that stops on any key press. |
| XMP sidecar only (as `sidecar.c`) | No hang risk. Lightroom can apply grain, split tone, crop and a LUT profile, but not leaks, halation, borders, stamp or matte. A RAW-only complement. |
| Software JPEG codec | Rejected: about 8–15 s per 40 MP image on one A53 core, before any effects |

## Speed

All of these are byte-identical to the reference and checked by the emulator.

- **GRAIN** (aa77ae8): per-row hoisting, one hash per pair in LARGE mode, and a 16 KB per-shot `[luma][noise]` table. About 2–2.6× faster.
- **LIGHT LEAKS** (104a3a6): each row reads and writes only the pairs a glow reaches, about 29% of the span's bytes. The emulator compares 18 seeded plans against the library's full-row path.
- **Not done yet** (estimates from an A53 cycle model, not camera timings):
  - **NEON TONE**, about 3.6×. Stock tasks run with FP/SIMD enabled: the uITRON task shell 0x5609c calls `tx_thread_fp_enable` 0x44588, and 0x59684 returns the current thread's flag, so guard on it and keep the scalar path. The build needs a per-file way to drop `-mgeneral-regs-only`, plus a check that SIMD appears only in guarded files.
  - **Fusing** LUT, leaks, grain and tone into one row pass.
  - **Splitting rows across cores** with `fuji_run_on_cpu` 0x149e3a0 `(core, prio, fn, arg, size ≤255)`.
    - Never use core 2: it loops forever.
    - It hangs on errors and blocks when all 5 slots are busy.
    - There is no completion callback, so the mod needs its own join.
    - The effect on live view and AF has to be measured on the camera.
