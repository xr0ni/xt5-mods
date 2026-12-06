/* LIGHT LEAKS on X-T5 stills (FujiMod light-leaks: lib/light-leaks does the look). Runs at the
 * preview-resize hook (still_probe.c, before the primary JPEG and its preview are encoded) on the
 * developed main plane: packed Y0 Y1 Cb Cr, 2 bytes per pixel (camera still_probe1/2).
 * Choices follow FujiMod: LIGHT LEAKS OFF/SUBTLE/STRONG, LEAK COLOR WARM/RED/RAINBOW (EXPIRED FILM
 * was removed: full-frame work outran the save step). Each shot draws its own plan from the generic timer.
 * Memory: the plan and field (about 10 KB) are static (the mod image's bss, in the arena the core
 * loads XCAPE.BIN into). Caches: the plane was written by the image engine, so the
 * changed rows are cleaned+invalidated before reading and cleaned after writing. */
#include <stdint.h>
#include "x70_light_leaks.h"
#include "leaks.h"

uint32_t fm_item_value(unsigned item);

enum { LINE = 64 };

/* Timing of the latest run (generic timer ticks; fm_leaks_timer_hz): plan+field, cache clean+invalidate
 * before, the effect, cache clean after, and the rows touched. Logged at the next MENU open (menu.c). */
volatile uint32_t fm_leaks_ticks[4], fm_leaks_rows, fm_leaks_timer_hz, fm_leaks_runs;

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

struct leak_state {
    struct x70_leak_plan plan;
    struct x70_leak_field field;
};
static struct leak_state state;                    /* about 10 KB, in the mod image's bss */
#include "scratch.h"
/* One plane row, cached (L 3:2 rows are 15,456 bytes): the hook-B effects' shared buffer (scratch.h);
 * grain.c shares fm_scratch[0] (they run one after another on the still task). */
#define row (fm_scratch[0])

static void cache_rows(unsigned char *data, uint32_t stride, uint32_t bytes, unsigned first, unsigned end, bool clean_only)
{
    for (unsigned y = first; y < end; ++y) {
        uintptr_t a = (uintptr_t)(data + (uintptr_t)y * stride) & ~(uintptr_t)(LINE - 1);
        uintptr_t stop = (uintptr_t)(data + (uintptr_t)y * stride + bytes);
        for (; a < stop; a += LINE) {
            if (clean_only)
                __asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
            else
                __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

volatile uint32_t fm_leaks_seed_override;          /* emulator: a fixed plan (0 = the timer) */

/* Emulator reference: the library over whole rows of a copy, with the plan the last fm_leaks_apply drew. */
__attribute__((used, retain)) void fm_leaks_reference(unsigned char *data, uint32_t stride, uint32_t bytes, uint32_t height)
{
    x70_leak_rows(&state.plan, &state.field, data, stride, bytes / 2, 0, height);
}

void fm_leaks_apply(const void *descriptor)
{
    unsigned value = fm_item_value(FM_ITEM_LEAKS);          /* (level - 1) * 3 + color + 1 (items.c) */
    if (!value || value > 6)
        return;                               /* costs nothing: the plane is not read */
    const volatile uint32_t *d = descriptor;
    unsigned char *data = (unsigned char *)(uintptr_t)(d[2] | (uint64_t)d[3] << 32);
    uint32_t stride = d[8], bytes = d[9], height = d[10];
    if (!data || ((uintptr_t)data & 3) || (stride & 3) || bytes < 4 || (bytes & 3) || stride < bytes || !height)
        return;
    struct leak_state *s = &state;
    uint64_t hz, now = ticks(), t0 = now;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    fm_leaks_timer_hz = (uint32_t)hz;
    unsigned seed = fm_leaks_seed_override ? fm_leaks_seed_override : (unsigned)(now ^ (now >> 32)) * 2654435761u;
    /* EXPIRED FILM removed: it touches every row of the frame and outran the save step on camera. */
    x70_leak_plan_draw(&s->plan, seed, X70_LEAK_SUBTLE + (value - 1) / 3, (value - 1) % 3, 0);
    if (!x70_leak_plan_active(&s->plan) || x70_leak_field_build(&s->plan, bytes / 2, height, &s->field))
        return;
    unsigned first, end;
    x70_leak_span(&s->plan, &s->field, bytes / 2, height, &first, &end);
    if (first >= end)
        return;
    if (((uintptr_t)data & 7) || (stride & 7) || bytes > sizeof row)
        return;
    /* Row by row through a cached copy: the plane is very likely uncached (as the OSD planes are), and
     * the effect reads and writes it a byte at a time; EXPIRED FILM touches every row of 40 MP and
     * hung the save. Each row comes in and goes out with 64-bit accesses; x70_leak_rows gives the
     * same bytes for any row buffer (lib contract). Cache lines are cleaned+invalidated before the
     * read and cleaned after the write, which is right whether the plane is cached or not. */
    uint64_t t1 = ticks(), in = 0, work = 0, out = 0;
    unsigned rows_lit = 0;
    for (unsigned y = first; y < end; ++y) {
        /* Only the pairs a glow reaches on this row are read and written (about a third of the span's
         * bytes): with no expired look x70_leak_rows touches nothing else, so the rest of the row buffer
         * may hold stale bytes. Same offsets in the buffer as in the plane; 4-byte pairs keep the
         * plane copy's alignment (buffer and plane differ by a multiple of 8). */
        unsigned lit_first, lit_end;
        if (!x70_leak_row_range(&s->field, y, bytes / 2, &lit_first, &lit_end))
            continue;
        uint32_t at = lit_first * 4, n = (lit_end - lit_first) * 4;
        unsigned char *line = data + (uintptr_t)y * stride;
        uint64_t a = ticks();
        cache_rows(line + at, 0, n, 0, 1, false);
        fm_plane_read((unsigned char *)row + at, line + at, n);
        uint64_t b = ticks();
        x70_leak_rows(&s->plan, &s->field, (unsigned char *)row, stride, bytes / 2, y, 1);
        uint64_t c = ticks();
        fm_plane_write(line + at, (unsigned char *)row + at, n);
        cache_rows(line + at, 0, n, 0, 1, true);
        ++rows_lit;
        uint64_t e = ticks();
        in += b - a, work += c - b, out += e - c;
    }
    fm_leaks_ticks[0] = (uint32_t)(t1 - t0), fm_leaks_ticks[1] = (uint32_t)in;
    fm_leaks_ticks[2] = (uint32_t)work, fm_leaks_ticks[3] = (uint32_t)out;
    fm_leaks_rows = rows_lit;
    ++fm_leaks_runs;
}
