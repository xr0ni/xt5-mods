"""Tests for the CINE engine (mod/xt5-setup-category/cine.c) against the float model (cine_ref.py).

    PY=python3    # with numpy and Pillow; a host `cc` and `clang` (aarch64 target) on PATH
    $PY tools/cine/test_cine.py              synthetic tests, then each photo in its own memory-capped scope
    $PY tools/cine/test_cine.py synthetic    synthetic tests only (small frames, safe anywhere)
    $PY tools/cine/test_cine.py photo NAME   one photo (run it inside systemd-run, see PHOTO_SCOPE)

Photos are not in the repository. CINE_FRAMES names a folder of camera JPEGs (NAME.JPG, full size) and
CINE_PHOTOS the names to test (space separated; default every *.JPG there); without CINE_FRAMES only the
synthetic tests run. Photo tests work at HALF resolution only (3864 x 2576, cell 12, step 3): full-resolution
float renders need several GB. They save the C engine's output to CINE_PREVIEWS (default build/cine/previews).
"""
import os
import shutil
import subprocess
import sys
import time

# numpy madvises big arrays for transparent hugepages; with THP defrag=madvise that means synchronous
# compaction, which systemd-oomd reads as memory pressure and answers by killing the session. Set before numpy loads;
# the photo subprocesses inherit it.
os.environ.setdefault('NUMPY_MADVISE_HUGEPAGE', '0')

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cine_host  # noqa: E402
import cine_ref as ref  # noqa: E402

FRAMES = os.environ.get('CINE_FRAMES', '')
PREVIEW_DIR = os.environ.get('CINE_PREVIEWS') or os.path.join(cine_host.OUT_DIR, 'previews')


def _photos():
    if os.environ.get('CINE_PHOTOS'):
        return tuple(os.environ['CINE_PHOTOS'].split())
    if not FRAMES or not os.path.isdir(FRAMES):
        return ()
    return tuple(sorted(n[:-4] for n in os.listdir(FRAMES) if n.upper().endswith('.JPG')))


PHOTOS = _photos()
# Each photo runs in its own memory-capped scope where systemd-run is available.
PHOTO_SCOPE = (['systemd-run', '--user', '--scope', '--quiet', '-p', 'MemoryMax=3G', '-p', 'MemorySwapMax=0', 'nice']
               if shutil.which('systemd-run') else [])
TIER_NAME = {1: 'light', 2: 'medium', 3: 'strong'}
HALF = dict(cell=12, step=3)

_engine = None


def engine():
    global _engine
    if _engine is None:
        _engine = cine_host.Engine()
    return _engine


# ---------------------------------------------------------------- helpers

def frame(y, cb=None, cr=None):
    y = np.asarray(y, dtype=np.uint8)
    h, w = y.shape
    cb = np.full((h, w // 2), 128, np.uint8) if cb is None else cb
    cr = np.full((h, w // 2), 128, np.uint8) if cr is None else cr
    return ref.pack(y, cb, cr)


def lamps(h, w, spots, background=30):
    yy, xx = np.mgrid[0:h, 0:w]
    y = np.full((h, w), background, np.uint8)
    for cy, cx, r in spots:
        y[(yy - cy) ** 2 + (xx - cx) ** 2 <= r * r] = 255
    return frame(y)


def red_plane(packed):
    y, _, cr = ref.unpack(packed)
    return np.clip(np.floor(y + 1.402 * (np.repeat(cr, 2, axis=1).astype(np.float64) - 128) + 0.5), 0, 255)


def rgb_planes(packed):
    y, cb, cr = ref.unpack(packed)
    y = y.astype(np.float64)
    cb = np.repeat(cb, 2, axis=1).astype(np.float64) - 128
    cr = np.repeat(cr, 2, axis=1).astype(np.float64) - 128
    return [np.clip(np.floor(v + 0.5), 0, 255) for v in
            (y + 1.402 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.772 * cb)]


def compare(inp, r_out, touched, c_out):
    """Diff stats of C vs reference over the pixels the reference changed, plus the untouched check."""
    yi, cbi, cri = ref.unpack(inp)
    yr, cbr, crr = ref.unpack(r_out)
    yc, cbc, crc = ref.unpack(c_out)
    word_changed = r_out != inp
    pix_changed = (yr != yi) | np.repeat(word_changed, 2, axis=1)
    stats = {'changed_px': int(pix_changed.sum())}
    if pix_changed.any():
        for name, a, b, mask in (('Y', yr, yc, pix_changed), ('Cb', cbr, cbc, word_changed),
                                 ('Cr', crr, crc, word_changed)):
            d = np.abs(a.astype(np.int16) - b.astype(np.int16))[mask]
            stats[name] = (float(d.mean()), float(np.percentile(d, 99.9)), int(d.max()))
        for name, a, b in zip('RGB', rgb_planes(r_out), rgb_planes(c_out)):
            d = np.abs(a - b)[pix_changed]
            stats[name] = (float(d.mean()), float(np.percentile(d, 99.9)), int(d.max()))
    # Untouched by the reference (h <= tau) must be byte-identical in C: Y per pixel, chroma per word.
    word_untouched = ~(touched[:, 0::2] | touched[:, 1::2])
    stats['untouched_violations'] = int(((yc != yi) & ~touched).sum() +
                                        ((c_out >> 16 != inp >> 16) & word_untouched).sum())
    stats['ref_same_c_changed'] = int(((c_out != inp) & ~word_changed).sum())
    return stats


def fmt(stats):
    parts = ['changed %d px' % stats['changed_px']]
    for k in ('Y', 'Cb', 'Cr', 'R', 'G', 'B'):
        if k in stats:
            parts.append('%s mean %.3f p99.9 %.0f max %d' % ((k,) + stats[k]))
    parts.append('untouched violations %d' % stats['untouched_violations'])
    parts.append('ref-identical words C changed %d' % stats['ref_same_c_changed'])
    return '; '.join(parts)


def check_match(stats, mean_max=1.0, p999_max=6.0):
    assert stats['untouched_violations'] == 0, stats
    for k in ('Y', 'Cb', 'Cr'):
        if k in stats:
            assert stats[k][0] < mean_max and stats[k][1] <= p999_max, (k, stats[k])


# ---------------------------------------------------------------- synthetic tests

def test_all_dark():
    eng = engine()
    rng = np.random.default_rng(1)
    for h, w, geo in ((600, 800, HALF), (480, 640, dict(cell=24, step=6))):
        y = rng.integers(0, 226, size=(h, w), dtype=np.uint8)          # all at or below the ramp's start
        p = frame(y, rng.integers(0, 256, (h, w // 2), dtype=np.uint8), rng.integers(0, 256, (h, w // 2), dtype=np.uint8))
        for tier in (1, 2, 3):
            rc, out = eng.apply(p, tier, pitch_pad=12, **geo)
            assert rc == 0, rc
            assert (out == p).all()
    # Full-resolution geometry, default cell: the camera's frame, dark.
    p = frame(np.full((5152, 7728), 40, np.uint8))
    rc, out = eng.apply(p, 3)
    assert rc == 0 and (out == p).all()
    assert eng.cells_needed(7728, 5152) == 322 * 214
    print('all dark: 0 lit tiles, byte-identical (800x600 + 640x480 random dark, 7728x5152 flat)')


def test_lamp_centring(seed=7):
    eng = engine()
    rng = np.random.default_rng(seed)
    radii = (2, 4, 7, 12)
    per = 10
    spacing = 240
    cols = 8
    rows = len(radii) * per // cols
    h, w = rows * spacing, cols * spacing
    spots = []
    for n in range(len(radii) * per):
        r = radii[n // per]
        gy, gx = divmod(n, cols)
        spots.append((gy * spacing + 120 + rng.uniform(0, 12), gx * spacing + 120 + rng.uniform(0, 12), r))
    p = lamps(h, w, spots)
    rec = {}                                     # (tier, r) -> list of (C error, ref error, lit by C)
    yy, xx = np.mgrid[0:h, 0:w]
    for tier in (1, 2, 3):
        rc, c_out = eng.apply(p, tier, **HALF)
        r_out, touched = ref.apply(p, tier, **HALF)
        st = compare(p, r_out, touched, c_out)
        check_match(st)
        dr_c = np.maximum(red_plane(c_out) - red_plane(p), 0)
        dr_r = np.maximum(red_plane(r_out) - red_plane(p), 0)
        for cy, cx, r in spots:
            gy, gx = int(cy // spacing), int(cx // spacing)
            win = (slice(gy * spacing, (gy + 1) * spacing), slice(gx * spacing, (gx + 1) * spacing))
            errs = []
            for dr in (dr_c, dr_r):
                d = dr[win]
                errs.append(float(np.hypot((d * yy[win]).sum() / d.sum() - cy, (d * xx[win]).sum() / d.sum() - cx))
                            if d.sum() else None)
            rec.setdefault((tier, r), []).append(errs)
        print('lamps tier %s: rc %d, C vs ref %s' % (TIER_NAME[tier], rc, fmt(st)))
    spec_limited = 0
    for tier in (1, 2, 3):
        line = []
        for r in radii:
            lit = [(c, f) for c, f in rec[(tier, r)] if c is not None]
            unlit = len(rec[(tier, r)]) - len(lit)
            # C follows the model: lit iff the model lights it (bar the 1/256 margin), same centroid.
            for c, f in rec[(tier, r)]:
                assert (c is None) == (f is None) or (c is None and tier == 1), (tier, r, c, f)
                if c is not None:
                    assert abs(c - f) <= 0.5, (tier, r, c, f)
            limit = 3.0 if r == 2 else 1.5
            worst = max([c for c, _ in lit], default=0.0)
            over = sum(c > limit for c, _ in lit)
            if r >= 4:
                assert unlit == 0 and worst <= limit, (tier, r, worst, unlit)
            else:
                # r=2 lamps sit near the trigger threshold at every tier (STRONG is 1.7, the old MEDIUM),
                # so their offset is the model's; C matching the model is asserted above.
                spec_limited += over
            line.append('r=%d: max %.2f px (%d lit, %d unlit%s), model max %.2f' % (
                r, worst, len(lit), unlit, ', %d > %.0f px' % (over, limit) if over else '',
                max([f for _, f in lit], default=0.0)))
        print('centring %s: %s' % (TIER_NAME[tier], '; '.join(line)))
    if spec_limited:
        print('  note: %d r=2 lamps are > 3 px off; the float model is off by the same amount. '
              'They are barely over the threshold (peak cell h ~0.20-0.22): the model then lights a small spot '
              'around the nearest cell centre, where bilinear h peaks.' % spec_limited)


def test_odd_geometry():
    eng = engine()
    rng = np.random.default_rng(3)
    cases = [
        ('1000x700 (not a cell multiple), lamps in the partial edge cells', 700, 1000, HALF,
         [(690, 990, 6), (350, 995, 9), (695, 500, 5), (5, 5, 4), (100, 300, 12)]),
        ('1000x700 default cell 24/6', 700, 1000, dict(cell=24, step=6),
         [(690, 990, 6), (350, 995, 9), (695, 500, 5), (5, 5, 4), (100, 300, 12)]),
        ('1:1 960x960', 960, 960, HALF, [(480.5, 480.5, 10), (50, 900, 4), (930, 20, 7)]),
        ('16:9 1920x1080', 1080, 1920, HALF, [(540, 960, 15), (60, 1880, 3), (1050, 100, 8), (300, 400, 2)]),
        ('16:9 1920x1080 default cell', 1080, 1920, dict(cell=24, step=6), [(540, 960, 15), (60, 1880, 3), (1050, 100, 8)]),
    ]
    for name, h, w, geo, spots in cases:
        p = lamps(h, w, spots, background=int(rng.integers(10, 80)))
        for tier in (1, 3):
            rc, c_out = eng.apply(p, tier, pitch_pad=20, tail=128, **geo)
            r_out, touched = ref.apply(p, tier, **geo)
            st = compare(p, r_out, touched, c_out)
            check_match(st)
            assert rc > 0
            print('%s, tier %s: rc %d; %s' % (name, TIER_NAME[tier], rc, fmt(st)))
    # Narrower / shorter than one cell: no cells, returns 0, nothing written (guards checked by the harness).
    for h, w in ((100, 10), (8, 200), (11, 11 - 1), (2, 2)):
        p = frame(np.full((h, w), 255, np.uint8))
        rc, out = eng.apply(p, 3, pitch_pad=4, **HALF)
        assert rc == 0 and (out == p).all(), (h, w, rc)
    print('frames smaller than one cell (10x100, 200x8, 10x11, 2x2, all white): rc 0, untouched')


def test_continuous_edge():
    """No step at the disc edge on bright surfaces: where the model adds almost no light (h P < 0.002), no
    channel moves by more than 1 code, even on a surface with a channel at 255 (Y 200, Cr 170: R clips)."""
    eng = engine()
    h, w = 480, 640
    y = np.full((h, w), 200, np.uint8)
    yy, xx = np.mgrid[0:h, 0:w]
    for cy, cx, r in ((240.3, 200.6, 10), (120.2, 480.4, 5), (360.7, 470.1, 3)):
        y[(yy - cy) ** 2 + (xx - cx) ** 2 <= r * r] = 255
    cr = np.full((h, w // 2), 170, np.uint8)
    cb = np.full((h, w // 2), 110, np.uint8)
    p = frame(y, cb, cr)
    for tier in (1, 2, 3):
        rc, c_out = eng.apply(p, tier, **HALF)
        r_out, touched, hf = ref.apply(p, tier, want_h=True, **HALF)
        st = compare(p, r_out, touched, c_out)
        check_match(st)
        faint = touched & (hf < 0.002)
        steps = [int(np.abs(a - b)[faint].max()) if faint.any() else 0
                 for a, b in zip(rgb_planes(c_out), rgb_planes(p))]
        assert faint.any() and max(steps) <= 1, (tier, steps)
        print('continuous edge, bright surface tier %s: %d faint-edge px, max |dR,dG,dB| %s; C vs ref %s' % (
            TIER_NAME[tier], int(faint.sum()), steps, fmt(st)))


def test_bright_and_colour():
    """A fully blown frame (every tile lit, map saturation path) and random bright colour (clamping)."""
    eng = engine()
    rng = np.random.default_rng(11)
    p = frame(np.full((360, 480), 255, np.uint8))
    for tier in (1, 3):
        rc, c_out = eng.apply(p, tier, **HALF)
        r_out, touched = ref.apply(p, tier, **HALF)
        st = compare(p, r_out, touched, c_out)
        check_match(st)
        print('all white 480x360 tier %s: rc %d; %s' % (TIER_NAME[tier], rc, fmt(st)))
    y = rng.integers(150, 256, size=(480, 640), dtype=np.uint8)
    y[rng.random((480, 640)) < 0.7] = rng.integers(0, 120)
    p = frame(y, rng.integers(0, 256, (480, 320), dtype=np.uint8), rng.integers(0, 256, (480, 320), dtype=np.uint8))
    for tier in (1, 2, 3):
        rc, c_out = eng.apply(p, tier, **HALF)
        r_out, touched = ref.apply(p, tier, **HALF)
        st = compare(p, r_out, touched, c_out)
        check_match(st)
        print('random colour 640x480 tier %s: rc %d; %s' % (TIER_NAME[tier], rc, fmt(st)))


def test_errors():
    eng = engine()
    p = lamps(240, 320, [(120, 160, 10)])
    need = eng.cells_needed(320, 240)
    eng.set_geometry(24, 6)
    assert need == (320 // 24) * (240 // 24)
    # Map too small: ENOMEM, frame untouched (the harness also checks the bytes).
    for cells in (need - 1, 0):
        rc, out = eng.apply(p, 2, map_cells=cells)
        assert rc == -12 and (out == p).all(), rc
    # Bad tier.
    for tier in (0, 4, 99):
        rc, out = eng.apply(p, tier)
        assert rc == -22 and (out == p).all(), (tier, rc)
    # Raw frames: odd width, unaligned pitch, pitch too small, null map, too large, unaligned data, overlap.
    lib = eng.lib
    buf = np.zeros(240 * 640 + 64, np.uint8)
    buf[:240 * 640] = p.view(np.uint8).reshape(-1)
    before = buf.copy()
    cmap = np.zeros(need + 4, np.uint16)
    base = buf.ctypes.data

    def raw(data, w, h, pitch, tier=2, m=cmap.ctypes.data, cells=need):
        return lib.fm_cine_apply(cine_host.Frame(data, w, h, pitch), tier, m, cells)

    bad = {
        'odd width': raw(base, 319, 240, 640),
        'width 0': raw(base, 0, 240, 640),
        'height 0': raw(base, 320, 0, 640),
        'pitch not a multiple of 4': raw(base, 320, 240, 642),
        'pitch < 2 width': raw(base, 320, 240, 636),
        'width > 8192': raw(base, 8194, 2, 16388),
        'null map': raw(base, 320, 240, 640, m=None),
        'odd map address': raw(base, 320, 240, 640, m=cmap.ctypes.data + 1),
        'unaligned data': raw(base + 2, 318, 240, 640),
        'map overlaps frame': raw(base, 320, 240, 640, m=base + 1000),
        'null frame data': raw(None, 320, 240, 640),
    }
    for name, rc in bad.items():
        assert rc == -22, (name, rc)
    assert lib.fm_cine_apply(None, 2, cmap.ctypes.data, need) == -22
    assert (buf == before).all()
    # Columns beyond the static row buffers (host-only small cell on a wide frame): E2BIG, untouched.
    eng.set_geometry(4, 1)
    wide = np.zeros(2 * 2000 * 8 + 16, np.uint8)
    wmap = np.zeros(500 * 2 + 4, np.uint16)
    rc = lib.fm_cine_apply(cine_host.Frame(wide.ctypes.data, 2000, 8, 4000), 2, wmap.ctypes.data, 1000)
    eng.set_geometry(24, 6)
    assert rc == -7 and not wide.any(), rc
    for cell, step in ((0, 1), (6, 3), (24, 5), (68, 4), (64, 2), (24, 0)):
        assert eng.set_geometry(cell, step) == -22, (cell, step)
    assert eng.set_geometry(24, 6) == 0
    print('errors: capacity too small -> -12; bad tier/frame/map/overlap -> -22; too many columns -> -7; '
          'bad geometry rejected; frame untouched in every case')


def test_tables_and_camera_build():
    import gen_tables
    with open(gen_tables.CINE_C) as f:
        assert gen_tables.tables() in f.read(), 'cine.c tables are stale: run gen_tables.py --write'
    sizes, undefined = cine_host.build_camera_object()
    assert not undefined, undefined
    print('camera build (clang aarch64 -Os, integer only): .text %(text)d  .rodata %(rodata)d  .data %(data)d  '
          '.bss %(bss)d bytes; no undefined symbols; tables match gen_tables.py' % sizes)


SYNTHETIC = (test_tables_and_camera_build, test_all_dark, test_errors, test_lamp_centring, test_odd_geometry,
             test_continuous_edge,
             test_bright_and_colour)


# ---------------------------------------------------------------- photo tests (half resolution)

def load_cached(name):
    cache = os.path.join(cine_host.OUT_DIR, name + '-half.npy')
    if os.path.exists(cache):
        return np.load(cache)
    p = ref.load_half(os.path.join(FRAMES, name + '.JPG'))
    os.makedirs(cine_host.OUT_DIR, exist_ok=True)
    np.save(cache, p)
    return p


def photo(name):
    p = load_cached(name)
    eng = engine()
    ok = True
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    for tier in (1, 2, 3):
        t0 = time.perf_counter()
        rc, c_out = eng.apply(p, tier, pitch_pad=16, **HALF)
        t_c = time.perf_counter() - t0
        r_out, touched = ref.apply(p, tier, **HALF)
        st = compare(p, r_out, touched, c_out)
        del r_out, touched
        try:
            check_match(st)
        except AssertionError as e:
            ok = False
            print('  FAIL', e)
        print('%s half %dx%d tier %s: %d lit tiles, C %.2f s; %s' % (
            name, p.shape[1] * 2, p.shape[0], TIER_NAME[tier], rc, t_c, fmt(st)))
        path = os.path.join(PREVIEW_DIR, '%s-half-c-%s.jpg' % (name, TIER_NAME[tier]))
        ref.save_jpeg(c_out, path)
        print('  saved', path)
        del c_out
    return ok


def main(argv):
    if len(argv) > 1 and argv[1] == 'photo':
        return 0 if photo(argv[2]) else 1
    failed = 0
    for t in SYNTHETIC:
        try:
            t()
        except AssertionError as e:
            failed += 1
            print('FAIL %s: %r' % (t.__name__, e))
    if len(argv) > 1 and argv[1] == 'synthetic':
        return 1 if failed else 0
    if not PHOTOS:
        print('no photo tests (set CINE_FRAMES to a folder of camera JPEGs)')
    for name in PHOTOS:
        r = subprocess.run(PHOTO_SCOPE + [sys.executable, os.path.abspath(__file__), 'photo', name])
        failed += r.returncode != 0
    print('FAILED %d' % failed if failed else 'all passed')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
