#!/usr/bin/env python3
"""Follow the XMOD trace live over USB: print each new event as the camera logs it (read-only).

Same setup as read_trace.py (USBDEBUG.TXT on the card, Auto Power Off off, USB cable). Polls the ring's
header, reads only the entries logged since the last poll, prints them with times, and appends the raw
rows to --log. If the camera stops answering (frozen, unplugged, asleep) it says so and keeps retrying.

  python tools/trace/watch_trace.py --log run.tsv
"""
import argparse
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fmtrace
import read_trace


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sym', default=read_trace.DEFAULT_SYM)
    ap.add_argument('--log', help='append every event here, tab-separated')
    ap.add_argument('--every', type=float, default=0.3, help='seconds between polls')
    args = ap.parse_args()
    names = fmtrace.event_names()
    address, size = read_trace.symbol(args.sym, 'fm_trace_log')
    log = open(args.log, 'a') if args.log else None
    cam, last, hz, t0, quiet = None, None, None, None, 0
    status_at, last_frames, last_keys, last_status = None, 0, 0, None
    while True:
        try:
            if cam is None:
                cam = read_trace.FF80()
                print('[connected]', flush=True)
            head = cam.read(address, fmtrace.HEADER.size)
            h = dict(zip(fmtrace.HEADER_FIELDS, fmtrace.HEADER.unpack_from(head, 0)))
            if h['magic'] != fmtrace.MAGIC:
                raise SystemExit(f'no trace at {address:#x}: is {args.sym} from the build on the card?')
            n, entries, hz = h['next'], h['entries'], h['hz'] or 10_000_000
            now = time.time()
            if status_at is None or now - status_at >= 1.0:   # once a second: is the display / input alive?
                frames, keys = h['osd_frames'], h['keys']
                if status_at is not None:
                    dt = now - status_at
                    line = (f"[status] screen {(frames - last_frames) / dt:5.1f} fps, keys {keys - last_keys}, "
                            f"photo in progress {h['still_depth']}, photos {h['stills']}")
                    if line != last_status:
                        print(line, flush=True)
                        last_status = line
                status_at, last_frames, last_keys = now, frames, keys
            if last is None or n < last:                 # first poll, or the camera restarted
                last = max(0, n - 40)
            new = list(range(last, n))[-entries:]
            rows = []
            # contiguous runs of ring slots, one read each
            i = 0
            while i < len(new):
                j = i
                while j + 1 < len(new) and (new[j + 1] % entries) == (new[j] % entries) + 1:
                    j += 1
                slot = new[i] % entries
                blob = cam.read(address + fmtrace.HEADER.size + slot * fmtrace.ENTRY.size,
                                (j - i + 1) * fmtrace.ENTRY.size)
                for k in range(j - i + 1):
                    ticks, seq, event, depth, a, b = fmtrace.ENTRY.unpack_from(blob, k * fmtrace.ENTRY.size)
                    if seq:
                        rows.append({'seq': seq, 'ticks': ticks, 'depth': depth, 'a': a, 'b': b,
                                     'event': names[event] if event < len(names) else f'#{event}'})
                i = j + 1
            for r in sorted(rows, key=lambda r: r['seq']):
                if r['event'] == 'KEY' and r['a'] == 0:
                    continue
                t0 = r['ticks'] if t0 is None else t0
                t = (r['ticks'] - t0) / hz
                line = f"{r['seq']:6} {t:9.3f} {r['depth']:2} {r['event']:<14} {fmtrace.describe(r)}"
                print(line, flush=True)
                if log:
                    log.write(f"{r['seq']}\t{r['ticks']}\t{r['depth']}\t{r['event']}\t{r['a']}\t{r['b']}\n")
                    log.flush()
            last = n
            quiet = 0
        except SystemExit as e:
            if 'not found' in str(e) or 'no data' in str(e):
                if quiet % 20 == 0:
                    print(f'[camera not answering: {e}]', flush=True)
                quiet += 1
                cam = None
            else:
                raise
        except Exception as e:                           # USB errors: frozen, unplugged, asleep
            if quiet % 20 == 0:
                print(f'[camera not answering: {type(e).__name__}: {e}]', flush=True)
            quiet += 1
            try:
                cam and cam.close()
            except Exception:
                pass
            cam = None
        time.sleep(args.every)


if __name__ == '__main__':
    main()
