"""Float reference for the CINE halation engine (mod/xt5-setup-category/cine.c).

This module is the spec the integer C engine is tested against. It implements steps 1-10 of the
camera-approved "cine" red-disc halation on a packed 4:2:2 YCbCr frame:

    word = Y0 | Y1 << 8 | Cb << 16 | Cr << 24     (JFIF / BT.601 full range, one word per pixel pair)

and returns the same format. Geometry is in cells: cell (default 24 px) and sample step (default 6 px)
at full resolution; half-resolution frames use cell=12, step=3 for the same look.

Two revisions to the original spec (2026-12-07):
  * Samples sit at centred in-cell offsets step//2 + k step (default 3, 9, 15, 21; half-res 1, 4, 7, 10),
    with ox, oy = (offset + 0.5)/cell - 0.5, so a uniformly bright area's centroid no longer drifts.
  * Continuous shoulder: each channel becomes x + shoulder(x + add) - shoulder(x), clamped to [0, 1]
    (x the pixel's linear value), so a vanishing add gives the pixel back: no step at the disc edge.

Choices made where the written spec was silent (the C engine does the same):
  * Input RGB from YCbCr is rounded to integer codes (floor(x + 0.5)) and clamped 0..255, like a JPEG
    decoder. The output goes back to YCbCr as a difference, Y' = Y + round(0.299 dR + 0.587 dG + 0.114 dB)
    with dR = R' - R etc. (Cb, Cr alike): identical to converting R'G'B' in exact arithmetic, but a pixel
    whose codes do not change keeps its bytes (no round-trip rounding or clamping noise).
  * A pixel is "touched" when its upsampled light h > tau (equivalently P > 0 in exact arithmetic).
    Untouched pixels keep their Y byte; a word is rewritten only if one of its pixels is touched; the
    word's Cb/Cr move by the mean of its two pixels' chroma differences (0 for an untouched pixel).

Also: helpers to load a JPEG into packed YCbCr at half resolution (no EXIF rotation: camera buffers are
sensor orientation) and to save packed YCbCr back to a JPEG.
"""
import math

import numpy as np

GAMMA = 2.2
TAU = 0.2           # disc edge: no light below this
EDGE_W = 0.45       # smoothstep width of the radius-scaled edge
SIGMA_C = 1.25      # gaussian sigma, cells
TAPS = int(math.ceil(3.5 * SIGMA_C)) + 1   # 6
DISC_R2 = 16        # peak disc, radius 4 cells
RAMP = 0.15         # gentle ramp weight below the clip threshold
KNEE = 0.75
TIER_GAIN = {1: 1.0, 2: 1.35, 3: 1.7}      # RED LIGHT / MEDIUM / STRONG


def lin(v):
    return (np.asarray(v, dtype=np.float64) / 255.0) ** GAMMA


T_HI = float(lin(238))
T_LO = float(lin(225))


def source_table():
    """S(Y) for the 256 luma codes (step 1)."""
    l = lin(np.arange(256))
    a = np.clip((l - T_HI) / (1.0 - T_HI), 0.0, 1.0) ** 2
    b = np.clip((l - T_LO) / (T_HI - T_LO), 0.0, 1.0) ** 2
    return a + RAMP * b


def gauss_kernel():
    x = np.arange(-TAPS, TAPS + 1, dtype=np.float64)
    g = np.exp(-x * x / (2.0 * SIGMA_C * SIGMA_C))
    return g / g.sum()


def disc_p(r2):
    """Edge mask from r2 = q^2 = ln(A/h) / ln(A/tau) (step 8), r2 >= 0."""
    q = np.sqrt(np.asarray(r2, dtype=np.float64))
    t = np.clip((1.0 - q) / EDGE_W, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def shoulder(x):
    """Soft knee at 0.75; applied as out = x + shoulder(x + add) - shoulder(x) (step 9)."""
    x = np.asarray(x, dtype=np.float64)
    return np.where(x < KNEE, x, KNEE + (1.0 - KNEE) * (1.0 - np.exp(-(x - KNEE) / (1.0 - KNEE))))


# ---------------------------------------------------------------- packing helpers

def unpack(packed):
    """(H, W/2) uint32 -> Y (H, W) uint8, Cb (H, W/2), Cr (H, W/2)."""
    p = np.ascontiguousarray(packed, dtype=np.uint32)
    b = p.view(np.uint8).reshape(p.shape[0], p.shape[1], 4)
    y = np.empty((p.shape[0], p.shape[1] * 2), dtype=np.uint8)
    y[:, 0::2] = b[:, :, 0]
    y[:, 1::2] = b[:, :, 1]
    return y, b[:, :, 2].copy(), b[:, :, 3].copy()


def pack(y, cb, cr):
    y = np.asarray(y, dtype=np.uint32)
    return (y[:, 0::2] | y[:, 1::2] << 8 | np.asarray(cb, dtype=np.uint32) << 16 |
            np.asarray(cr, dtype=np.uint32) << 24).astype(np.uint32)


def load_half(path):
    """JPEG -> packed YCbCr at half resolution (LANCZOS), sensor orientation (no EXIF rotate)."""
    from PIL import Image
    with Image.open(path) as im:
        im = im.convert('RGB')
        w, h = im.size
        half = im.resize((w // 2, h // 2), Image.LANCZOS)
    del im
    ycc = np.asarray(half.convert('YCbCr'), dtype=np.uint8)
    del half
    w2 = ycc.shape[1] & ~1
    ycc = ycc[:, :w2]
    cb = (ycc[:, 0::2, 1].astype(np.uint16) + ycc[:, 1::2, 1] + 1) >> 1
    cr = (ycc[:, 0::2, 2].astype(np.uint16) + ycc[:, 1::2, 2] + 1) >> 1
    return pack(ycc[:, :, 0], cb, cr)


def save_jpeg(packed, path, quality=92):
    from PIL import Image
    y, cb, cr = unpack(packed)
    ycc = np.empty(y.shape + (3,), dtype=np.uint8)
    ycc[:, :, 0] = y
    ycc[:, :, 1] = np.repeat(cb, 2, axis=1)
    ycc[:, :, 2] = np.repeat(cr, 2, axis=1)
    Image.fromarray(ycc, 'YCbCr').convert('RGB').save(path, quality=quality)


# ---------------------------------------------------------------- the model

def cell_light(y, tier, cell=24, step=6):
    """Steps 1-6 on the luma plane: (h, A) per cell, shape (H // cell, W // cell)."""
    H, W = y.shape
    nh, nw = H // cell, W // cell
    if nh == 0 or nw == 0:
        return np.zeros((nh, nw)), np.zeros((nh, nw))
    spc = cell // step
    offs = step // 2 + np.arange(spc) * step              # centred: default 3, 9, 15, 21; half-res 1, 4, 7, 10
    rows = (np.arange(nh)[:, None] * cell + offs[None, :]).reshape(-1)
    cols = (np.arange(nw)[:, None] * cell + offs[None, :]).reshape(-1)
    s = source_table()[y[rows][:, cols]].reshape(nh, spc, nw, spc)
    o = (offs + 0.5) / cell - 0.5                       # sample offset from the cell centre, cells
    total = s.sum(axis=(1, 3))
    sx = (s * o[None, None, None, :]).sum(axis=(1, 3))
    sy = (s * o[None, :, None, None]).sum(axis=(1, 3))
    m = total / (spc * spc)
    safe = np.where(total > 0, total, 1.0)
    cx = np.where(total > 0, sx / safe, 0.0)
    cy = np.where(total > 0, sy / safe, 0.0)
    # Step 3: bilinear splat of m at (column + cx, row + cy) onto the four nearest cell centres.
    grid = np.zeros((nh, nw))
    by, bx = np.nonzero(total > 0)
    u = bx + cx[by, bx]
    v = by + cy[by, bx]
    mm = m[by, bx]
    i0 = np.floor(u).astype(np.int64)
    j0 = np.floor(v).astype(np.int64)
    fu = u - i0
    fv = v - j0
    for dj, wv in ((0, 1.0 - fv), (1, fv)):
        for di, wu in ((0, 1.0 - fu), (1, fu)):
            ii, jj = i0 + di, j0 + dj
            ok = (ii >= 0) & (ii < nw) & (jj >= 0) & (jj < nh)
            np.add.at(grid, (jj[ok], ii[ok]), (mm * wu * wv)[ok])
    # Step 4: separable gaussian, zero padding ('same'), times 2 pi sigma^2.
    g = gauss_kernel()
    pad = np.pad(grid, ((0, 0), (TAPS, TAPS)))
    tmp = sum(g[k + TAPS] * pad[:, TAPS + k:TAPS + k + nw] for k in range(-TAPS, TAPS + 1))
    pad = np.pad(tmp, ((TAPS, TAPS), (0, 0)))
    blur = sum(g[k + TAPS] * pad[TAPS + k:TAPS + k + nh, :] for k in range(-TAPS, TAPS + 1))
    blur *= 2.0 * math.pi * SIGMA_C * SIGMA_C
    # Step 5.
    h = np.maximum(blur, 0.0) ** 0.75 * TIER_GAIN[tier]
    # Step 6: peak over the radius-4 disc, zero outside the grid.
    a = np.zeros_like(h)
    for dy in range(-4, 5):
        for dx in range(-4, 5):
            if dx * dx + dy * dy > DISC_R2:
                continue
            ys0, ys1 = max(0, -dy), min(nh, nh - dy)
            xs0, xs1 = max(0, -dx), min(nw, nw - dx)
            if ys0 >= ys1 or xs0 >= xs1:
                continue
            a[ys0:ys1, xs0:xs1] = np.maximum(a[ys0:ys1, xs0:xs1], h[ys0 + dy:ys1 + dy, xs0 + dx:xs1 + dx])
    return h, a


def _axis(n_px, n_cells, cell):
    """Bilinear source index and fraction per pixel (cell centres at (i + 0.5) cell - 0.5), edge-clamped."""
    u = np.clip((np.arange(n_px) + 0.5) / cell - 0.5, 0.0, n_cells - 1)
    i0 = np.minimum(np.floor(u).astype(np.int64), max(n_cells - 2, 0))
    return i0, u - i0, np.minimum(i0 + 1, n_cells - 1)


def apply(packed, tier, cell=24, step=6, strip=256, want_h=False):
    """Steps 1-10. Returns (out_packed, touched bool (H, W)[, h_final float32 (H, W)])."""
    packed = np.ascontiguousarray(packed, dtype=np.uint32)
    y, cb, cr = unpack(packed)
    H, W = y.shape
    out = packed.copy()
    touched = np.zeros((H, W), dtype=bool)
    hfin = np.zeros((H, W), dtype=np.float32) if want_h else None
    h_c, a_c = cell_light(y, tier, cell, step)
    nh, nw = h_c.shape
    if nh == 0 or nw == 0 or not (h_c > TAU).any():
        return (out, touched, hfin) if want_h else (out, touched)
    xi0, xf, xi1 = _axis(W, nw, cell)
    yi0, yf, yi1 = _axis(H, nh, cell)
    lin_t = lin(np.arange(256))
    for r0 in range(0, H, strip):
        r1 = min(H, r0 + strip)
        fv = yf[r0:r1, None]
        hv = (1 - fv) * h_c[yi0[r0:r1]] + fv * h_c[yi1[r0:r1]]
        av = (1 - fv) * a_c[yi0[r0:r1]] + fv * a_c[yi1[r0:r1]]
        h = (1 - xf) * hv[:, xi0] + xf * hv[:, xi1]
        a = (1 - xf) * av[:, xi0] + xf * av[:, xi1]
        del hv, av
        a = np.maximum(a, h)
        lit = h > TAU
        if not lit.any():
            continue
        with np.errstate(divide='ignore', invalid='ignore'):
            r2 = np.where(lit, np.log(np.maximum(a / np.where(lit, h, 1.0), 1.0)) /
                          np.log(np.where(lit, a, 1.0) / TAU), 1.0)
        hf = np.where(lit, h * disc_p(r2), 0.0)
        del h, a, r2
        touched[r0:r1] = lit
        if want_h:
            hfin[r0:r1] = hf
        # Step 9: colour add in linear light, per pixel.
        yy = y[r0:r1].astype(np.float64)
        cbp = np.repeat(cb[r0:r1], 2, axis=1).astype(np.float64) - 128
        crp = np.repeat(cr[r0:r1], 2, axis=1).astype(np.float64) - 128
        R = np.clip(np.floor(yy + 1.402 * crp + 0.5), 0, 255).astype(np.int64)
        G = np.clip(np.floor(yy - 0.344136 * cbp - 0.714136 * crp + 0.5), 0, 255).astype(np.int64)
        B = np.clip(np.floor(yy + 1.772 * cbp + 0.5), 0, 255).astype(np.int64)
        hk = np.minimum(hf, 3.0)
        chans = []
        for c, add in ((R, hf), (G, 0.06 * hk * hk), (B, 0.015 * hk * hk * hk)):
            # Continuous shoulder: only the added light is compressed, at the shoulder's slope where the
            # pixel sits, so add -> 0 gives the pixel back exactly (no step at the disc edge).
            base = lin_t[c]
            x = np.clip(base + shoulder(base + add) - shoulder(base), 0.0, 1.0)
            chans.append(np.floor(255.0 * x ** (1.0 / GAMMA) + 0.5))
        # Back to YCbCr as a difference: the conversion is linear, so Y' = Y + conv(R' - R, ...) equals
        # conv(R', G', B') in exact arithmetic, without the input rounding/clamping round trip.
        dR, dG, dB = chans[0] - R, chans[1] - G, chans[2] - B
        dY = 0.299 * dR + 0.587 * dG + 0.114 * dB
        dCb = np.where(lit, -0.168736 * dR - 0.331264 * dG + 0.5 * dB, 0.0)
        dCr = np.where(lit, 0.5 * dR - 0.418688 * dG - 0.081312 * dB, 0.0)
        Yo = np.where(lit, np.clip(np.floor(yy + dY + 0.5), 0, 255), yy).astype(np.uint32)
        word_lit = lit[:, 0::2] | lit[:, 1::2]
        cbw = np.clip(np.floor(cb[r0:r1] + (dCb[:, 0::2] + dCb[:, 1::2]) / 2 + 0.5), 0, 255).astype(np.uint32)
        crw = np.clip(np.floor(cr[r0:r1] + (dCr[:, 0::2] + dCr[:, 1::2]) / 2 + 0.5), 0, 255).astype(np.uint32)
        new = Yo[:, 0::2] | Yo[:, 1::2] << 8 | cbw << 16 | crw << 24
        out[r0:r1] = np.where(word_lit, new, packed[r0:r1])
    return (out, touched, hfin) if want_h else (out, touched)
