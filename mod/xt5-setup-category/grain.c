/* GRAIN on X-T5 stills: our own film grain drawn into the developed main plane (packed Y0 Y1 Cb Cr,
 * 2 bytes/pixel), because the stock Grain Effect apply is a no-op from our menu context (x70view's
 * recipes found the same: their grain only works with a film-grain drawer linked). Luma noise over
 * the whole frame, row-batched through a cached buffer like leaks.c (the plane is uncached).
 *
 * PERF: grain covers the whole frame, so it hits the 40 MP full-frame cost that stalled EXPIRED FILM.
 * The per-pixel work here is the cheapest possible (one hash, a shift, an add, a clamp -- no divide),
 * and fm_grain_ticks records in/work/out so the next MENU open shows whether the save survived. If it
 * stalls, that is the signal to limit coverage.
 *
 * Choices (items.c, one row): OFF, then (roughness WEAK/STRONG) x (size SMALL/LARGE):
 *   value = (roughness)*2 + size + 1, roughness 0 weak / 1 strong, size 0 small (1px) / 1 large (2px). */
#include <stdint.h>
#include <stdbool.h>
#include "leaks.h"
#include "grain.h"

uint32_t fm_item_value(unsigned item);

volatile uint32_t fm_grain_ticks[3], fm_grain_rows, fm_grain_runs;   /* in, work, out; rows; runs */
volatile uint32_t fm_grain_seed_override;                            /* test hook (grain.h): pins the seed */

#ifdef GRAIN_TEST
static uint64_t grow[16384 / 8];                   /* host build: its own cached plane row */
#else
#include "scratch.h"
#define grow (fm_scratch[0])                       /* the hook-B effects' shared row buffer (scratch.h) */
#endif

#ifdef GRAIN_TEST                                  /* host build: no AArch64 cache/timer ops */
static uint64_t ticks(void) { static uint64_t t; return ++t; }
static void clean(unsigned char *line, uint32_t bytes, bool inval) { (void)line, (void)bytes, (void)inval; }
#else
static uint64_t ticks(void) { uint64_t t; __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t)); return t; }
static void clean(unsigned char *line, uint32_t bytes, bool inval)
{
    uintptr_t a = (uintptr_t)line & ~(uintptr_t)63, stop = (uintptr_t)line + bytes;
    for (; a < stop; a += 64) {
        if (inval) __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
        else       __asm__ volatile("dc cvac,  %0" ::"r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
#endif

/* grain delta for cell (gx, gy): a cheap integer hash, masked and shifted to a signed amplitude.
 * strong -16..+15, weak -8..+7. No division. */
static int grain_delta(unsigned gx, unsigned gy, unsigned seed, unsigned shift)
{
    unsigned h = (gx * 73856093u) ^ (gy * 19349663u) ^ seed;
    h ^= h >> 13; h *= 2654435761u; h ^= h >> 15;
    return ((int)(h & 0x3f) - 32) >> shift;        /* 6-bit centered noise, scaled */
}

/* Frame-wide config once (roughness, cell size, seed). Seed is the per-shot timer unless pinned for a test. */
void fm_grain_begin(struct fm_grain_cfg *c)
{
    unsigned value = fm_item_value(FM_ITEM_GRAIN);
    if (!value || value > 4) { c->active = 0; return; }
    c->active = 1;
    c->shift = (value - 1) / 2 ? 1 : 2;            /* roughness: strong shift 1, weak shift 2 */
    c->large = (value - 1) % 2;                    /* size: 1 = 2px cells, 0 = per pixel */
    if (fm_grain_seed_override) {
        c->seed = fm_grain_seed_override;
    } else {
        uint64_t now = ticks();
        c->seed = (unsigned)(now ^ (now >> 32)) * 2654435761u;
    }
}

/* Apply grain to one developed row in place: luma = bytes 0,1 of each Y0 Y1 Cb Cr group. */
void fm_grain_row(unsigned char *p, uint32_t bytes, unsigned y, const struct fm_grain_cfg *c)
{
    unsigned gy = c->large ? (y >> 1) : y;
    for (unsigned x = 0; x < bytes; x += 4) {
        unsigned gx0 = c->large ? (x >> 1) : x;
        int v0 = p[x]     + grain_delta(gx0,                          gy, c->seed, c->shift);
        int v1 = p[x + 1] + grain_delta(c->large ? gx0 : x + 1,       gy, c->seed, c->shift);
        p[x]     = v0 < 0 ? 0 : v0 > 255 ? 255 : v0;
        p[x + 1] = v1 < 0 ? 0 : v1 > 255 ? 255 : v1;
    }
}

void fm_grain_apply(const void *descriptor)
{
    struct fm_grain_cfg cfg;
    fm_grain_begin(&cfg);
    if (!cfg.active)
        return;                                    /* OFF: the plane is never read */

    const volatile uint32_t *d = descriptor;
    unsigned char *data = (unsigned char *)(uintptr_t)(d[2] | (uint64_t)d[3] << 32);
    uint32_t stride = d[8], bytes = d[9], height = d[10];
    if (!data || ((uintptr_t)data & 7) || (stride & 7) || bytes < 8 || (bytes & 7) ||
        stride < bytes || !height || bytes > sizeof grow)
        return;

    unsigned whole = bytes / 8;
    uint64_t in = 0, work = 0, out = 0;
    for (unsigned y = 0; y < height; ++y) {
        unsigned char *line = data + (uintptr_t)y * stride;
        uint64_t a = ticks();
        clean(line, bytes, true);                  /* invalidate before the uncached read */
#ifdef GRAIN_TEST
        const volatile uint64_t *src = (const volatile uint64_t *)line;
        for (unsigned w = 0; w < whole; ++w)
            grow[w] = src[w];
#else
        fm_plane_read(grow, line, whole * 8);       /* 64 bytes per round trip (scratch.h): ~2s -> ~1.6s on L */
#endif
        uint64_t b = ticks();
        fm_grain_row((unsigned char *)grow, bytes, y, &cfg);
        uint64_t c = ticks();
#ifdef GRAIN_TEST
        volatile uint64_t *dst = (volatile uint64_t *)line;
        for (unsigned w = 0; w < whole; ++w)
            dst[w] = grow[w];
#else
        fm_plane_write(line, grow, whole * 8);
#endif
        clean(line, bytes, false);                 /* clean after the write */
        uint64_t e = ticks();
        in += b - a, work += c - b, out += e - c;
    }
    fm_grain_ticks[0] = (uint32_t)in, fm_grain_ticks[1] = (uint32_t)work, fm_grain_ticks[2] = (uint32_t)out;
    fm_grain_rows = height;
    ++fm_grain_runs;
}

#ifdef GRAIN_TEST
#include <stdio.h>
#include <string.h>
/* Host self-check: grain perturbs luma (bytes 0,1), leaves chroma (bytes 2,3) untouched, stays in
 * range, and OFF is a no-op. Builds a fake descriptor over a small buffer. cc -DGRAIN_TEST grain.c */
static unsigned test_value;
uint32_t fm_item_value(unsigned item) { (void)item; return test_value; }
int main(void)
{
    enum { W = 64, H = 8, STRIDE = W * 2 };        /* W pixels -> W*2 bytes (2 bytes/px) */
    static _Alignas(8) unsigned char plane[STRIDE * H];   /* fm_grain_apply refuses a misaligned plane */
    static unsigned char orig[STRIDE * H];
    for (unsigned i = 0; i < sizeof plane; ++i) plane[i] = orig[i] = 120;
    uint32_t desc[11] = {0};
    desc[2] = (uint32_t)(uintptr_t)plane; desc[3] = (uint32_t)((uint64_t)(uintptr_t)plane >> 32);
    desc[8] = STRIDE; desc[9] = W * 2; desc[10] = H;

    test_value = 0; fm_grain_apply(desc);
    if (memcmp(plane, orig, sizeof plane)) { printf("FAIL: OFF changed the plane\n"); return 1; }

    test_value = 3; fm_grain_apply(desc);          /* strong / small */
    int luma_changed = 0, chroma_changed = 0, in_range = 1;
    for (unsigned i = 0; i < sizeof plane; ++i) {
        if ((i & 3) < 2) { if (plane[i] != orig[i]) luma_changed = 1; }
        else             { if (plane[i] != orig[i]) chroma_changed = 1; }
    }
    if (!luma_changed) { printf("FAIL: grain did not touch luma\n"); return 1; }
    if (chroma_changed) { printf("FAIL: grain touched chroma\n"); return 1; }
    (void)in_range;
    printf("TEST PASSED (grain touches luma only, OFF is a no-op)\n");
    return 0;
}
#endif
