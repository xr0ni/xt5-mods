"""Bit-exactness check: the working-tree cine.c against cine.c at a git revision (default 3b2540b, the
camera-approved look). Every frame x tier must give the same return code and the same bytes.

    PY=python3    # with numpy (and Pillow for --extra); a host `cc` on PATH
    systemd-run --user --collect --wait --pipe -E NUMPY_MADVISE_HUGEPAGE=0 -p MemoryMax=3G -p MemorySwapMax=0 \
        --working-directory=$PWD nice $PY tools/cine/bitexact.py [--base REV] [--no-photos] [--no-full]

Frames: the synthetic test frames, dense random lamps with tinted chroma, an all-lit random frame, a
full-resolution-geometry street-like frame (7728 x 5152, cell 24, C only), and the cached half-res photos
(build/cine/<name>-half.npy, written by test_cine.py for CINE_PHOTOS / CINE_FRAMES) plus an optional extra half-res JPEG (--extra PATH,
loaded at its own size). Both engines also report their wall time (host, -O2; a rough guide only).
"""
import argparse
import os
import subprocess
import sys
import time

os.environ.setdefault('NUMPY_MADVISE_HUGEPAGE', '0')

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cine_host  # noqa: E402
import test_cine as tc  # noqa: E402

HALF = dict(cell=12, step=3)
FULL = dict(cell=24, step=6)


def build_base(rev):
    out = os.path.join(cine_host.OUT_DIR, 'base-' + rev)
    os.makedirs(out, exist_ok=True)
    src = os.path.join(out, 'cine.c')
    for name in ('cine.c', 'cine.h'):
        text = subprocess.run(['git', '-C', cine_host.ROOT, 'show', '%s:mod/xt5-setup-category/%s' % (rev, name)],
                              check=True, capture_output=True).stdout
        with open(os.path.join(out, name), 'wb') as f:
            f.write(text)
    lib = os.path.join(out, 'libcine.so')
    subprocess.run(['cc', '-O2', '-shared', '-fPIC', '-o', lib, src], check=True)
    return lib


def random_lamps(h, w, n, seed, tint=True):
    """Dark noisy frame with n bright discs (Y 215..255, some tinted) and a few lit window strips."""
    rng = np.random.default_rng(seed)
    y = rng.integers(10, 70, size=(h, w), dtype=np.uint8)
    cb = (128 + rng.integers(-4, 5, size=(h, w // 2))).astype(np.uint8)
    cr = (128 + rng.integers(-4, 5, size=(h, w // 2))).astype(np.uint8)
    yy, xx = np.ogrid[0:h, 0:w]
    for _ in range(n):
        cy, cx, r = rng.integers(0, h), rng.integers(0, w), int(rng.integers(1, max(2, w // 120)))
        y0, y1, x0, x1 = max(0, cy - r), min(h, cy + r + 1), max(0, cx - r), min(w, cx + r + 1)
        m = (yy[y0:y1] - cy) ** 2 + (xx[:, x0:x1] - cx) ** 2 <= r * r
        y[y0:y1, x0:x1][m] = rng.integers(215, 256)
        if tint:
            xw0, xw1 = x0 // 2, (x1 + 1) // 2
            cb[y0:y1, xw0:xw1] = 128 + rng.integers(-20, 21)
            cr[y0:y1, xw0:xw1] = 128 + rng.integers(-30, 31)
    for _ in range(max(1, n // 20)):
        cy, cx = rng.integers(0, h - h // 50), rng.integers(0, w - w // 6)
        y[cy:cy + h // 50, cx:cx + w // 6] = rng.integers(226, 240)
    return tc.frame(y, cb, cr)


def synthetic():
    rng = np.random.default_rng(5)
    out = []
    spots = []
    for n in range(40):
        gy, gx = divmod(n, 8)
        spots.append((gy * 240 + 120 + rng.uniform(0, 12), gx * 240 + 120 + rng.uniform(0, 12), (2, 4, 7, 12)[n // 10]))
    out.append(('lamp grid', tc.lamps(1200, 1920, spots), HALF, 0))
    odd = [(690, 990, 6), (350, 995, 9), (695, 500, 5), (5, 5, 4), (100, 300, 12)]
    out.append(('1000x700 half', tc.lamps(700, 1000, odd, 41), HALF, 20))
    out.append(('1000x700 full', tc.lamps(700, 1000, odd, 41), FULL, 20))
    out.append(('960x960', tc.lamps(960, 960, [(480.5, 480.5, 10), (50, 900, 4), (930, 20, 7)], 22), HALF, 20))
    out.append(('1920x1080 full', tc.lamps(1080, 1920, [(540, 960, 15), (60, 1880, 3), (1050, 100, 8)], 60), FULL, 20))
    h, w = 480, 640
    y = np.full((h, w), 200, np.uint8)
    yy, xx = np.mgrid[0:h, 0:w]
    for cy, cx, r in ((240.3, 200.6, 10), (120.2, 480.4, 5), (360.7, 470.1, 3)):
        y[(yy - cy) ** 2 + (xx - cx) ** 2 <= r * r] = 255
    out.append(('bright surface', tc.frame(y, np.full((h, w // 2), 110, np.uint8), np.full((h, w // 2), 170, np.uint8)),
                HALF, 0))
    out.append(('all white', tc.frame(np.full((360, 480), 255, np.uint8)), HALF, 0))
    y = rng.integers(150, 256, size=(480, 640), dtype=np.uint8)
    y[rng.random((480, 640)) < 0.7] = rng.integers(0, 120)
    out.append(('random colour', tc.frame(y, rng.integers(0, 256, (480, 320), dtype=np.uint8),
                                         rng.integers(0, 256, (480, 320), dtype=np.uint8)), HALF, 0))
    y = rng.integers(200, 256, size=(600, 800), dtype=np.uint8)
    out.append(('all lit random', tc.frame(y, rng.integers(0, 256, (600, 400), dtype=np.uint8),
                                          rng.integers(0, 256, (600, 400), dtype=np.uint8)), HALF, 12))
    out.append(('random lamps 1920x1288 full', random_lamps(1288, 1920, 60, 12345), FULL, 64))
    out.append(('random lamps 1920x1288 half', random_lamps(1288, 1920, 120, 777), HALF, 4))
    out.append(('random lamps 1926x1300 cell 16/4', random_lamps(1300, 1926, 120, 99), dict(cell=16, step=4), 8))
    return out


def load_extra(path):
    from PIL import Image
    with Image.open(path) as im:
        ycc = np.asarray(im.convert('RGB').convert('YCbCr'), dtype=np.uint8)
    w2 = ycc.shape[1] & ~1
    ycc = ycc[:, :w2]
    cb = (ycc[:, 0::2, 1].astype(np.uint16) + ycc[:, 1::2, 1] + 1) >> 1
    cr = (ycc[:, 0::2, 2].astype(np.uint16) + ycc[:, 1::2, 2] + 1) >> 1
    return tc.frame(ycc[:, :, 0], cb, cr)


def check(name, p, geo, pad, base, new, tiers=(1, 2, 3)):
    ok = True
    for tier in tiers:
        t0 = time.perf_counter()
        rc0, o0 = base.apply(p, tier, pitch_pad=pad, **geo)
        t1 = time.perf_counter()
        rc1, o1 = new.apply(p, tier, pitch_pad=pad, **geo)
        t2 = time.perf_counter()
        same = rc0 == rc1 and np.array_equal(o0, o1)
        if same and new.split_api:                  # the lane split (X-T5 cores): 3 tile rows a chunk
            rc2, o2 = new.apply(p, tier, pitch_pad=pad, split=3, **geo)
            same = rc2 == rc0 and np.array_equal(o0, o2)
            del o2
        ok &= same
        print('%-34s tier %d: rc %6d  %s  base %.3f s  new %.3f s%s' % (
            name, tier, rc1, 'identical' if same else 'DIFFERENT', t1 - t0, t2 - t1,
            '' if same else ' (rc %d vs %d, %d words differ)' % (rc0, rc1, int((o0 != o1).sum()))), flush=True)
        del o0, o1
    return ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', default='3b2540b')
    ap.add_argument('--no-photos', action='store_true')
    ap.add_argument('--no-full', action='store_true')
    ap.add_argument('--extra', action='append', default=[])
    args = ap.parse_args()
    base = cine_host.Engine(build_base(args.base))
    new = cine_host.Engine(cine_host.build(force=True))
    ok = True
    for name, p, geo, pad in synthetic():
        ok &= check(name, p, geo, pad, base, new)
    if not args.no_full:
        p = random_lamps(5152, 7728, 400, 2024)
        ok &= check('street-like 7728x5152 full', p, FULL, 0, base, new)
        del p
    if not args.no_photos:
        for name in tc.PHOTOS:
            cache = os.path.join(cine_host.OUT_DIR, name + '-half.npy')
            if not os.path.exists(cache):
                print('skip %s (no %s; run test_cine.py first)' % (name, cache))
                continue
            ok &= check(name + ' half', np.load(cache), HALF, 16, base, new)
    for path in args.extra:
        if os.path.exists(path):
            ok &= check(os.path.basename(path), load_extra(path), HALF, 0, base, new)
    print('ALL IDENTICAL' if ok else 'MISMATCH')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
