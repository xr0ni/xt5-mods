"""Decode the XMOD hang trace (mod/xt5-setup-category/trace.h, symbol fm_trace_log).

Used by read_trace.py (camera, over USB) and by the emulator checks (builder/emu_mod_menu.py). Event names
are parsed from trace.h's FM_TRACE_EVENTS list, so the C side stays the one source of truth.
"""
import os
import re
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
TRACE_H = os.path.join(HERE, '..', '..', 'mod', 'xt5-setup-category', 'trace.h')

VERSION = 1
MAGIC = b'FMTRACE\0'
# struct fm_trace_log header (trace.h): magic, version, entries, entry_size, next, hz, now, still_last,
# osd_last, key_last, still_depth, osd_frames, keys, stills, deferred, skipped, flushed, usb_debug
HEADER = struct.Struct('<8s4I5Q8I')
ENTRY = struct.Struct('<QIHHII')            # ticks, seq, event, still_depth, a, b
HEADER_FIELDS = ('magic', 'version', 'entries', 'entry_size', 'next', 'hz', 'now', 'still_last', 'osd_last',
                 'key_last', 'still_depth', 'osd_frames', 'keys', 'stills', 'deferred', 'skipped', 'flushed',
                 'usb_debug')
def _offsets():
    out, at = {}, 0
    for name, code in zip(HEADER_FIELDS, ('8s', 'I', 'I', 'I', 'I', 'Q', 'Q', 'Q', 'Q', 'Q',
                                           'I', 'I', 'I', 'I', 'I', 'I', 'I', 'I')):
        out[name] = at
        at += struct.calcsize('<' + code)
    assert at == HEADER.size
    return out


OFFSET = _offsets()

FX = {1: 'JPEG', 2: 'LUT', 3: 'HALATION', 4: 'LEAKS', 5: 'GRAIN+TONE', 6: 'GRAIN', 7: 'TONE', 8: 'MATTE',
      9: 'BORDERS', 10: 'STAMP', 11: 'stock resize', 12: 'stock JPEG encode', 13: 'stock Exif build',
      14: 'mods Exif patch', 15: 'STALL test wait'}
CARD = {1: 'settings', 2: 'ratio', 3: 'LUT load', 4: 'DIAG.TXT', 5: 'atlas', 6: 'sidecars', 7: 'LUT names',
        8: 'LUTTIME.TXT'}
OPS = {23: 'MENU', 30: 'BACK'}


def event_names(trace_h=TRACE_H):
    text = open(trace_h).read()
    body = text[text.index('#define FM_TRACE_EVENTS(X)'):text.index('#define FM_TRACE_ENUM')]
    return re.findall(r'\bX\((\w+)\)', body)


def size(entries):
    return HEADER.size + entries * ENTRY.size


def parse(blob, names=None):
    """(header dict, entries oldest first) from the raw bytes of fm_trace_log."""
    names = names or event_names()
    h = dict(zip(HEADER_FIELDS, HEADER.unpack_from(blob, 0)))
    if h['magic'] != MAGIC:
        raise ValueError(f'not a XMOD trace (magic {h["magic"]!r})')
    if h['version'] != VERSION or h['entry_size'] != ENTRY.size:
        raise ValueError(f'trace version {h["version"]}/{h["entry_size"]}, this decoder reads {VERSION}/{ENTRY.size}')
    rows = []
    for i in range(h['entries']):
        ticks, seq, event, depth, a, b = ENTRY.unpack_from(blob, HEADER.size + i * ENTRY.size)
        if seq:
            rows.append({'seq': seq, 'ticks': ticks, 'event': names[event] if event < len(names) else f'#{event}',
                         'depth': depth, 'a': a, 'b': b})
    rows.sort(key=lambda r: r['seq'])
    return h, rows


def _tag(a, b):
    raw = struct.pack('<II', a, b).rstrip(b'\0')
    return raw.decode('ascii', 'replace')


def describe(r):
    e, a, b = r['event'], r['a'], r['b']
    if e in ('FS_OPEN', 'FS_UNLINK', 'FS_MKDIR'):
        return f'...{_tag(a, b)}'
    if e == 'FX' and a == 14:
        return 'mods Exif patch: ' + ' + '.join(w for bit, w in ((1, 'recipe comment'), (2, 'crop'), (4, 'desqueeze')) if b & bit)
    if e == 'FX_DONE' and a in (13, 14):
        return FX[a] + f' result {b}'
    if e in ('RECIPE_APPLY', 'RECIPE_APPLY_DONE'):
        return f'{a} property writes' + (f' (row {b})' if e == 'RECIPE_APPLY' else '')
    if e in ('FX', 'FX_DONE'):
        return FX.get(a, f'fx {a}') + (f' component {b}' if a == 12 else '') + \
            (' (merged)' if e == 'FX_DONE' and a == 5 and b else '')
    if e in ('STILL_IN', 'STILL_OUT'):
        return f"site {chr(a) if 32 <= a < 127 else a}" + (f' component {b}' if e == 'STILL_IN' else f' depth {b}')
    if e.startswith('CARD_') and e not in ('CARD_FREE', 'CARD_SAVED'):
        return CARD.get(a, f'job {a}')
    if e in ('STOCK_OP', 'STOCK_OP_DONE'):
        return OPS.get(a, f'op {a}')
    if e == 'SMP_SETUP':
        why = ['on', 'emulator', 'NOSMP.TXT', 'not EL1', 'not core 0', 'entry point changed', 'not a thread',
               'no heap', 'heap not cacheable', 'no workers']
        return (f"{why[a] if a < len(why) else a}, workers on cores {[i + 1 for i in range(3) if b >> i & 1]}, "
                f"{b >> 8} row buffers each")
    if e == 'SMP':
        return f"chunks per core {a & 0xffff} {a >> 16} {b & 0xffff} {b >> 16}"
    if e == 'CARD_FREE':
        return f"card free space changed: slot 1 {a * 512 / 1e9:.3f} GB, slot 2 {b * 512 / 1e9:.3f} GB"
    if e == 'CARD_SAVED':
        return f"photo on the card, guard released {a} ms after the last still step"
    if e == 'SMP_LATE':
        return f"cores {[i + 1 for i in range(3) if a >> i & 1]} not done in time (pass {b})"
    if e == 'KEY':
        return f'code {a:#x} phase {b:#x}'
    if e == 'MENU_SESSION':
        return f'id {a}' + (' (card busy)' if b else '')
    if e.endswith('_DONE'):
        return f'result {a:#x}' + (f' bytes {b}' if e in ('FS_READ_DONE', 'FS_WRITE_DONE') else '')
    if e in ('FS_READ', 'FS_WRITE'):
        return f'fd {a} bytes {b}'
    if e == 'UI_STATE':
        return f'stock pending {a} ui_mode {b}'
    if e == 'XC_REFUSED':
        why = {1: 'still being saved', 2: 'stock screen change pending', 3: 'camera MENU open',
               4: 'not the shooting screen'}.get(a, a)
        return f'{why} (pending {b})'
    if e == 'FX_SKIPPED':
        return f'effects skipped: previous still still encoding ({a} step in progress)'
    if e == 'LUT_LOAD':
        return f'slot {a}' + (' on the still task' if b else '')
    return f'a {a:#x} b {b:#x}' if (a or b) else ''


def open_spans(rows):
    """Begin events whose end never came, newest last: where each task stopped."""
    stack = []
    for r in rows:
        e = r['event']
        if e.endswith('_DONE') or e in ('STILL_OUT',):
            begin = 'STILL_IN' if e == 'STILL_OUT' else e[:-5]
            for i in range(len(stack) - 1, -1, -1):
                if stack[i]['event'] == begin:
                    del stack[i]
                    break
        elif e in ('FX', 'STILL_IN', 'STOCK_OP', 'LUT_LOAD') or (e.startswith('FS_') and not e.endswith('_DONE')):
            stack.append(r)
    return stack


def report(h, rows, out=print):
    hz = h['hz'] or 10_000_000
    now = h['now']

    def ago(t):
        return 'never' if not t else f'{(now - t) / hz:8.3f} s ago'
    out(f'XMOD trace v{h["version"]}: {h["next"]} events logged, {len(rows)} kept (ring of {h["entries"]}), '
        f'timer {hz / 1e6:.2f} MHz')
    out(f'  last activity   {ago(now)}   (time reference)')
    out(f'  last OSD frame  {ago(h["osd_last"])}   frames {h["osd_frames"]}')
    out(f'  last key        {ago(h["key_last"])}   keys {h["keys"]}')
    out(f'  last still step {ago(h["still_last"])}   stills {h["stills"]}, in progress {h["still_depth"]}')
    pend = [CARD.get(j, str(j)) for j in range(32) if h['deferred'] >> j & 1]
    out(f'  card guard      postponed now: {", ".join(pend) or "none"}; skipped {h["skipped"]}, flushed {h["flushed"]}')
    out(f'  USB debug       {("off", "requested", "on")[min(h["usb_debug"], 2)]}')
    if not rows:
        return
    boot = [r['ticks'] for r in rows if r['event'] == 'BOOT']
    t0 = boot[0] if boot else rows[0]['ticks']
    out('')
    out(f'{"seq":>6} {"time s":>9} {"+ms":>8} {"stl":>3}  event        (time from the first display frame)')
    prev = t0

    def secs(dt):                     # a timestamp from another timer base (seen at boot) prints as ?
        return f'{dt / hz:9.3f}' if abs(dt) < hz * 86400 else f'{"?":>9}'
    for r in rows:
        out(f'{r["seq"]:>6} {secs(r["ticks"] - t0)} {secs((r["ticks"] - prev) * 1000)[:-1]:>8} {r["depth"]:>3}  '
            f'{r["event"]:<14} {describe(r)}')
        prev = r['ticks']
    spans = open_spans(rows)
    out('')
    if spans:
        out('Unfinished steps (a begin with no end; the newest is the likeliest place a task is stuck):')
        for r in spans:
            out(f'  seq {r["seq"]} {r["event"]} {describe(r)}  started {(now - r["ticks"]) / hz:.3f} s before the last activity')
    else:
        out('No unfinished steps: every traced step ended.')
