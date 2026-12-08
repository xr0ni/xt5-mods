/* MATTE (FujiMod matte, X-T5 port of its SHRINK TO FIT mode): a solid border around the saved JPEG with
 * no pixel of the picture lost. The X70 grows the canvas; the X-T5's output plane cannot grow, so the
 * picture is scaled down inside it instead and the saved window narrows to keep the border even on all
 * four sides (xpan.c fm_shot_geometry: picture -> window, photo). Runs at hook B after TONE and before
 * FILM BORDERS / DATE STAMP (which then draw on the matted window).
 *
 * In place, in ONE pass, with three cached rows (scratch.h). Output row j (photo row j, built from picture
 * rows ya(j) and ya(j) + 1, bilinear) goes straight to its final row dy + j. ya(j) - j never decreases (the
 * photo is never taller than the picture), so with J the first j where ya(j) >= dy + j:
 *   - j = J .. end, top to bottom: each source row is at or below the row being written, and every row
 *     written so far is above it (camera run 1 timed the old scale-then-shift at ~8 s on L: the shift
 *     re-read every photo row from the uncached plane);
 *   - j = J - 1 .. 0, bottom to top: ya(j) < dy + j, so both source rows are at or above the row being
 *     written, and every row written so far is below it.
 * Each output row is the whole window width: border, the photo (luma per pixel and chroma per pair),
 * border. Then the rows above and below the photo get the border color (writes only).
 * Columns outside the window keep the original picture: the encoder never reads them, and the preview's
 * letterbox blacks them. */
#include <stdbool.h>
#include <stdint.h>
#include "fm_color.h"
#include "leaks.h"
#include "scratch.h"
#include "smp_pool.h"
#include "xpan.h"

uint32_t fm_item_value(unsigned item);

volatile uint32_t fm_matte_runs, fm_matte_ticks;

enum { D_ADDR_LO = 2, D_ADDR_HI = 3, D_PITCH = 8, D_BYTES = 9, D_HEIGHT = 10 };

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static void load(uint32_t *dst, uintptr_t src, uint32_t words)
{
    fm_scratch_cache((const void *)src, words * 4, 1);
    fm_plane_read(dst, (const volatile void *)src, words * 4);
}

static void store(uintptr_t dst, const uint32_t *src, uint32_t words)
{
    fm_plane_write((volatile void *)dst, src, words * 4);
    fm_scratch_cache((const void *)dst, words * 4, 0);
}

static inline uint32_t lerp(uint32_t a, uint32_t b, uint32_t f)   /* f in 1/256 */
{
    return (a * (256 - f) + b * f + 128) >> 8;
}

/* One output row: `win_px` pixels of border, photo (from rows a/b at vertical fraction fy), border.
 * a, b hold the picture row from its left edge (pic_px pixels). photo_off: the photo's first pixel in
 * the window; photo_px its width (both even). */
static void compose(uint32_t *out, const uint32_t *a, const uint32_t *b, uint32_t fy, uint32_t pic_px,
                    uint32_t win_px, uint32_t photo_off, uint32_t photo_px, uint32_t color)
{
    const uint8_t *ra = (const uint8_t *)a, *rb = (const uint8_t *)b;
    uint8_t *o = (uint8_t *)out;
    for (uint32_t p = 0; p < photo_off / 2; ++p)
        out[p] = color;
    for (uint32_t p = (photo_off + photo_px) / 2; p < win_px / 2; ++p)
        out[p] = color;
    /* pixel centers: x_src = (x + 0.5) * pic / photo - 0.5, in 16.16 */
    uint64_t step = ((uint64_t)pic_px << 16) / photo_px;
    int64_t x0 = (int64_t)(step >> 1) - 32768;
    uint32_t last = pic_px - 1, last_pair = pic_px / 2 - 1;
    for (uint32_t x = 0; x < photo_px; ++x) {
        int64_t xs = x0 + (int64_t)(x * step);
        if (xs < 0) xs = 0;
        uint32_t i = (uint32_t)(xs >> 16), fx = (uint32_t)(xs >> 8) & 255;
        uint32_t i1 = i < last ? i + 1 : last;
        uint32_t ya = lerp(ra[(i / 2) * 4 + (i & 1)], ra[(i1 / 2) * 4 + (i1 & 1)], fx);
        uint32_t yb = lerp(rb[(i / 2) * 4 + (i & 1)], rb[(i1 / 2) * 4 + (i1 & 1)], fx);
        uint32_t ox = photo_off + x;
        o[(ox / 2) * 4 + (ox & 1)] = (uint8_t)lerp(ya, yb, fy);
        if (x & 1) {                              /* the pair's chroma at its center (pixels x - 1, x) */
            /* pair q = (x - 1) / 2 centers at source pixel (2q + 1) r - 1/2, i.e. pair ((2q + 1) r - 1) / 2 */
            int64_t cs = ((int64_t)((uint64_t)x * step) - 65536) / 2;
            if (cs < 0) cs = 0;
            uint32_t k = (uint32_t)(cs >> 16), fk = (uint32_t)(cs >> 8) & 255;
            uint32_t k1 = k < last_pair ? k + 1 : last_pair;
            for (uint32_t c = 2; c < 4; ++c) {
                uint32_t ca = lerp(ra[k * 4 + c], ra[k1 * 4 + c], fk), cb = lerp(rb[k * 4 + c], rb[k1 * 4 + c], fk);
                o[(ox / 2) * 4 + c] = (uint8_t)lerp(ca, cb, fy);
            }
        }
    }
}

/* One matte pass, static so a worker that finishes late still reads valid memory. Step k is output row j(k):
 * J..end, then J-1..0 (above). */
static struct matte_pass {
    uintptr_t base;
    uint32_t pitch, pic_top, ph_top, pic_height, ph_height, split, dy;
    uintptr_t pic_x, win_x;
    uint32_t pic_words, win_words, photo_off, pic_width, win_width, ph_width, color;
    uint64_t vstep;
    int64_t y0;
    uint32_t k0;                                  /* the band's first step */
} matte_pass;

/* ya(j), the picture row output row j starts from, and its fraction fy (1/256) */
static inline uint32_t source_row(const struct matte_pass *m, uint32_t j, uint32_t *fy)
{
    int64_t ys = m->y0 + (int64_t)(j * m->vstep);
    if (ys < 0)
        ys = 0;
    if (fy)
        *fy = (uint32_t)(ys >> 8) & 255;
    return (uint32_t)(ys >> 16);
}

/* Steps k0 + first .. k0 + first + count - 1 on lane `lane` (its three row buffers).
 *
 * Why a band of steps can run in any order: in phase 1 (j >= J) step j writes row dy + j and reads rows
 * ya(j), ya(j) + 1, with d(j) = ya(j) - (dy + j) >= 0 and never decreasing. Another step j' of the band
 * writes a row that step j reads only if j' - j is d(j) or d(j) + 1, so a band of n <= max(1, d) steps from
 * its first j never does. In phase 2 (j < J) e(j) = dy + j - ya(j) >= 1 never increases with j, and a
 * conflict needs j - j' to be e(j) or e(j) - 1 (j > j'): a band of n <= max(1, e - 1) steps from its first
 * (largest) j has none. Rows written by earlier bands are never read again (the single-pass argument). */
static void matte_steps(uint32_t lane, uint32_t first, uint32_t count, void *arg)
{
    const struct matte_pass mp = *(const struct matte_pass *)arg, *m = &mp;
    uint32_t *buf[2] = {fm_smp_lane_buf(lane, 0), fm_smp_lane_buf(lane, 1)}, *out = fm_smp_lane_buf(lane, 2);
    uint32_t tag[2] = {~0u, ~0u};
    for (uint32_t s = first; s < first + count; ++s) {
        uint32_t k = m->k0 + s;
        uint32_t j = k < m->ph_height - m->split ? m->split + k : m->ph_height - 1 - k;
        uint32_t fy, ya = source_row(m, j, &fy);
        uint32_t yb = ya + 1 < m->pic_height ? ya + 1 : ya;
        /* the two source rows, reusing whichever is already cached (the neighbour row of the last step) */
        int ia = tag[0] == ya ? 0 : tag[1] == ya ? 1 : -1;
        int ib = tag[0] == yb ? 0 : tag[1] == yb ? 1 : -1;
        if (ia < 0) {
            ia = ib == 0 ? 1 : 0;                       /* not the buffer holding yb */
            load(buf[ia], m->base + (uintptr_t)(m->pic_top + ya) * m->pitch + m->pic_x, m->pic_words);
            tag[ia] = ya;
        }
        if (ib < 0) {
            ib = ia ^ 1;
            load(buf[ib], m->base + (uintptr_t)(m->pic_top + yb) * m->pitch + m->pic_x, m->pic_words);
            tag[ib] = yb;
        }
        compose(out, buf[ia], buf[ib], fy, m->pic_width, m->win_width, m->photo_off, m->ph_width, m->color);
        store(m->base + (uintptr_t)(m->ph_top + j) * m->pitch + m->win_x, out, m->win_words);
        uint32_t dest = m->dy + j;                     /* a cached copy of a row just overwritten is stale */
        for (unsigned t = 0; t < 2; ++t)
            if (tag[t] == dest)
                tag[t] = ~0u;
    }
}

void fm_matte_apply(const void *plane)
{
    if (!fm_xpan_plane_ok(plane))
        return;
    const volatile uint32_t *d = plane;
    uint32_t width = d[D_BYTES] / 2, height = d[D_HEIGHT], pitch = d[D_PITCH];
    struct fm_shot_geometry g;
    if (!fm_shot_geometry(width, height, &g) || !g.matte)
        return;
    struct fm_aspect_rect pic = g.picture, win = g.window, ph = g.photo;
    if (ph.width == pic.width && ph.height == pic.height)
        return;                                   /* the border did not fit: nothing to do */
    if (win.width * 2 > FM_SCRATCH_ROW || pic.width * 2 > FM_SCRATCH_ROW || (pic.left | win.left | ph.left) & 1 ||
        ph.width & 1 || ph.height > pic.height || ph.top < pic.top)
        return;
    uint64_t t0 = ticks();
    uintptr_t base = (uintptr_t)(d[D_ADDR_LO] | (uint64_t)d[D_ADDR_HI] << 32);
    uint32_t color = (g.matte - 1) / 3 ? FM_COLOR_RGB_TO_YUYV601_WORD(0, 0, 0)
                                       : FM_COLOR_RGB_TO_YUYV601_WORD(255, 255, 255);
    uint32_t *out = (uint32_t *)fm_scratch[2];
    uintptr_t pic_x = (uintptr_t)pic.left * 2, win_x = (uintptr_t)win.left * 2;
    uint32_t pic_words = pic.width / 2, win_words = win.width / 2, photo_off = ph.left - win.left;
    uint32_t dy = ph.top - pic.top;
    uint64_t vstep = ((uint64_t)pic.height << 16) / ph.height;
    int64_t y0 = (int64_t)(vstep >> 1) - 32768;
    struct matte_pass *m = &matte_pass;
    *m = (struct matte_pass){base, pitch, pic.top, ph.top, pic.height, ph.height, 0, dy, pic_x, win_x, pic_words,
                             win_words, photo_off, pic.width, win.width, ph.width, color, vstep, y0, 0};
    /* the first j with ya(j) >= dy + j (ph.height if none) */
    uint32_t split = ph.height;
    for (uint32_t j = 0; j < ph.height; ++j)
        if (source_row(m, j, 0) >= dy + j) {
            split = j;
            break;
        }
    m->split = split;
    /* Bands of steps that may run in any order, on any core (see above), one after another. */
    uint32_t n1 = ph.height - split;
    int lanes = fm_smp_lane_rows() >= 3;
    fm_smp_quiet(1);
    for (uint32_t k = 0; k < ph.height;) {
        uint32_t end = k < n1 ? n1 : ph.height, n;
        if (!lanes)
            n = end - k;                                 /* one lane: the whole phase in order */
        else if (k < n1) {
            uint32_t j = split + k, d = source_row(m, j, 0) - (dy + j);
            n = d ? d : 1;
        } else {
            uint32_t j = ph.height - 1 - k, e = dy + j - source_row(m, j, 0);
            n = e > 2 ? e - 1 : 1;
        }
        if (n > end - k)
            n = end - k;
        m->k0 = k;
        if (lanes)
            fm_smp_parallel_for(n, 8, matte_steps, m);
        else
            matte_steps(0, 0, n, m);
        k += n;
    }
    fm_smp_quiet(0);
    /* the border rows above and below */
    for (uint32_t p = 0; p < win_words; ++p)
        out[p] = color;
    for (uint32_t y = pic.top; y < pic.top + pic.height; ++y)
        if (y < ph.top || y >= ph.top + ph.height)
            store(base + (uintptr_t)y * pitch + win_x, out, win_words);
    fm_matte_ticks = (uint32_t)(ticks() - t0);
    ++fm_matte_runs;
}
