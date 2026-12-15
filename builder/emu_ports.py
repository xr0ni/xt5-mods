"""Emulator checks for the FujiMod ports (emu_mod_menu.py calls ports_check after xpan_check):
DIGITAL CROP, MATTE, TONE (VIGNETTE / HIGHLIGHT ROLLOFF / SPLIT TONING), RECIPE EXIF and the RAW crop
sidecar. Python references below mirror xpan.c's geometry exactly."""
import os
import struct
import sys

from unicorn import UcError

from emu_target import fw

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'trace'))
import fmtrace

HOOK_WORDS = []   # the mod's hook words (emu_mod_menu sets them): lutfilm_check finds the job-copy calls
# LUT FILM (lutfilm.c): NOSTALGIC NEG's colour-selector words and their stock 4.31 values.
LUTFILM_WORDS = {0x336d4f4: 0xac47, 0x3364608: 0xaf31, 0x3366c00: 0xbf01, 0x3366b10: 0xbf2d,
                 0x3366b60: 0xbf43, 0x3366bb0: 0xbf17, 0x3366448: 0xb999}


def card_quiet(uc, sym):
    """Model the card as idle (trace.h card guard): no still in progress, none in the quiet window. The
    emulator's checks run shots and menu actions back to back with no real time between them."""
    if 'fm_trace_log' in sym:
        base = sym['fm_trace_log'][0]
        uc.mem_write(base + fmtrace.OFFSET['still_last'], bytes(8))
        uc.mem_write(base + fmtrace.OFFSET['still_depth'], bytes(4))

ASPECTS = {1: (17, 6), 2: (65, 24), 3: (239, 100), 4: (47, 20), 5: (37, 20), 6: (7, 6)}
DCROP = {0: 100, 1: 125, 2: 140, 3: 160, 4: 200}
MATTE_BORDER = (30, 60, 100)          # tenths of a percent of the picture width: THIN, MEDIUM, THICK
STOCK = ((7728, 5152), (5472, 3648), (3888, 2592))


def nearest(num, den, step):
    return (num * 2 + den * step) // (den * step * 2) * step


def aspect_rect(value, w, h):
    if not value:
        return 0, 0, w, h
    rw, rh = ASPECTS[value]
    plane = h >= 1000
    left, top, cw, ch = 0, 0, w, h
    if rw * h > rh * w:
        keep = nearest(w * rh, rw, 8 if plane else 2)
        if 0 < keep < h:
            ch, top = keep, ((h - keep) // 2) & ~1
    elif rw * h < rh * w:
        step = 64 if plane else 2
        excess = w * rh - h * rw
        left = -(-excess // (2 * rh * step)) * step
        if 2 * left >= w:
            return 0, 0, w, h
        cw = w - 2 * left
        keep = nearest(cw * rh, rw, 8) if plane else h
        if 0 < keep < h:
            ch, top = keep, ((h - keep) // 2) & ~1
    return left, top, cw, ch


def dcrop_rect(value, w, h):
    f = DCROP.get(value, 100)
    if f <= 100:
        return 0, 0, w, h
    plane = h >= 1000
    step = 64 if plane else 2
    want = w * 100 // f
    left = ((w - want) // 2 + step // 2) // step * step
    if not left or 2 * left >= w:
        return 0, 0, w, h
    cw = w - 2 * left
    keep = nearest(cw * h, w, 8 if plane else 2)
    top, ch = 0, h
    if 0 < keep < h:
        ch, top = keep, ((h - keep) // 2) & ~1
    return left, top, cw, ch


def picture_rect(aspect, dcrop, w, h):
    dl, dt, dw, dh = dcrop_rect(dcrop, w, h)
    al, at, aw, ah = aspect_rect(aspect, dw, dh)
    return dl + al, dt + at, aw, ah


def geometry(aspect, dcrop, matte, w, h):
    """(picture, window, photo) or None when every setting is OFF."""
    if not (aspect or dcrop or matte):
        return None
    pic = picture_rect(aspect, dcrop, w, h)
    if not matte:
        return pic, pic, pic
    pl, pt, pw_, ph_ = pic
    step = 64 if h >= 1000 else 2
    b = (pw_ * MATTE_BORDER[(matte - 1) % 3] // 1000) & ~1
    b = max(b, 2)
    if 4 * b >= ph_ or 4 * b >= pw_:
        return pic, pic, pic
    if pw_ <= ph_:
        return pic, pic, pic
    span = pw_ - ph_
    steps = (b * span * 2 + ph_ * step) // (2 * ph_ * step) or 1
    trim = steps * step
    b = (ph_ * trim + span) // (2 * span) * 2
    if 2 * trim >= pw_ or b < 2 or 4 * b >= pw_ - 2 * trim:
        return pic, pic, pic
    win = (pl + trim, pt, pw_ - 2 * trim, ph_)
    phw = win[2] - 2 * b
    phh = (phw * ph_ + pw_) // (2 * pw_) * 2
    if not phw or not phh or phh > ph_:
        return pic, pic, pic
    return pic, win, (win[0] + b, pt + (((ph_ - phh) // 2) & ~1), phw, phh)


def tiff_with(width, height, focal35=35, comment=256):
    """A little-endian camera-like header: SOI, APP1 Exif, IFD0 (Exif pointer), Exif IFD with PixelX/Y
    (LONG), FocalLengthIn35mmFilm (SHORT) and a blank UserComment (UNDEFINED, `comment` bytes)."""
    e = lambda tag, typ, count, value: struct.pack('<HHI', tag, typ, count) + (
        struct.pack('<HH', value, 0) if typ == 3 else struct.pack('<I', value))
    ifd0 = 8
    exif_ifd = ifd0 + 2 + 12 + 4
    n = 4
    data = exif_ifd + 2 + n * 12 + 4
    tiff = b'II\x2a\x00' + struct.pack('<I', ifd0) + struct.pack('<H', 1) + e(0x8769, 4, 1, exif_ifd) + bytes(4)
    tiff += struct.pack('<H', n) + e(0x9286, 7, comment, data) + e(0xa002, 4, 1, width) + e(0xa003, 4, 1, height) + \
        e(0xa405, 3, 1, focal35) + bytes(4)
    tiff += bytes(comment) + bytes(32)
    return b'\xff\xd8' + b'\xff\xe1' + struct.pack('>H', len(tiff) + 8) + b'Exif\x00\x00' + tiff, 12 + data


def ports_check(uc, call, sym, items, apply):
    names = [name for name, _, _ in items]
    setting = lambda name: 0xE02 + names.index(name)
    u32 = lambda a: struct.unpack('<I', uc.mem_read(a, 4))[0]

    def mapped(base, size):
        try:
            uc.mem_map(base, size)
        except UcError:
            pass

    def set_rows(**values):
        for name in ('LIGHT LEAKS', 'HALATION', 'GRAIN', 'FILM BORDERS', 'MATTE', 'DATE STAMP', 'VIGNETTE',
                     'HIGHLIGHT ROLLOFF', 'SPLIT TONING', 'DIGITAL CROP', 'ASPECT RATIO'):
            call(apply, setting(name), values.get(name.replace(' ', '_'), 0))

    scratch = 0x63000000
    mapped(scratch, 0x10000)

    # ---- geometry: every ASPECT x DIGITAL CROP x MATTE at L, M, S -------------------------------------
    count = 0
    for w, h in STOCK:
        for aspect in range(7):
            for dcrop in range(5):
                for matte in range(7):
                    set_rows(ASPECT_RATIO=aspect, DIGITAL_CROP=dcrop, MATTE=matte)
                    got = call(sym['fm_shot_geometry'][0], w, h, scratch) & 0xFF
                    want = geometry(aspect, dcrop, matte, w, h)
                    if want is None:
                        assert got == 0, (aspect, dcrop, matte, w)
                        continue
                    assert got == 1, (aspect, dcrop, matte, w)
                    words = struct.unpack('<12I', uc.mem_read(scratch, 48))
                    rects = (words[0:4], words[4:8], words[8:12])
                    assert rects == tuple(tuple(r) for r in want), (aspect, dcrop, matte, w, rects, want)
                    pic, win, photo = want
                    assert win[0] % 64 == 0 and win[2] % 16 == 0 and win[3] % 8 == 0, (aspect, dcrop, matte, w, win)
                    assert win[0] + win[2] <= w and win[1] + win[3] <= h
                    if matte and photo != pic:
                        bx, by = photo[0] - win[0], photo[1] - win[1]
                        assert bx > 0 and by > 0 and abs(bx - by) <= 4, ('matte border uneven', aspect, dcrop, matte, w, bx, by)
                        assert photo[0] + photo[2] + bx == win[0] + win[2]
                        assert abs(photo[2] * pic[3] - photo[3] * pic[2]) <= 2 * pic[2], 'photo shape'
                    count += 1
    # DIGITAL CROP alone keeps the 3:2 shape: L 1.4x -> left 1088, 5552 x 3704 rows
    assert dcrop_rect(2, 7728, 5152) == (1088, 724, 5552, 3704), dcrop_rect(2, 7728, 5152)
    print(f'ports geometry ok: {count} ASPECT x DIGITAL CROP x MATTE combinations at L/M/S match the reference '
          '(window 64 px aligned, width x16, rows x8; matte borders even within 4 px)')

    # ---- encoder window and Exif (stubs from xpan_check: lookup first word, still_exif_build) -----------
    shot, info, hdesc, header = 0x61600000, 0x61A00000, 0x61A00100, 0x62000000
    for b, size in ((header, 0x20000), (info, 0x1000), (0x2D1B000, 0x1000)):
        mapped(b, size)
    uc.mem_write(fw(0x2D1BC80), struct.pack('<II', 0x52800EE0, RET))
    uc.ctl_remove_cache(fw(0x2D1BC80), fw(0x2D1BC80) + 8)
    pitch, base = 15744, 0x40000000
    uc.mem_write(shot + 0x39B8, struct.pack('<I', 0))
    main_desc = [0, 0, base, 0, 0, 0, pitch * 5152 + 1024, 0, pitch, 7728 * 2, 5152, 0x3100402]
    uc.mem_write(shot + 0x2EE8, struct.pack('<12I', *main_desc))
    name_at = shot + 0x64F0                     # the file step's inline path (48 bytes), blank until named
    uc.mem_write(name_at, bytes(48))
    uc.mem_write(hdesc, struct.pack('<12I', 0, 0, header, 0, 0, 0, 0x20000, 0, 0, 0, 0, 0))

    def exif_run(blob):
        uc.mem_write(header, bytes(0x20000))
        uc.mem_write(header, blob)
        uc.mem_write(info, struct.pack('<II', 0, 0))
        assert call(sym['fm_xpan_head'][0], shot, info, hdesc, 0) & 0xFFFFFFFF == 0x77
        return bytes(uc.mem_read(header, len(blob)))

    def tags(out):
        o = out.find(b'Exif\x00\x00') + 6
        rd = lambda fmt, at: struct.unpack_from('<' + fmt, out, o + at)[0]
        exif = rd('I', 8 + 2 + 8)
        found = {}
        for i in range(rd('H', exif)):
            e = exif + 2 + 12 * i
            t, typ = rd('H', e), rd('H', e + 2)
            found[t] = rd('H', e + 8) if typ == 3 else rd('I', e + 8)
        return found

    band_plane = sym['fm_xpan_band_plane'][0]
    for dcrop, focal in ((1, 44), (2, 49), (3, 56), (4, 70)):
        set_rows(DIGITAL_CROP=dcrop)
        pic, win, _ = geometry(0, dcrop, 0, 7728, 5152)
        got = call(band_plane, shot + 0x2EE8)
        words = struct.unpack('<12I', uc.mem_read(got, 48))
        offset = win[1] * pitch + win[0] * 2
        assert got != shot + 0x2EE8 and words[2] == base + offset and words[9] == win[2] * 2 and words[10] == win[3]
        blob, _ = tiff_with(7728, 5152)
        t = tags(exif_run(blob))
        assert (t[0xa002], t[0xa003], t[0xa405]) == (win[2], win[3], focal), (dcrop, t)
    # MATTE alone: the window narrows, the picture stays full height; FocalLength untouched
    set_rows(MATTE=2)
    pic, win, photo = geometry(0, 0, 2, 7728, 5152)
    t = tags(exif_run(tiff_with(7728, 5152)[0]))
    assert (t[0xa002], t[0xa003], t[0xa405]) == (win[2], win[3], 35), t
    print(f'ports exif ok: DIGITAL CROP 1.25/1.4/1.6/2.0x saves its window with FocalLengthIn35mm 35 -> 44/49/56/70; '
          f'MATTE MEDIUM saves {win[2]}x{win[3]} (photo {photo[2]}x{photo[3]})')

    # ---- recipe UserComment --------------------------------------------------------------------------
    recipe = (b'{\n  "name": "Kodachrome 64",\n  "film_simulation": "Classic Chrome",\n  "dynamic_range": "DR200",\n'
              b'  "grain_roughness": "Weak",\n  "white_balance_red": 2,\n  "raw_0x1234": 7,\n  "highlight": -1\n}\n')
    text = scratch + 0x8000
    uc.mem_write(text, recipe)
    call(sym['fm_recipe_exif_set'][0], text, len(recipe))
    want = (b'Kodachrome 64 | film_simulation: Classic Chrome, dynamic_range: DR200, grain_roughness: Weak, '
            b'white_balance_red: 2, highlight: -1')
    set_rows()
    blob, at = tiff_with(7728, 4344)                              # a 16:9 shot: no crop, still commented
    out = exif_run(blob)
    assert out[at:at + 8] == b'ASCII\x00\x00\x00' and out[at + 8:at + 8 + len(want)] == want, out[at:at + 140]
    assert out[at + 8 + len(want):at + 256] == bytes(256 - 8 - len(want)) and out[at + 256:] == blob[at + 256:]
    long = b'{"name": "X", ' + b', '.join(b'"k%02d": "%s"' % (i, b'v' * 20) for i in range(20)) + b'}'
    uc.mem_write(text, long)
    call(sym['fm_recipe_exif_set'][0], text, len(long))
    out = exif_run(blob)
    body = out[at + 8:at + 256].rstrip(b'\x00')
    assert len(body) <= 248 and body.endswith(b'v' * 20) and body.startswith(b'X | k00: '), body
    print(f'ports recipe exif ok: UserComment "ASCII" + "{want[:40].decode()}..." (name, then pairs; raw_ dropped; '
          'cut at a whole pair within 248 bytes)')
    call(sym['fm_recipe_exif_set'][0], text, 0)

    # ---- RAW crop sidecar ----------------------------------------------------------------------------
    counts = lambda: tuple(u32(sym['fm_sidecar_counts'][0] + 4 * i) for i in range(5))
    uc.mem_write(sym['fm_sidecar_queued'][0], bytes(4))      # earlier sections' notes (never named)
    name_pending = (sym.get('fm_sidecar_name_pending') or sym['name_pending'])[0]   # may fold into the static
    before = counts()
    last = lambda: bytes(uc.mem_read(sym['fm_sidecar_last'][0], 64)).split(b'\x00')[0]
    named = lambda text: uc.mem_write(name_at, text.ljust(48, b'\x00'))
    set_rows(ASPECT_RATIO=2)
    exif_run(tiff_with(7728, 5152)[0])                  # shot 1: the first after power-on, path blank
    after = counts()
    assert after[0] == before[0] + 1 and after[3] == before[3], (before, after)
    call(name_pending)
    assert last() == b'', last()                          # not named until the file step runs
    named(b'A:\\DCIM\\100_FUJI\\DSCF0042.RAF')
    exif_run(tiff_with(7728, 5152)[0])                  # shot 2's hook names shot 1; its own path is stale
    assert last() == b'A:\\DCIM\\100_FUJI\\DSCF0042.RAF', last()
    call(name_pending)
    assert last() == b'A:\\DCIM\\100_FUJI\\DSCF0042.RAF', 'shot 2 named from a stale path'
    named(b'A:\\DCIM\\100_FUJI\\DSCF0043.RAF')
    assert call(sym['fm_sidecars_idle'][0]) & 0xFF == 0, 'idle right after a shot'
    call(name_pending)               # MENU: shot 2 named
    assert last() == b'A:\\DCIM\\100_FUJI\\DSCF0043.RAF', last()
    # camera run 3: the path is still blank when the next shot's Exif hook runs. The older shot must not
    # take the newer shot's name (the run-3 bug); only the newest shot of a context is named.
    uc.mem_write(sym['fm_sidecar_queued'][0], bytes(4))
    named(b'')
    exif_run(tiff_with(7728, 5152)[0])                  # shot A
    exif_run(tiff_with(7728, 5152)[0])                  # shot B: A's path never appeared
    named(b'A:\\DCIM\\100_FUJI\\DSCF0045.RAF')
    call(name_pending)                                    # a live-view frame
    entry = 64 + 64 + 8 + 8 + 16 + 4                      # struct pending: name, stale, shot, w/h, rect, named (+pad)
    entry = (entry + 7) & ~7
    q0 = sym['queue'][0] if 'queue' in sym else None
    if q0:
        a_named, b_named = (uc.mem_read(q0 + k * entry + 64 + 64 + 8 + 8 + 16, 1)[0] for k in (0, 1))
        a_name = bytes(uc.mem_read(q0, 64)).split(b'\x00')[0]
        b_name = bytes(uc.mem_read(q0 + entry, 64)).split(b'\x00')[0]
        assert not a_named and b_named and b_name.endswith(b'DSCF0045.RAF'), (a_named, a_name, b_named, b_name)
    assert last() == b'A:\\DCIM\\100_FUJI\\DSCF0045.RAF', last()
    after = counts()
    set_rows(MATTE=1)                                                # matte only: the picture is whole, no note
    exif_run(tiff_with(7728, 5152)[0])
    assert counts()[0] == after[0]
    out = scratch + 0x4000
    left, top, cw, ch = aspect_rect(2, 7728, 5152)
    n = call(sym['fm_sidecar_packet'][0], out, 7728, 5152, left | top << 32, cw | ch << 32) & 0xFFFFFFFF
    packet = bytes(uc.mem_read(out, n)).decode()
    frac = lambda a, b: '%.6f' % (a / b) if a < b else '1.000000'
    for key, value in (('CropTop', frac(top, 5152)), ('CropLeft', frac(left, 7728)),
                       ('CropBottom', frac(top + ch, 5152)), ('CropRight', frac(left + cw, 7728))):
        assert f'crs:{key}="{value}"' in packet, (key, value, packet)
    assert packet.startswith('<?xpacket begin="\ufeff"') and 'crs:HasCrop="True"' in packet and packet.endswith('<?xpacket end="w"?>\n')
    print(f'ports sidecar ok: 65:24 shots named after the file step (blank and stale paths wait); packet CropTop {frac(top, 5152)} CropBottom '
          f'{frac(top + ch, 5152)} ({n} bytes); MATTE alone notes nothing')
    set_rows()


RET = 0xD65F03C0


def ports_pixels_check(uc, call, sym, items, apply):
    """TONE and MATTE through hook B (fm_still_probe_resize, still_plane_resize stubbed w0 = 0x66)."""
    names = [name for name, _, _ in items]
    setting = lambda name: 0xE02 + names.index(name)

    def set_rows(**values):
        for name in ('LIGHT LEAKS', 'HALATION', 'GRAIN', 'FILM BORDERS', 'MATTE', 'DATE STAMP', 'VIGNETTE',
                     'HIGHLIGHT ROLLOFF', 'SPLIT TONING', 'DIGITAL CROP', 'ASPECT RATIO'):
            call(apply, setting(name), values.get(name.replace(' ', '_'), 0))

    plane, desc = 0x70000000, 0x61A00800
    if 'fm_smp_emu_rows' in sym:                  # row buffers for emulated lanes 1-2 (smp_pool.c)
        try:
            uc.mem_map(0x73000000, 0x40000)
        except UcError:
            pass
        uc.mem_write(sym['fm_smp_emu_rows'][0], struct.pack('<Q', 0x73000000))
    uc.mem_write(fw(0x2D1D914), struct.pack('<II', 0x52800CC0, RET))
    uc.ctl_remove_cache(fw(0x2D1D914), fw(0x2D1D914) + 8)

    # ---- TONE on a small (non-stock) plane: the picture plane is the whole plane -----------------------
    w, h, pitch = 512, 96, 1024
    uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * h, 0, pitch, w * 2, h, 0x3100402))

    def tone(**values):
        set_rows(**values)
        rows = b''
        for y in range(h):
            line = b''
            for x in range(0, w, 2):
                yv = 16 + (x * 220) // w                   # a luma ramp, neutral chroma
                line += bytes([yv, yv, 128, 128])
            rows += line + bytes(pitch - len(line))
        uc.mem_write(plane, rows)
        assert call(sym['fm_still_probe_resize'][0], 1, desc, 2, 3, count=400_000_000) == 0x66
        data = bytes(uc.mem_read(plane, pitch * h))
        return rows, data

    px = lambda data, x, y, c=0: data[y * pitch + (x // 2) * 4 + (c if c >= 2 else x & 1)]
    rows, data = tone()
    assert rows == data, 'TONE OFF changed the plane'
    rows, data = tone(VIGNETTE=3)
    cx, cy = w // 2, h // 2
    assert abs(px(data, cx, cy) - px(rows, cx, cy)) <= 1, 'vignette darkened the center'
    assert px(data, 0, 0) < px(rows, 0, 0) and px(data, w - 2, h - 1) < px(rows, w - 2, h - 1) - 10, 'corners not darker'
    rows, data = tone(HIGHLIGHT_ROLLOFF=2)
    # a film shoulder (tone_fx.c): unchanged below the knee (160), highlights eased into white, monotonic,
    # flatter near white than the input ramp
    ramp_in = [px(rows, x, cy) for x in range(0, w, 2)]
    ramp_out = [px(data, x, cy) for x in range(0, w, 2)]
    assert all(o == i for i, o in zip(ramp_in, ramp_out) if i <= 128), 'rolloff moved the shadows'
    assert any(o != i for i, o in zip(ramp_in, ramp_out) if i > 200), 'rolloff left the highlights'
    assert all(b >= a for a, b in zip(ramp_out, ramp_out[1:])), 'rolloff not monotonic'
    assert ramp_out[-1] - ramp_out[-20] < ramp_in[-1] - ramp_in[-20], 'rolloff not flatter near white'
    rows, data = tone(SPLIT_TONING=2)                           # TEAL/ORANGE STRONG
    sh, hl = 8, w - 40
    assert px(data, sh, cy, 2) > 128 and px(data, sh, cy, 3) < 128, ('shadows not cyan', px(data, sh, cy, 2), px(data, sh, cy, 3))
    assert px(data, hl, cy, 3) > 128 and px(data, hl, cy, 2) < 128, ('highlights not orange', px(data, hl, cy, 2), px(data, hl, cy, 3))
    for preset, name in ((7, 'PARTY FLASH WEAK'), (8, 'PARTY FLASH STRONG')):   # a green cast in the shadows (tone.c)
        rows, data = tone(SPLIT_TONING=preset)
        peak = 0
        for x in range(0, w, 2):
            i, y, cb, cr = px(rows, x, cy), px(data, x, cy), px(data, x, cy, 2) - 128, px(data, x, cy, 3) - 128
            assert y == i, (name, 'luma changed', i, y)
            if i >= 96:
                assert (cb, cr) == (0, 0), (name, 'tinted a mid-tone/highlight', i, cb, cr)
            assert cb <= 0 and cr <= 0 and -cr <= (2 if i < 12 else 4) and -cb <= 3 and -cr * 100 <= max(i, 1) * 26, (name, 'not a faint green', i, cb, cr)
            peak = min(peak, cr)
        assert peak <= -2, (name, 'no green cast', peak)
        print(f'ports tone ok: {name} shadows get a faint green (peak Cr {peak}, at most 2 codes near black), luma kept, luma 96+ untouched')
    tone_runs = struct.unpack('<I', uc.mem_read(sym['fm_tone_runs'][0], 4))[0]
    print(f'ports tone ok: VIGNETTE darkens corners only, ROLLOFF eases highlights into white (shadows kept), SPLIT TONING tints '
          f'shadows cyan / highlights orange; OFF leaves the plane ({tone_runs} runs)')

    # ---- the plane reader/writer (scratch.c): odd sizes, 4-byte (not 16) alignment, nothing past the end
    src, dst = 0x70000000, 0x71000000
    pattern = bytes((i * 7 + 3) & 0xFF for i in range(4096))
    uc.mem_write(src, pattern)
    for off, n in ((0, 4096), (4, 4092), (12, 1000), (4, 68), (8, 60), (0, 4)):
        uc.mem_write(dst, b'\xee' * 4200)
        call(sym['fm_plane_read'][0], dst + 4 * (off // 4 % 2), src + off, n)
        got = bytes(uc.mem_read(dst, 4200))
        lead = 4 * (off // 4 % 2)
        assert got[lead:lead + n] == pattern[off:off + n] and got[lead + n:] == b'\xee' * (4200 - lead - n), ('read', off, n)
        uc.mem_write(src + 8192, b'\xee' * 4200)
        call(sym['fm_plane_write'][0], src + 8192 + off, dst + lead, n)
        back = bytes(uc.mem_read(src + 8192, 4200))
        assert back[off:off + n] == pattern[off:off + n] and back[off + n:] == b'\xee' * (4200 - off - n), ('write', off, n)

    # ---- GRAIN through hook B on rows that are not whole 64-byte blocks (500 px = 1000 bytes)
    w, h, pitch = 500, 64, 1024
    uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * h, 0, pitch, w * 2, h, 0x3100402))
    base = bytearray()
    for y in range(h):
        line = b''.join(bytes([90 + (x & 31), 100 + (y & 15), 110, 150]) for x in range(0, w, 2))
        base += line + b'\x5a' * (pitch - len(line))
    base = bytes(base)
    for value in (0, 1, 4):
        set_rows(GRAIN=value)
        uc.mem_write(plane, base)
        assert call(sym['fm_still_probe_resize'][0], 1, desc, 2, 3, count=400_000_000) == 0x66
        data = bytes(uc.mem_read(plane, pitch * h))
        if not value:
            assert data == base, 'GRAIN OFF changed the plane'
            continue
        changed = 0
        for y in range(h):
            r, o2 = base[y * pitch:(y + 1) * pitch], data[y * pitch:(y + 1) * pitch]
            assert o2[w * 2:] == r[w * 2:], ('grain wrote the padding', y)
            for q in range(0, w * 2, 4):
                assert o2[q + 2:q + 4] == r[q + 2:q + 4], ('grain changed chroma', y, q)
                changed += (o2[q] != r[q]) + (o2[q + 1] != r[q + 1])
        assert changed > w * h // 2, ('grain left most luma alone', value, changed)
    set_rows()
    print('ports reader ok: 64-byte plane reads/writes exact at odd sizes and 4-byte alignment; GRAIN through '
          'them changes luma only (chroma, padding, OFF untouched) on 1000-byte rows')

    # ---- MATTE on a full S plane (3888 x 2592) --------------------------------------------------------
    w, h, pitch = 3888, 2592, 7808
    uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * h + 4096, 0, pitch, w * 2, h, 0x3100402))
    lum = lambda x, y: (x * 120 // w + (y * 37) % 101 + 8) & 0xFF   # every row differs: a row read after it
                                                                    # was overwritten shows up
    rows = bytearray(pitch * h)
    for y in range(h):
        line = bytearray(w * 2)
        for x in range(0, w, 2):
            line[x * 2:x * 2 + 4] = bytes([lum(x, y), lum(x + 1, y), 100, 160])
        rows[y * pitch:y * pitch + w * 2] = line
        rows[y * pitch + w * 2:(y + 1) * pitch] = b'\x5a' * (pitch - w * 2)
    rows = bytes(rows)
    for matte, name in ((2, 'WHITE MEDIUM'), (6, 'BLACK THICK')):
        set_rows(MATTE=matte)
        uc.mem_write(plane, rows)
        assert call(sym['fm_still_probe_resize'][0], 1, desc, 2, 3, count=4_000_000_000) == 0x66
        data = bytes(uc.mem_read(plane, pitch * h))
        pic, win, photo = geometry(0, 0, matte, w, h)
        color = bytes([255, 255, 128, 128]) if matte <= 3 else bytes([0, 0, 128, 128])
        word = lambda x, y: data[y * pitch + x * 2:y * pitch + x * 2 + 4]
        # padding and the columns outside the window keep the original
        for y in (0, h // 2, h - 1):
            assert data[y * pitch + w * 2:(y + 1) * pitch] == rows[y * pitch + w * 2:(y + 1) * pitch]
            assert data[y * pitch:y * pitch + win[0] * 2] == rows[y * pitch:y * pitch + win[0] * 2]
        # border all round, photo inside
        for y in (win[1], photo[1] - 1, photo[1] + photo[3], win[1] + win[3] - 1):
            assert all(word(x, y) == color for x in range(win[0], win[0] + win[2], 2)), (name, 'border row', y)
        for y in (photo[1], photo[1] + photo[3] // 2, photo[1] + photo[3] - 1):
            assert word(win[0], y) == color and word(photo[0] - 2, y) == color, (name, 'left border', y)
            assert word(photo[0] + photo[2], y) == color and word(win[0] + win[2] - 2, y) == color, (name, 'right border', y)
        # the photo is the picture scaled, bit-exact against matte.c's arithmetic, in EVERY photo row
        # (the single in-place pass must read each source row before overwriting it)
        lerp = lambda a, b, f: (a * (256 - f) + b * f + 128) >> 8
        step = (w << 16) // photo[2]
        vstep = (h << 16) // photo[3]
        cols = [0, 2, photo[2] // 3 & ~1, photo[2] // 2 & ~1, photo[2] - 2]
        for j in range(photo[3]):
            ys = max(0, (vstep >> 1) - 32768 + j * vstep)
            ya, fy = ys >> 16, (ys >> 8) & 255
            yb = min(ya + 1, h - 1)
            for x in cols:
                xs = max(0, (step >> 1) - 32768 + x * step)
                i, fx = xs >> 16, (xs >> 8) & 255
                i1 = min(i + 1, w - 1)
                want = lerp(lerp(lum(i, ya), lum(i1, ya), fx), lerp(lum(i, yb), lum(i1, yb), fx), fy)
                at = (photo[1] + j) * pitch + ((photo[0] + x) // 2) * 4 + ((photo[0] + x) & 1)
                assert data[at] == want, (name, 'photo row', j, 'col', x, data[at], want)
            assert data[(photo[1] + j) * pitch + (photo[0] // 2) * 4 + 2:(photo[1] + j) * pitch + (photo[0] // 2) * 4 + 4] == bytes([100, 160]), 'chroma'
    set_rows()
    print(f'ports matte ok: S plane, WHITE MEDIUM and BLACK THICK: even border all round the saved window, '
          f'outside columns and padding untouched, every photo row bit-exact (one in-place pass)')

    # ---- EQUALITY: single-pass GRAIN+TONE must be byte-identical to sequential grain-then-tone ---------
    # grain's seed is pinned so the two paths get the same noise; matte (own pass) rides on top unchanged.
    seed_sym = sym['fm_grain_seed_override'][0]
    pic_plane, grain_apply, tone_apply = sym['fm_xpan_picture_plane'][0], sym['fm_grain_apply'][0], sym['fm_tone_apply'][0]
    merged, matte_apply = sym['fm_grain_tone_merged'][0], sym['fm_matte_apply'][0]

    def make_plane(w, h, pitch):
        uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * h + 4096, 0, pitch, w * 2, h, 0x3100402))
        rows = bytearray(pitch * h)
        for y in range(h):
            line = bytearray(w * 2)
            for x in range(0, w, 2):
                g = (x * 200 // w + y) & 0xFF
                line[x * 2:x * 2 + 4] = bytes([g, (g + 90) & 0xFF, 96 + (y & 31), 150 - (x & 31)])
            rows[y * pitch:y * pitch + w * 2] = line
            rows[y * pitch + w * 2:(y + 1) * pitch] = b'\x5a' * (pitch - w * 2)
        return bytes(rows)

    def run(src, w, h, pitch, do_merge, with_matte, budget, **rowvals):
        set_rows(GRAIN=3, VIGNETTE=3, HIGHLIGHT_ROLLOFF=2, SPLIT_TONING=2, **rowvals)
        uc.mem_write(plane, src)
        pic = call(pic_plane, desc)
        if do_merge:
            assert call(merged, desc, pic, count=budget) & 0xFF == 1, ('merge did not run', rowvals)
        else:
            call(grain_apply, desc, count=budget)
            call(tone_apply, pic, count=budget)
        if with_matte:
            call(matte_apply, desc, count=budget)
        return bytes(uc.mem_read(plane, pitch * h))

    uc.mem_write(seed_sym, struct.pack('<I', 0x9E3779B1))
    # (1) whole-frame picture (no crop): pic_top = 0, pic_left = 0
    w, h, pitch = 512, 96, 1024
    s1 = make_plane(w, h, pitch)
    assert run(s1, w, h, pitch, False, False, 40_000_000) == run(s1, w, h, pitch, True, False, 40_000_000), \
        'merge != sequential (whole-frame picture)'
    # (2) cropped picture (DIGITAL CROP): pic_left/top != 0, tone on a sub-rectangle
    assert run(s1, w, h, pitch, False, False, 40_000_000, DIGITAL_CROP=2) == \
           run(s1, w, h, pitch, True, False, 40_000_000, DIGITAL_CROP=2), 'merge != sequential (cropped picture)'
    # (2b) the merged pass split into lanes (smp_pool.c emulation: 3 lanes, own buffers, chunks last to first)
    emu = sym['fm_smp_emulate'][0]
    uc.mem_write(emu, struct.pack('<I', 1))
    lanes_whole = run(s1, w, h, pitch, True, False, 40_000_000)
    lanes_crop = run(s1, w, h, pitch, True, False, 40_000_000, DIGITAL_CROP=2)
    uc.mem_write(emu, bytes(4))
    assert lanes_whole == run(s1, w, h, pitch, False, False, 40_000_000), 'merge in lanes != sequential (whole frame)'
    assert lanes_crop == run(s1, w, h, pitch, False, False, 40_000_000, DIGITAL_CROP=2), \
        'merge in lanes != sequential (cropped picture)'
    # (3) a full S plane with DIGITAL CROP + MATTE: matte runs as its own pass on the merged output
    w, h, pitch = 3888, 2592, 7808
    s3 = make_plane(w, h, pitch)
    assert run(s3, w, h, pitch, False, True, 4_000_000_000, DIGITAL_CROP=2, MATTE=2) == \
           run(s3, w, h, pitch, True, True, 4_000_000_000, DIGITAL_CROP=2, MATTE=2), \
        'merge+matte != sequential grain+tone+matte'
    # (3b) the same with every pass split into lanes: matte in its order-safe bands, chunks last to first
    uc.mem_write(emu, struct.pack('<I', 1))
    lanes3 = run(s3, w, h, pitch, True, True, 4_000_000_000, DIGITAL_CROP=2, MATTE=2)
    lanes3b = run(s3, w, h, pitch, True, True, 4_000_000_000, MATTE=6)
    uc.mem_write(emu, bytes(4))
    assert lanes3 == run(s3, w, h, pitch, True, True, 4_000_000_000, DIGITAL_CROP=2, MATTE=2), \
        'merge+matte in lanes != one lane (DIGITAL CROP + WHITE MEDIUM)'
    assert lanes3b == run(s3, w, h, pitch, True, True, 4_000_000_000, MATTE=6), 'matte in lanes != one lane (BLACK THICK)'
    uc.mem_write(seed_sym, bytes(4))               # back to the per-shot timer seed
    set_rows()
    print('ports merge ok: single-pass grain+tone BYTE-IDENTICAL to sequential grain-then-tone '
          '(whole-frame + cropped picture, also split into 3 lanes in reverse chunk order, MATTE in lanes too; MATTE as its own pass on the merged output)')

    if 'fm_lut_apply' in sym:
        lut_check(uc, call, sym, apply, setting, desc, plane)
    if 'fm_lutfilm_show' in sym:
        lutfilm_check(uc, call, sym, apply, setting, HOOK_WORDS)
    if os.environ.get('FX_PROFILE') and 'fm_lut_apply' in sym:
        fx_profile(uc, call, sym, apply, setting, set_rows, desc, plane)


def lut_check(uc, call, sym, apply, setting, desc, plane):
    """LUT (lut.c) through hook B: the ARM kernel bit-exact to tools/lut/xlut.py's camera_row, identity a
    no-op, a bad file refused (plane untouched), OFF never reads the plane."""
    import os
    import sys
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'lut'))
    import xlut

    table = sym['fm_lut'][0]
    w, h, pitch = 512, 48, 1040
    uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * h, 0, pitch, w * 2, h, 0x3100402))
    src = bytearray(pitch * h)
    for y in range(h):
        for x in range(0, w, 2):
            k = y * pitch + x * 2
            if x % 64 < 16:                       # flat runs (the kernel's repeat path)
                src[k:k + 4] = bytes([90 + y, 90 + y, 128, 128])
            else:                                 # every luma/chroma mix, unequal pair lumas
                src[k:k + 4] = bytes([(x * 7 + y * 13) & 255, (x * 5 + y * 3 + 40) & 255,
                                      (x * 3 + y * 29) & 255, (x * 11 + y * 17 + 90) & 255])
        src[y * pitch + w * 2:(y + 1) * pitch] = b'\x5a' * (pitch - w * 2)
    src = bytes(src)

    def shot(slot, blob):
        if blob is not None:
            uc.mem_write(table, blob)                     # the file image (no card in the emulator)
        card_quiet(uc, sym)                               # a pick between shots, the card idle
        call(apply, setting('LUT'), 0)
        call(apply, setting('LUT'), slot)                 # the menu row loads and validates it
        ok = struct.unpack('<I', uc.mem_read(sym['fm_lut_ready'][0], 4))[0] == slot if slot else None
        uc.mem_write(plane, src)
        assert call(sym['fm_still_probe_resize'][0], 1, desc, 2, 3, count=600_000_000) == 0x66
        return ok, bytes(uc.mem_read(plane, pitch * h))

    def expect(nodes):
        out = bytearray(src)
        for y in range(h):
            out[y * pitch:y * pitch + w * 2] = xlut.camera_row(nodes, src[y * pitch:y * pitch + w * 2])
        return bytes(out)

    ok, data = shot(0, None)
    assert data == src, 'LUT OFF changed the plane'
    ident = xlut.build_nodes(xlut.make_cube(17, xlut.SAMPLES['identity'], 'identity'))
    ok, data = shot(1, xlut.pack(ident, 'identity'))
    assert ok and data == src, ('identity LUT changed the plane', ok)
    for slot, name in ((3, 'teal-orange'), (7, 'mono-red')):
        nodes = xlut.build_nodes(xlut.make_cube(33, xlut.SAMPLES[name], name))
        ok, data = shot(slot, xlut.pack(nodes, name))
        want = expect(nodes)
        assert ok, (name, 'LUT refused')
        assert data != src, (name, 'LUT did nothing')
        bad = [i for i in range(len(want)) if data[i] != want[i]]
        assert not bad, (name, 'ARM != xlut.camera_row', len(bad), bad[:4])
    # the pass split into lanes (smp_pool.c emulation: 3 lanes, own row buffers, chunks last to first)
    uc.mem_write(sym['fm_smp_emulate'][0], struct.pack('<I', 1))
    ok, data = shot(7, xlut.pack(nodes, 'lanes'))
    uc.mem_write(sym['fm_smp_emulate'][0], bytes(4))
    assert ok and data == expect(nodes), 'LUT in lanes (reverse chunk order, a row buffer per lane) != xlut'
    blob = bytearray(xlut.pack(nodes, 'corrupt'))
    blob[100] ^= 1
    ok, data = shot(2, bytes(blob))
    assert not ok and data == src, ('a corrupt LUT was used', ok)
    if os.environ.get('LUT_PROFILE'):
        from unicorn import UC_HOOK_CODE
        import random
        rnd = random.Random(3)
        photo = bytearray(src)                     # smooth gradients + mild noise, like a photo
        for y in range(h):
            for x in range(0, w, 2):
                k = y * pitch + x * 2
                base = 60 + (x * 140) // w + y
                n = lambda: rnd.randrange(-3, 4)
                photo[k:k + 4] = bytes([min(255, max(0, base + n())), min(255, max(0, base + n())),
                                        min(255, max(0, 110 + y // 2 + n())), min(255, max(0, 150 - x // 8 + n()))])
        src = bytes(photo)
        ranges = {}
        for name in ('fm_lut_apply', 'fm_plane_read', 'fm_plane_write', 'fm_scratch_cache'):
            a, size = sym[name][0], sym[name][1]
            ranges[name] = (a, a + size)
        counts = dict.fromkeys(ranges, 0)
        counts['other'] = 0
        def hook(uc_, addr, size, _):
            for k, (a, b) in ranges.items():
                if a <= addr < b:
                    counts[k] += 1
                    return
            counts['other'] += 1
        hk = uc.hook_add(UC_HOOK_CODE, hook)
        shot(3, xlut.pack(xlut.build_nodes(xlut.make_cube(33, xlut.SAMPLES['teal-orange'], 't')), 't'))
        uc.hook_del(hk)
        pairs = w * h // 2
        print('LUT PROFILE per pair:', {k: round(v / pairs, 2) for k, v in counts.items()})
    ok, data = shot(3, xlut.pack(nodes, 'again'))         # one more graded shot, then the report
    runs = struct.unpack('<I', uc.mem_read(sym['fm_lut_runs'][0], 4))[0]
    if 'fm_lut_report' in sym:                            # LUTTIME timing report compiles only under FM_DIAG
        n = call(sym['fm_lut_report'][0], 0x71000000, 640) & 0xFFFFFFFF
        text = bytes(uc.mem_read(0x71000000, n)).decode('ascii')
        lines = text.split('\r\n')
        assert n and lines[0].startswith('LUT timing (us)') and lines[1].split()[1] == f'{w}x{h}', ('LUTTIME.TXT', text)
        assert call(sym['fm_lut_report'][0], 0x71000000, 640) & 0xFFFFFFFF == 0, 'report repeated with no new shots'
    call(apply, setting('LUT'), 0)
    print(f'ports lut ok: OFF and identity leave the plane, teal-orange / mono-red BIT-EXACT to xlut.camera_row '
          f'(flat runs, unequal pair lumas, row padding untouched), split into 3 lanes in reverse chunk order bit-exact, corrupt file refused, LUTTIME.TXT report once per new shot ({runs} runs)')



def lutfilm_check(uc, call, sym, apply, setting, words=()):
    """LUT FILMS (lutfilm.c): a FILM file goes into table 2 and its log encoding into curve 9 (index 14's
    curve), both still buffers are repacked with the stock packer (run here from the firmware image); a corrupt
    file and "no LUT film" put NOSTALGIC NEG's own table back byte for byte; the job copy moves index 12 to 14
    only while a LUT film is shown."""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'lut'))
    import film
    import xlut

    TABLE2, CURVE9, BUF_PLAIN, BUF_TONED = 0x1bf1b20, 0x1bc8ce8 + 76 * 9, 0x4ba5e08, 0x4ba5e28
    HEAP, BUFS, FILM = 0x7C000000, 0x7C100000, film.FILE_BYTES
    for base, size in ((HEAP, 0x30000), (BUFS, 0x20000)):
        uc.mem_map(base, size)
    try:
        uc.mem_map(0x4BA5000, 0x1000)
    except UcError:
        pass
    stock_table, stock_curve9 = bytes(uc.mem_read(TABLE2, film.TABLE_BYTES)), bytes(uc.mem_read(CURVE9, 76))
    plain, toned = BUFS, BUFS + 0x10000
    uc.mem_write(plain, b'\xa5' * film.TABLE_BYTES)
    uc.mem_write(toned, b'\x5a' * film.TABLE_BYTES)
    uc.mem_write(BUF_PLAIN, struct.pack('<Q', plain))
    uc.mem_write(BUF_TONED, struct.pack('<Q', toned))
    uc.mem_write(sym['fm_film_mem'][0], struct.pack('<Q', HEAP))
    r32 = lambda name: struct.unpack('<I', uc.mem_read(sym[name][0], 4))[0]

    def show(k, blob=None):
        if blob is not None:
            uc.mem_write(HEAP + FILM, blob)                   # the file image (no card in the emulator)
        card_quiet(uc, sym)
        call(sym['fm_lutfilm_show'][0], k & 0xffffffffffffffff, count=400_000_000)
        return r32('fm_film_status')

    def state():
        return (bytes(uc.mem_read(TABLE2, film.TABLE_BYTES)), bytes(uc.mem_read(CURVE9, 76)),
                bytes(uc.mem_read(plain, film.TABLE_BYTES)), bytes(uc.mem_read(toned, film.TABLE_BYTES)))

    teal = film.pack(film.build_table(film.cube_fn(xlut.make_cube(33, xlut.SAMPLES['teal-orange'], 't'))))
    assert show(2, teal) == 1, ('LUT row not applied', r32('fm_film_status'))
    assert r32('fm_film_count') == 8, 'emulator: all eight rows'
    t2, c9, p, q = state()
    assert t2 == teal[film.TABLE_AT:], "table 2 is not the file's"
    assert c9[:4] == stock_curve9[:4] and c9[4:] == teal[16 + 4:16 + 76], 'curve 9 is not the log encoding (id kept)'
    assert p == q and p != b'\xa5' * film.TABLE_BYTES, 'still buffers not repacked (or differ)'
    lut_packed = p
    assert show(-1) == 0, 'NOSTALGIC NEG status'
    t2, c9, p, q = state()
    assert t2 == stock_table and p == q and p != lut_packed, "NOSTALGIC NEG's table not back"
    stock_packed = p
    bad = bytearray(teal)
    bad[5000] ^= 1
    assert show(3, bytes(bad)) == 3, ('corrupt file not refused', r32('fm_film_status'))
    assert state()[0] == stock_table and state()[2] == stock_packed, 'a refused file changed table 2'
    # The job copy (image task): a stub copies src+0x158 to dst+0x130, as the firmware function does.
    copy_sites = [w for w in words if w.get('name') == 'fm_film_copy']
    assert len(copy_sites) == 4, 'four job-copy hooks'
    num = lambda v: v if isinstance(v, int) else int(v, 16)
    site, old = num(copy_sites[0]['address']), num(copy_sites[0]['old'])
    off = old & 0x3ffffff
    fn = site + 4 * (off - (1 << 26) if off & 0x2000000 else off)
    try:
        uc.mem_map(fn & ~0xFFF, 0x1000)
    except UcError:
        pass
    uc.mem_write(fn, struct.pack('<III', 0xb9415822, 0xb9013002, 0xd65f03c0))   # ldr w2,[x1,#0x158]; str w2,[x0,#0x130]; ret
    ctx, src = BUFS + 0x1f000, BUFS + 0x1f800
    uc.mem_write(src + 0x158, struct.pack('<I', 12))

    def copied():
        call(sym['fm_film_copy'][0], ctx, src, count=100_000)
        return struct.unpack('<I', uc.mem_read(ctx + 0x130, 4))[0]

    assert copied() == 12, 'NOSTALGIC NEG job moved with no LUT film shown'
    assert show(2, teal) == 1 and copied() == 14 and r32('fm_film_routed') == 1, 'LUT film job not moved to 14'
    uc.mem_write(src + 0x158, struct.pack('<I', 3))
    assert copied() == 3, 'another film moved'
    assert show(-1) == 0 and state()[0] == stock_table
    uc.mem_write(src + 0x158, struct.pack('<I', 12))
    assert copied() == 12, 'job moved after the LUT film was left'
    # The rows' icon fields (filmicon.c words left on by emu_mod_menu): names -> icons, and back when lost.
    if 'fm_lutfilm_icons' in sym and struct.unpack('<I', uc.mem_read(sym['fm_icon_applied'][0], 4))[0]:
        node = 0x1831118
        rows, recs = struct.unpack('<QQ', uc.mem_read(node + 0x20, 16))
        keys = [struct.unpack('<i', uc.mem_read(rows + 16 * k, 4))[0] for k in range(40)]
        first = keys.index(27)
        field = lambda k, at: struct.unpack('<Q', uc.mem_read(recs + 0x60 * (first + k) + at, 8))[0]
        assert field(0, 0x08) == 0x1421 and field(1, 0x20) == 0x1422, 'card: the names in the icon fields'
        call(sym['fm_lutfilm_icons'][0], count=50_000_000)
        assert field(0, 0x08) == 0xFF00111B and field(0, 0x20) == 0xFF00111C and field(7, 0x30) == 0xFF001131, \
            [hex(field(0, 0x08)), hex(field(0, 0x20)), hex(field(7, 0x30))]
        assert field(0, 0x10) == 0x1421, 'the name stays'
        uc.mem_write(0x5255374, struct.pack('<I', 0))          # section 6 reloaded mid-way: a foreign word
        call(sym['fm_lutfilm_icons'][0], count=50_000_000)
        assert field(0, 0x08) == 0x1421 and field(7, 0x30) == 0x1428 + 1, 'fields not back to the names'
        uc.mem_write(0x5255374, struct.pack('<I', 0x929FFFE1))
        call(sym['fm_lutfilm_icons'][0], count=50_000_000)
        assert field(3, 0x20) == 0xFF001125, 'icons not back'
        print('ports lutfilm icons ok: the rows take their icons once filmicon.c is in, the names when it is lost')
    print('ports lutfilm ok: LUT FILMS row -> table 2 + curve 9 log encoding, both still buffers repacked (stock '
          'packer); corrupt file refused; NOSTALGIC NEG table back byte for byte; job copy 12 -> 14 only while a '
          'LUT film is shown')


def fx_profile(uc, call, sym, apply, setting, set_rows, desc, plane):
    """FX_PROFILE=1: instructions and plane bytes read per pixel for each hook-B effect, all heavy effects on,
    on a 3:2 photo-like plane. Instruction counts come from basic-block sizes (one count per block run)."""
    import random
    import sys
    from unicorn import UC_HOOK_BLOCK
    from unicorn.arm64_const import UC_ARM64_REG_W0, UC_ARM64_REG_W1, UC_ARM64_REG_X2
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'lut'))
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'trace'))
    import xlut
    import fmtrace
    names = fmtrace.event_names()
    EV_FX, EV_DONE = names.index('FX'), names.index('FX_DONE')
    fx_names = {1: 'JPEG', 2: 'LUT', 3: 'HALATION', 4: 'LEAKS', 5: 'GRAIN+TONE', 6: 'GRAIN', 7: 'TONE', 8: 'MATTE',
                9: 'BORDERS', 10: 'STAMP', 11: 'stock resize'}
    w, h = int(os.environ.get('FX_W', 384)), int(os.environ.get('FX_H', 256))
    pitch = w * 2 + 64
    rnd = random.Random(5)
    src = bytearray(pitch * h)
    for y in range(h):
        for x in range(0, w, 2):
            k = y * pitch + x * 2
            base = 30 + (x * 180) // w + (y * 30) // h
            if (x - w // 3) ** 2 + (y - h // 3) ** 2 < (h // 8) ** 2:
                base = 250                                 # a bright spot for halation
            n = lambda: rnd.randrange(-4, 5)
            src[k:k + 4] = bytes([min(255, max(0, base + n())), min(255, max(0, base + n())),
                                  min(255, max(0, 110 + (y * 40) // h + n())), min(255, max(0, 150 - (x * 30) // w + n()))])
    uc.mem_write(desc, struct.pack('<12I', 0, 0, plane, 0, 0, 0, pitch * h + 4096, 0, pitch, w * 2, h, 0x3100402))
    uc.mem_write(sym['fm_lut'][0], xlut.pack(xlut.build_nodes(xlut.make_cube(33, xlut.SAMPLES['teal-orange'], 't')), 't'))
    card_quiet(uc, sym)
    call(apply, setting('LUT'), 0)
    call(apply, setting('LUT'), 3)
    set_rows(LIGHT_LEAKS=4, HALATION=2, GRAIN=3, SPLIT_TONING=2, FILM_BORDERS=1, MATTE=2)
    uc.mem_write(plane, bytes(src))
    trace_at, read_at = sym['fm_trace'][0], sym['fm_plane_read'][0]
    st = {'n': 0, 'cur': None, 'start': 0, 'rd': 0}
    out = []
    def block(uc_, addr, size, _):
        st['n'] += size // 4
        if addr == read_at:
            st['rd'] += uc_.reg_read(UC_ARM64_REG_X2) & 0xFFFFFFFF
        elif addr == trace_at:
            ev, fx = uc_.reg_read(UC_ARM64_REG_W0), uc_.reg_read(UC_ARM64_REG_W1)
            if ev == EV_FX:
                st['cur'], st['start'], st['rd'] = fx, st['n'], 0
            elif ev == EV_DONE and st['cur'] == fx:
                out.append((fx_names.get(fx, fx), st['n'] - st['start'], st['rd']))
                st['cur'] = None
    hk = uc.hook_add(UC_HOOK_BLOCK, block)
    uc.ctl_flush_tb()                                  # already-translated code would skip the new hook
    assert call(sym['fm_still_probe_resize'][0], 1, desc, 2, 3, count=4_000_000_000) == 0x66
    uc.hook_del(hk)
    uc.ctl_flush_tb()
    set_rows()
    call(apply, setting('LUT'), 0)
    px = w * h
    print(f'FX PROFILE {w}x{h} ({px} px), instructions per pixel and plane bytes read per pixel:')
    for name, n, rd in out:
        if n > 1000:
            print(f'  {name:<14} {n / px:8.1f} instr/px   {rd / px:5.2f} B read/px')
    print(f'  total          {sum(n for _, n, _ in out) / px:8.1f} instr/px')


def card_signal_check(uc, call, sym):
    """Card guard (trace.c): after a still, busy until a slot's free count changes after the last still step
    and settles FM_CARD_SETTLE_MS; a change before the step does not count; no change: the 10 s cap."""
    if 'fm_card_busy_at' not in sym:
        return
    base = sym['fm_trace_log'][0]
    hz = struct.unpack('<Q', uc.mem_read(sym['fm_clock_hz'][0], 8))[0] or 10_000_000
    ms = hz // 1000
    busy = lambda t: call(sym['fm_card_busy_at'][0], t) & 0xFF == 1
    changed = lambda t: uc.mem_write(sym['fm_card_free_changed'][0], struct.pack('<Q', t))
    def still(t):
        uc.mem_write(base + fmtrace.OFFSET['still_depth'], bytes(4))
        uc.mem_write(base + fmtrace.OFFSET['still_last'], struct.pack('<Q', t))
    T = 5_000_000_000
    changed(T - 50 * ms)                           # a change before the still step: not this photo
    still(T)
    assert busy(T + 1 * ms) and busy(T + 2000 * ms), 'released with no change after the still'
    changed(T + 400 * ms)                          # the file reached the card
    assert busy(T + 900 * ms) and busy(T + 1399 * ms), 'released before the count settled'
    assert not busy(T + 1400 * ms) and not busy(T + 1500 * ms), 'not released 1 s after the change'
    uc.mem_write(base + fmtrace.OFFSET['still_depth'], struct.pack('<I', 1))
    assert busy(T + 1600 * ms), 'not busy while a still is processed'
    T2 = T + 20_000 * ms
    still(T2)                                      # the next photo, no change seen: the 10 s cap
    assert busy(T2 + 100 * ms) and busy(T2 + 9_999 * ms) and not busy(T2 + 10_000 * ms), '10 s cap'
    T3 = T2 + 20_000 * ms
    still(T3)                                      # RAW then JPEG: a second change restarts the settle
    changed(T3 + 300 * ms)
    changed(T3 + 1_200 * ms)
    assert busy(T3 + 1_500 * ms) and not busy(T3 + 2_200 * ms), 'second file did not restart the settle'
    # The case that was actually measured on an X-E5 (2026-12-08): the two files land further apart than
    # the settle, so the guard releases between them --
    #   CARD_FREE 19.948 -> CARD_SAVED 20.954 -> CARD_FREE again 21.205
    # A change after the window latched must re-arm it, or a deferred write starts while the second file
    # is still being written.
    T4 = T3 + 20_000 * ms
    still(T4)
    changed(T4 + 300 * ms)
    assert not busy(T4 + 1_400 * ms), 'first file should settle and release'
    changed(T4 + 1_500 * ms)                       # the second file, 100 ms after the release
    assert busy(T4 + 1_600 * ms) and busy(T4 + 2_400 * ms), \
        'a file landing after the release must re-arm the guard'
    assert not busy(T4 + 2_600 * ms), 'the re-armed window must settle again'
    card_quiet(uc, sym)
    print('card signal ok: busy until the free count changes after the still and settles 1 s (a second file '
          'restarts it, also when it lands after the release; an earlier change does not count), 10 s cap')


def trace_check(uc, call, sym, fs_opens):
    """Hang trace + card guard (trace.c). fs_opens() counts calls of the stock file-open wrapper."""
    base, size = sym['fm_trace_log']
    u32 = lambda field: struct.unpack('<I', uc.mem_read(base + fmtrace.OFFSET[field], 4))[0]
    put32 = lambda field, v: uc.mem_write(base + fmtrace.OFFSET[field], struct.pack('<I', v))
    blob = lambda: bytes(uc.mem_read(base, size))
    h, rows = fmtrace.parse(blob())
    assert size == fmtrace.size(h['entries']), ('fm_trace_log layout differs from fmtrace.py', size)
    # The earlier checks ran whole shots through hooks B and A: every step logged its begin and its end.
    events = {r['event'] for r in rows}
    assert {'STILL_IN', 'STILL_OUT', 'FX', 'FX_DONE'} <= events, sorted(events)
    assert h['still_depth'] == 0 and not fmtrace.open_spans(rows), fmtrace.open_spans(rows)
    fx = {r['a'] for r in rows if r['event'] == 'FX_DONE'}
    assert {1, 2, 11} <= fx, fx                     # JPEG, LUT, stock resize at least

    # Burst: a still whose previous still is still in its encode hook gets no effects, only the stock resize.
    put32('still_depth', 1)
    first = u32('next')
    assert call(sym['fm_still_probe_resize'][0], 1, 0, 2, 3) == 0x66
    h, rows = fmtrace.parse(blob())
    new = [r['event'] for r in rows if r['seq'] > first]
    assert 'FX_SKIPPED' in new and [r['a'] for r in rows if r['seq'] > first and r['event'] == 'FX'] == [11], new
    assert u32('still_depth') == 1, u32('still_depth')
    put32('still_depth', 0)

    # Card guard: a still in progress postpones a menu-side save; once quiet the flush writes it.
    card_quiet(uc, sym)
    put32('deferred', 0)
    put32('still_depth', 1)                         # hook B entered, not left
    assert call(sym['fm_card_busy'][0]) & 0xFF == 1
    before = fs_opens()
    call(sym['fm_ratio_save'][0])                   # ASPECT RATIO CUSTOM edit while the still is saved
    assert fs_opens() == before, 'ratio file opened while a still was in progress'
    assert u32('deferred') == 1 << 2, hex(u32('deferred'))          # FM_CARD_RATIO
    call(sym['fm_card_flush'][0])
    assert fs_opens() == before and u32('deferred') == 1 << 2, 'flushed while still busy'
    put32('still_depth', 0)
    assert call(sym['fm_card_busy'][0]) & 0xFF == 0
    try:                                            # stock UI words: ui_mode 0x25F4F18, pending 0x25F4F24
        uc.mem_map(0x25F4000, 0x1000)
    except UcError:
        pass
    for mode, pending, why in ((4, 0, 'in playback'), (3, 4, 'with a screen change pending')):
        uc.mem_write(0x25F4F18, struct.pack('<I', mode)); uc.mem_write(0x25F4F24, struct.pack('<I', pending))
        call(sym['fm_card_flush'][0])
        assert fs_opens() == before and u32('deferred') == 1 << 2, 'postponed save written ' + why
    uc.mem_write(0x25F4F18, struct.pack('<I', 3)); uc.mem_write(0x25F4F24, struct.pack('<I', 0))
    call(sym['fm_card_flush'][0])
    assert fs_opens() > before, 'postponed ratio save never written'
    assert u32('deferred') == 0
    h, rows = fmtrace.parse(blob())
    names = [r['event'] for r in rows]
    defer = len(names) - 1 - names[::-1].index('CARD_DEFER')
    after = names[defer:]                           # postponed -> (busy flush did nothing) -> flushed -> written
    assert after.index('CARD_FLUSH') < after.index('FS_OPEN') < after.index('FS_OPEN_DONE'), after
    if os.environ.get('FMTRACE_SAVE'):              # keep the ring for tools/trace/read_trace.py --dump
        open(os.environ['FMTRACE_SAVE'], 'wb').write(blob())
    lines = []
    fmtrace.report(h, rows, lines.append)           # the host report decodes this build's ring
    assert any('CARD_FLUSH' in line and 'ratio' in line for line in lines), lines[-20:]
    print(f'trace ok: {h["next"]} events, every still step closed (FX {sorted(fx)}); a ratio save during a '
          f'still waits ({fs_opens() - before} file opens after it), flushed once quiet; ring decodes')
