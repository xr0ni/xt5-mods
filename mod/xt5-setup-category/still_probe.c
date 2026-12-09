/* Read-only still-path probe (notes/xt5-still-plane-hook.md). Two hooks record their arguments and
 * the first 48 bytes of the plane descriptor per call into a ring, then call stock with all eight
 * argument registers unchanged; menu.c writes new entries to FUJIMOD\DIAG.TXT at the next MENU
 * open. No pixel is read and nothing is written from the capture path.
 *   B: still_step_preview_resize's first BL to still_plane_resize (main plane -> large preview);
 *      the still effects run here (leaks.c), so the primary, its preview and its thumbnail show them.
 *   A: still_compress's BL to still_jpeg_encode_start (each JPEG component; primary = 0/0).
 *   J: after A's stock call returns, the encoder's source descriptor and request (record_jpeg). */
#include <stdbool.h>
#include <stdint.h>
#include "x70mod.h"
#include "fm_target.h"
#include "still_probe.h"
#include "leaks.h"
#include "xpan.h"
#include "trace.h"
#include "scratch.h"

typedef uint64_t (*stock8)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
extern int still_step_preview_resize(void *shot);
extern int still_plane_resize(void *shot, const void *source, void *destination, void *arg3);
extern int still_compress(void *shot, int step);
extern int still_jpeg_encode_start(void *shot, const unsigned *component, const void *plane, ...);

struct fm_still_record fm_still_ring[FM_STILL_RING];
volatile uint32_t fm_still_count;

static void record(char site, uint32_t component, uint32_t index, const void *descriptor)
{
    uint32_t n = fm_still_count;
    struct fm_still_record *r = &fm_still_ring[n % FM_STILL_RING];
    r->sequence = n + 1;
    r->site = (uint32_t)site;
    r->component = component;
    r->index = index;
    const volatile uint32_t *d = descriptor;
    for (unsigned i = 0; i < FM_STILL_WORDS; ++i)
        r->words[i] = d ? d[i] : 0;
    fm_still_count = n + 1;
}

/* Aspect-crop P0 (read-only): after stock's encode, what the encoder was given. still_jpeg_encode_start
 * fills the static JPEG source descriptor 0x38ab288 (+8 width px, +0xc row padding px, +0x10 height,
 * +0x18 source address; +0/+4 zero) and uses the default request 0x3d985c0 (still_compress passes no
 * request). Both are plain APP_B data that stock CPU code reads and writes. */
#ifndef FM_STILL_JPEG_SOURCE_ADDR
#define FM_STILL_JPEG_SOURCE_ADDR 0x038ab288ul       /* X-T5 4.31; other targets: fm_target.h */
#define FM_STILL_JPEG_REQUEST_ADDR 0x03d985c0ul
#endif
#define JPEG_SOURCE ((const volatile uint32_t *)(uintptr_t)FM_STILL_JPEG_SOURCE_ADDR)
#define JPEG_REQUEST ((const volatile uint32_t *)(uintptr_t)FM_STILL_JPEG_REQUEST_ADDR)

/* FM_STILL_SETTINGS_GATE (fm_target.h): every hook passes straight through until the mod settings were read on a UI task
 * (store.c), so the still task never reads the SD card. X-T5: no gate. */
#ifndef FM_STILL_SETTINGS_GATE
#define FM_STILL_SETTINGS_GATE 0
#endif
#if FM_STILL_SETTINGS_GATE
bool fm_settings_loaded(void);
#endif
/* FM_XC_BURST_SKIP (fm_target.h): a still whose previous still is still encoding gets no effects (below). X-T5: on. */
#ifndef FM_XC_BURST_SKIP
#define FM_XC_BURST_SKIP 1
#endif

static void record_jpeg(uint32_t component, uint32_t index)
{
    uint32_t n = fm_still_count;
    struct fm_still_record *r = &fm_still_ring[n % FM_STILL_RING];
    static const uint8_t source_words[9] = {0, 1, 2, 3, 4, 5, 6, 7, 18};   /* +0..+0x1c, +0x48 */
    r->sequence = n + 1;
    r->site = 'J';
    r->component = component;
    r->index = index;
    for (unsigned k = 0; k < 9; ++k)
        r->words[k] = JPEG_SOURCE[source_words[k]];
    r->words[9] = JPEG_REQUEST[0];                 /* +0x00 lo: output address (INFERRED) */
    r->words[10] = JPEG_REQUEST[1];                /* +0x04 hi */
    r->words[11] = JPEG_REQUEST[4];                /* +0x10: output size (INFERRED) */
    fm_still_count = n + 1;
}

/* STALL.TXT test (menu.c settings_load, FUJIMOD\STALL.TXT holding milliseconds, 1..10000): hook B waits that
 * long and runs NO effects, so a camera run tells whether the length of the stall alone makes the camera
 * freeze (the effects' 0.5-2.5 s here are the suspect) or whether the effects' work itself does. 0 = off. */
uint32_t fm_stall_ms;
extern uint64_t fm_clock_hz;                   /* datestamp.c */

static void stall(uint32_t ms)
{
    uint64_t hz = fm_clock_hz ? fm_clock_hz : 10000000u, t0, t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t0));
    do
        __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    while (t - t0 < hz / 1000u * ms);
}

uint64_t fm_still_probe_resize(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3,
                               uint64_t x4, uint64_t x5, uint64_t x6, uint64_t x7)
{
#if FM_STILL_SETTINGS_GATE
    if (!fm_settings_loaded())
        return ((stock8)(uintptr_t)&still_plane_resize)(x0, x1, x2, x3, x4, x5, x6, x7);
#endif
    /* Burst (CL/CH): the stock JPEG encode of the previous still waits until this hook returns (camera trace
     * 2026-12-05: encodes took 2-3 s instead of 55 ms, each ending as the next still's effects ended), and
     * after six such frames the camera stopped taking stills with every hook returned. So a still whose
     * previous still is still in its encode (a hook in progress) gets no effects: the burst keeps moving.
     * FM_XC_BURST_SKIP 0 (fm_target.h): every still gets its effects, as before (not seen on that target). */
    uint32_t busy = fm_trace_log.still_depth;
    fm_trace_still_enter('B', 0);              /* trace.h: begin/end of every step, for the hang trace */
    record('B', 0, 0, (const void *)x1);
    if (FM_XC_BURST_SKIP && busy) {
        fm_trace(FM_EV_FX_SKIPPED, busy, 0);
        fm_trace(FM_EV_FX, FM_FX_STOCK_RESIZE, 0);
        uint64_t stock = ((stock8)(uintptr_t)&still_plane_resize)(x0, x1, x2, x3, x4, x5, x6, x7);
        fm_trace(FM_EV_FX_DONE, FM_FX_STOCK_RESIZE, 0);
        fm_trace_still_leave('B');
        return stock;
    }
    if (fm_stall_ms) {                         /* STALL.TXT test: the wait alone, no effects */
        fm_trace(FM_EV_FX, FM_FX_STALL, fm_stall_ms);
        stall(fm_stall_ms);
        fm_trace(FM_EV_FX_DONE, FM_FX_STALL, fm_stall_ms);
        fm_trace(FM_EV_FX, FM_FX_STOCK_RESIZE, 0);
        uint64_t stock = ((stock8)(uintptr_t)&still_plane_resize)(x0, x1, x2, x3, x4, x5, x6, x7);
        fm_trace(FM_EV_FX_DONE, FM_FX_STOCK_RESIZE, 0);
        fm_trace_still_leave('B');
        return stock;
    }
    fm_plane_alias_begin((const void *)x1);              /* plane_alias.c: cached reads for the effects below */
#define FX(id, call) (fm_trace(FM_EV_FX, (id), 0), (call), fm_trace(FM_EV_FX_DONE, (id), 0))
    FX(FM_FX_JPEG, fm_jpeg_apply());                       /* jpeg.c: JPEG MAX, before the encodes */
    FX(FM_FX_LUT, fm_lut_apply((const void *)x1));         /* lut.c: LUT grade first, so every effect sits on the graded picture */
    FX(FM_FX_HALATION, fm_halation_apply((const void *)x1));   /* halo.c: HALATION on the clean frame, before leaks */
    FX(FM_FX_LEAKS, fm_leaks_apply((const void *)x1));     /* leaks.c: LIGHT LEAKS */
    const void *picture = fm_xpan_picture_plane((const void *)x1);   /* tone.c: TONE on the composed picture */
    fm_trace(FM_EV_FX, FM_FX_GRAIN_TONE, 0);
    bool merged = fm_grain_tone_merged((const void *)x1, picture);   /* GRAIN+TONE in one read pass when both on; */
    fm_trace(FM_EV_FX_DONE, FM_FX_GRAIN_TONE, merged);
    if (!merged) {                                         /* else the separate passes (either may be off) */
        FX(FM_FX_GRAIN, fm_grain_apply((const void *)x1));
        FX(FM_FX_TONE, fm_tone_apply(picture));
    }
    FX(FM_FX_MATTE, fm_matte_apply((const void *)x1));     /* matte.c: MATTE scales the picture inside its border */
    const void *framed = fm_xpan_band_plane((const void *)x1);   /* xpan.c: the saved window (crop/matte) */
    FX(FM_FX_BORDERS, fm_borders_apply(framed));           /* borders.c: FILM BORDERS */
    FX(FM_FX_STAMP, fm_stamp_apply(framed));               /* datestamp.c: DATE STAMP, last */
#undef FX
    fm_plane_alias_end();                                  /* no cached plane lines left for stock */
    fm_trace(FM_EV_FX, FM_FX_STOCK_RESIZE, 0);
    uint64_t result = ((stock8)(uintptr_t)&still_plane_resize)(x0, x1, x2, x3, x4, x5, x6, x7);
    fm_trace(FM_EV_FX_DONE, FM_FX_STOCK_RESIZE, 0);
    fm_trace_still_leave('B');
    return result;
}
X70_HOOK_CALL(still_step_preview_resize, still_plane_resize, 1, fm_still_probe_resize);

uint64_t fm_still_probe_encode(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3,
                               uint64_t x4, uint64_t x5, uint64_t x6, uint64_t x7)
{
#if FM_STILL_SETTINGS_GATE
    if (!fm_settings_loaded())
        return ((stock8)(uintptr_t)&still_jpeg_encode_start)(x0, x1, x2, x3, x4, x5, x6, x7);
#endif
    const volatile uint32_t *component = (const volatile uint32_t *)x1;
    uint32_t c = component ? component[0] : ~0u, i = component ? component[1] : ~0u;
    /* xpan.c: the primary of a stock 3:2 still may get a cropped descriptor copy; its thumbnail and
     * preview canvases get black rows outside the band. The record shows what stock is given. */
    fm_trace_still_enter('A', c);
    uint64_t plane = (uint64_t)(uintptr_t)fm_xpan_before((const void *)x0, c, i, (const void *)x2);
    record('A', c, i, (const void *)plane);
    fm_trace(FM_EV_FX, FM_FX_STOCK_ENCODE, c);
    uint64_t result = ((stock8)(uintptr_t)&still_jpeg_encode_start)(x0, x1, plane, x3, x4, x5, x6, x7);
    fm_trace(FM_EV_FX_DONE, FM_FX_STOCK_ENCODE, c);
    fm_xpan_after();
    record_jpeg(c, i);
    fm_trace_still_leave('A');
    return result;
}
X70_HOOK_CALL(still_compress, still_jpeg_encode_start, 1, fm_still_probe_encode);
