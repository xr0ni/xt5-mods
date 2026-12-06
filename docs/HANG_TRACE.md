# Hang trace: what was the camera doing when it froze?

A freeze leaves nothing on the card: it is a hang, not a crash, so no handler runs, and the SD card is often
what is stuck. So the mods keep a **trace** instead: a ring of the last 384 timestamped events in RAM
(`mod/xt5-setup-category/trace.h`). Every risky step logs a begin and an end: each still effect, the JPEG
encodes, key presses, the MODS menu opening and the stock MENU/BACK it fires, and every card file
open/read/write/close/delete. After a freeze you read the ring over USB, and the last step that began but
never ended is where the camera stopped.

## Reading it after a freeze

1. Once per card: put a file named `USBDEBUG.TXT` (any content, e.g. `1`) in the card's `FUJIMOD` folder.
   Turn **Auto Power Off** off in the camera.
2. Boot with the mods as usual. On the shooting screen the mods turn on the camera's own diagnostic
   memory read: one byte in RAM (byte `0xf7` of the live config block), cleared at power-off; nothing is
   saved to flash. From then on the camera shows up on USB as `04cb:ff80` instead of its normal identity,
   so its usual USB features may not work while it is on. Remove the file to go back.
3. Reproduce the freeze. **Leave the camera on** (pulling the battery wipes the RAM), plug the USB cable
   into the computer and run:

   ```sh
   source dev-env.sh                                   # or any Python 3 with pyusb + libusb-package
   python tools/trace/read_trace.py --save hang.bin
   ```

   The symbols come from `build/mod-sd/xt5-setup-category/mods.sym.txt`, so read with the build that is on
   the card (`--sym` for another one). `--dump hang.bin` decodes saved bytes later, without the camera.

If the camera does not answer over USB at all, the USB task is stuck too; that is itself a finding.

## When USB does not answer: the hang dump

Some freezes (a screen change that never completes) leave the camera unreachable over USB. The keys still
reach the mods, though, so they can save the state to the card instead (`hangdump.c`):

- **automatically**, on any key press once a stock screen change has been pending for over 15 s. This writes
  `HANG.BIN` once per power-on, so the first dump is kept: its trace still covers the moments before the freeze;
- **on request**: press **BACK five times within 4 s** on the frozen camera (outside the MODS menu and the
  stock MENU, where BACK is navigation). This writes `HANGB.BIN`.

It is never written while a photo is being processed or within 10 s of one, and at most once a minute. The
dump's own file calls are not traced (camera run 11: a dump a minute filled the 384-entry ring with them). Wait a
couple of seconds for the card lamp, then pull the battery and read the card:

```sh
python tools/trace/fmhang.py /Volumes/<card>/FUJIMOD/HANG.BIN
```

`HANG.BIN` holds raw memory regions: the trace ring, the stock UI words, the card slot table, the stock
message boxes, and every ThreadX task's control block, name and top of stack (about 200 KB). The decoder prints
the trace report, the UI state, the tasks and their stacks. Stacks hold stale return addresses too; trust the
innermost frames. The `ui` task runs the mods' input hook, so it is READY in every dump and its saved stack
is from its last task switch: say nothing from it.

## Reading the report

An illustrative example (made up, not from a camera):

```
MODS trace v1: 1830 events logged, 384 kept (ring of 384), timer 9.80 MHz
  last activity      0.000 s ago   (time reference)
  last OSD frame     3.912 s ago   frames 5210      <- the display stopped ~4 s before the last event
  last key           0.000 s ago   keys 88
  last still step    6.204 s ago   stills 12, in progress 1   <- a still hook never returned
  card guard      postponed now: DIAG.TXT; skipped 2, flushed 9
...
Unfinished steps (a begin with no end; the newest is the likeliest place a task is stuck):
  seq 1790 FX GRAIN  started 6.204 s before the last activity
  seq 1828 STOCK_OP MENU  started 0.001 s before the last activity
```

- `stl` is how many still hooks were in progress when the event was logged.
- `FS_OPEN ...ATIO.TXT` shows the last 8 characters of the path.
- Each task stops at its own unfinished step. Two unfinished steps on different tasks (a still effect and a
  menu step, say) point at the two waiting on each other.

## The card guard

Opening card files while the camera is still saving a photo is known to hang (`sidecar.c`, camera run 2).
`fm_card_busy()` is true while a still hook is running and for 10 s after the last one
(`FM_CARD_QUIET_SECONDS`). While it is true, the menu side does not touch the card:

| Work | While busy |
|---|---|
| `XT5MOD.BIN` settings, `RATIO.TXT` | postponed; written at the next key press or menu lookup once quiet (never in playback or mid screen change) |
| LUT picked in the menu | postponed; a shot taken first loads it itself, as at boot |
| `DIAG.TXT`, RAW-crop sidecars | postponed |
| `ATLAS*.TXT`, LUT names, `LUTTIME.TXT` | skipped; done at the next quiet menu open |

While it is true, a small ring of dots turns beside the MODS badge on live view, and a MODS push is
ignored. The ring is drawn only on frames the camera presents anyway, so it can pause while the display is
not refreshing.

A setting changed during the quiet window lives in RAM until it is written: powering off within those
seconds loses it. The trace logs each postponement (`CARD_DEFER`), skip (`CARD_SKIP`) and flush
(`CARD_FLUSH`).

Not guarded: the recipe catalog (`RECIPES.IDX`, read when the RECIPE tab opens) and the still task's own
first-shot LUT load. Both are traced.

## Tests

`builder/emu_ports.py` `trace_check` (runs in every `tools/build.sh`): every still step the earlier checks
ran is closed, the C layout matches `tools/trace/fmtrace.py`, a ratio save during a still makes no card
access and is written by the flush once quiet, and the report decodes. `FMTRACE_SAVE=file` keeps the
emulator's ring for `read_trace.py --dump`.
