/* TONE (FujiMod tone-effects, X-T5 port): VIGNETTE, HIGHLIGHT ROLLOFF and SPLIT TONING on the developed
 * main plane, through the vendored lib/tone-effects (tone_fx.c, byte for byte FujiMod's). Runs at hook B on
 * the picture rectangle (still_probe.c: after GRAIN, before MATTE), so the vignette frames the picture the
 * photographer composed (ASPECT RATIO / DIGITAL CROP). MONOCHROMATIC COLOR is not ported (no row).
 *
 * SPLIT TONING is one row of presets (each page holds three rows): shadow hue / highlight hue at one
 * strength, balance 0. The aperture is not known at this step, so the vignette uses FujiMod's wide-open
 * strength (f_number 0). Rows are processed one at a time through a cached buffer (the plane is uncached). */
#include <stdbool.h>
#include <stdint.h>
#include "leaks.h"
#include "scratch.h"
#include "smp_pool.h"
#include "x70_tone_fx.h"
#include "grain.h"

uint32_t fm_item_value(unsigned item);

volatile uint32_t fm_tone_runs, fm_tone_ticks;
volatile uint32_t fm_merge_runs, fm_merge_ticks;   /* single-pass grain+tone: runs, total ticks (DIAG/timing) */
extern volatile uint32_t fm_grain_runs;            /* grain.c run counter (bumped by the merged pass too) */

/* By SPLIT TONING value (items.c): shadow strength, shadow hue, highlight strength, highlight hue.
 * Hues (x70_tone_fx.h): 0 RED 1 ORANGE 2 YELLOW 3 GREEN 4 CYAN 5 BLUE 6 PURPLE 7 MAGENTA. */
static const uint8_t split_presets[9][4] = {
    {0, 4, 0, 1}, {1, 4, 1, 1}, {2, 4, 2, 1}, {1, 5, 1, 2}, {2, 5, 2, 2}, {1, 3, 1, 7}, {1, 6, 1, 1},
    {1, 3, 0, 0},   /* PARTY FLASH WEAK: 35mm with direct front flash -- green shadows (grey 25 -> 19/29/20,
                     * 128 -> 127/129/126), highlights untouched */
    {1, 3, 0, 0},   /* PARTY FLASH STRONG: the same, shadow amount 8 instead of 6 (split_amount below) */
};
/* Shadow tint amount for a preset whose library strength is WEAK (amount 6), or 0 to keep the library's.
 * tone_fx.c's offsets are linear in the amount, so fm_tone_begin rescales them (shadow-only presets). */
static const uint8_t split_amount[9] = {0, 0, 0, 0, 0, 0, 0, 0, 8};
static unsigned split_choice;

static struct x70_tone_tables tables;

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

/* TONE settings from the menu; returns 1 if any grade is active (x70_tone_active). */
static int tone_settings(struct x70_tone_settings *s)
{
    unsigned vignette = fm_item_value(FM_ITEM_VIGNETTE), rolloff = fm_item_value(FM_ITEM_ROLLOFF);
    unsigned split = fm_item_value(FM_ITEM_SPLIT);
    if (vignette >= X70_TONE_VIGNETTE_GRADES) vignette = 0;
    if (rolloff >= X70_TONE_ROLLOFF_GRADES) rolloff = 0;
    if (split >= sizeof split_presets / sizeof split_presets[0]) split = 0;
    split_choice = split;
    struct x70_tone_settings t = {
        .vignette = (int)vignette, .rolloff = (int)rolloff, .wc = 0, .mg = 0,
        .shadow = split_presets[split][0], .shadow_hue = split_presets[split][1],
        .highlight = split_presets[split][2], .highlight_hue = split_presets[split][3], .balance = 0,
    };
    *s = t;
    return x70_tone_active(s, 0);
}

/* Scale the WEAK (amount 6) shadow tint to `amount`: Cb/Cr offsets by amount/6, then rebuild sums[] as
 * x70_tone_prepare does. Only for presets with no highlight tint (mono is never set here). */
static void tone_rescale_shadow(struct x70_tone_tables *t, unsigned amount)
{
    for (unsigned m = 0; m < 256; ++m) {
        unsigned c = t->chroma[m];
        int cb = (int)(c >> 16 & 255u) - 128, cr = (int)(c >> 24) - 128;
        cb = (cb * (int)amount + (cb < 0 ? -3 : 3)) / 6;
        cr = (cr * (int)amount + (cr < 0 ? -3 : 3)) / 6;
        cb = cb < -127 ? -127 : cb > 127 ? 127 : cb;
        cr = cr < -127 ? -127 : cr > 127 ? 127 : cr;
        t->chroma[m] = (c & 0xffffu) | (unsigned)(cb + 128) << 16 | (unsigned)(cr + 128) << 24;
    }
    for (unsigned r2 = 0; r2 < 511; ++r2) {
        unsigned c = t->chroma[r2 >> 1];
        int scale = (int)(c & 0x1ffu);
        t->sums[r2].cb = 128 - 128 * scale + (int)(c >> 16 & 255u) * 256;
        t->sums[r2].cr = 128 - 128 * scale + (int)(c >> 24) * 256;
    }
}

/* Prepare the tone tables for a width_px x height picture; 1 if TONE is active and prepared, else 0. */
static int fm_tone_begin(struct x70_tone_tables *t, uint32_t width_px, uint32_t height)
{
    struct x70_tone_settings s;
    if (!tone_settings(&s))
        return 0;
    if (!x70_tone_prepare(&s, 0, 0, width_px, height, t))
        return 0;
    unsigned amount = split_amount[split_choice];
    if (amount && s.shadow == 1 && !s.highlight)
        tone_rescale_shadow(t, amount);
    return 1;
}

void fm_tone_apply(const void *descriptor)
{
    const volatile uint32_t *d = descriptor;
    if (!d)
        return;
    uint64_t addr = d[2] | (uint64_t)d[3] << 32;
    uint32_t pitch = d[8], bytes = d[9], height = d[10];
    if (!addr || (addr & 3) || (bytes & 3) || !bytes || bytes > FM_SCRATCH_ROW || pitch < bytes || !height)
        return;
    if (!fm_tone_begin(&tables, bytes / 2, height))
        return;
    uint64_t t0 = ticks();
    unsigned char *row = (unsigned char *)fm_scratch[0];
    for (uint32_t y = 0; y < height; ++y) {
        uint64_t *line = (uint64_t *)(uintptr_t)(addr + (uint64_t)y * pitch);
        fm_scratch_cache(line, bytes, 1);
        fm_plane_read(row, line, bytes);           /* 64 bytes per round trip (scratch.h) */
        x70_tone_rows(&tables, row, bytes / 4, 1, 0, y);
        fm_plane_write(line, row, bytes);
        fm_scratch_cache(line, bytes, 0);
    }
    fm_tone_ticks = (uint32_t)(ticks() - t0);
    ++fm_tone_runs;
}

/* SINGLE-PASS GRAIN + TONE. When both are active on a shot, read each full frame row ONCE, apply grain to
 * the whole row, then apply tone to the picture rectangle inside it, and write once -- eliminating tone's
 * separate read pass over the picture. Byte-identical to sequential fm_grain_apply then fm_tone_apply: the
 * same seed (fm_grain_begin) and the same x70_tone_rows call on the same bytes, in the same order (grain
 * first, then tone on grain's output). Returns 1 if it ran the merged pass; 0 if either effect is off or
 * the geometry is unexpected (caller then falls back to the separate passes). MATTE stays its own pass. */
/* One merged pass, static so a worker that finishes late still reads valid memory. Rows are independent:
 * grain keys on (x, y) and the seed, tone on the picture row; the tables are read-only during the pass. */
static struct merge_pass {
    unsigned char *data;
    uint32_t stride, bytes, pic_top, pic_height, pic_left_b, pic_bytes;
    struct fm_grain_cfg g;
} merge_pass;

static void merge_rows(uint32_t lane, uint32_t first, uint32_t count, void *arg)
{
    const struct merge_pass *m = arg;
    unsigned char *data = m->data, *buf = fm_smp_lane_row(lane);
    uint32_t stride = m->stride, bytes = m->bytes, pic_top = m->pic_top, pic_height = m->pic_height;
    uint32_t pic_left_b = m->pic_left_b, pic_bytes = m->pic_bytes, whole = bytes / 8;
    struct fm_grain_cfg g = m->g;
    for (uint32_t y = first; y < first + count; ++y) {
        unsigned char *line = data + (uintptr_t)y * stride;
        fm_scratch_cache(line, bytes, 1);          /* invalidate before the uncached read */
        fm_plane_read(buf, line, whole * 8);
        fm_grain_row(buf, bytes, y, &g);           /* grain the whole row, same math as fm_grain_apply */
        if (y >= pic_top && y < pic_top + pic_height)
            x70_tone_rows(&tables, buf + pic_left_b, pic_bytes / 4, 1, 0, y - pic_top);  /* tone the picture */
        fm_plane_write(line, buf, whole * 8);
        fm_scratch_cache(line, bytes, 0);          /* clean after the write */
    }
}

int fm_grain_tone_merged(const void *frame_desc, const void *picture_desc)
{
    struct fm_grain_cfg g;
    fm_grain_begin(&g);
    if (!g.active)
        return 0;                                  /* grain off: not a merge case */

    const volatile uint32_t *fd = frame_desc;
    if (!fd)
        return 0;
    unsigned char *data = (unsigned char *)(uintptr_t)(fd[2] | (uint64_t)fd[3] << 32);
    uint32_t stride = fd[8], bytes = fd[9], height = fd[10];
    if (!data || ((uintptr_t)data & 7) || (stride & 7) || bytes < 8 || (bytes & 7) ||
        stride < bytes || !height || bytes > FM_SCRATCH_ROW)
        return 0;

    const volatile uint32_t *pd = picture_desc;
    if (!pd)
        return 0;
    uint64_t pic_addr = pd[2] | (uint64_t)pd[3] << 32;
    uint32_t pic_pitch = pd[8], pic_bytes = pd[9], pic_height = pd[10];
    if (!pic_addr || (pic_bytes & 3) || !pic_bytes || !pic_height || pic_pitch != stride)
        return 0;
    uint64_t frame_base = (uint64_t)(uintptr_t)data;
    if (pic_addr < frame_base)
        return 0;
    uint64_t off = pic_addr - frame_base;
    uint32_t pic_top = (uint32_t)(off / stride), pic_left_b = (uint32_t)(off % stride);
    if ((pic_left_b & 3) || pic_left_b + pic_bytes > bytes || pic_top + pic_height > height)
        return 0;                                  /* picture not a clean sub-rectangle of the frame */
    if (!fm_tone_begin(&tables, pic_bytes / 2, pic_height))
        return 0;                                  /* tone off: not a merge case */

    uint64_t t0 = ticks();
    fm_grain_row((unsigned char *)fm_scratch[0], 0, 0, &g);   /* builds the shared grain table before any lane */
    merge_pass = (struct merge_pass){data, stride, bytes, pic_top, pic_height, pic_left_b, pic_bytes, g};
    fm_smp_parallel_for(height, 16, merge_rows, &merge_pass);   /* smp_pool.c: rows across the cores */
    fm_merge_ticks = (uint32_t)(ticks() - t0);
    ++fm_merge_runs;
    ++fm_grain_runs, ++fm_tone_runs;               /* both effects ran (one pass) */
    return 1;
}
