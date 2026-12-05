/* DESQUEEZE (video live-view, XP5): unsqueeze an anamorphic picture on the rear LCD + EVF by compressing
 * the movie picture's output height and recentering it (black bars), leaving the recorded file stock.
 * Ported from jacintosalz's X-H2S 7.30 Movie desqueeze (justjake/x70view#1992), which hooks the slot-1
 * call to the picture-geometry setter. On the X-T5 the setter sub_2D07B0C(slot, geom) is a wrapper that
 * applies the 0x24-byte geometry to BOTH pipe handles (LCD 0x38a86e0 + EVF 0x38a86f0), so one hook on its
 * slot-1 call site inside movie_display_apply (sub_2CE8340, 1st BL) covers both displays.
 *
 * PHASE 1 (this file): a READ-ONLY probe. It captures the slot-1 geometry and the movie/mode state on the
 * camera so we can confirm the field offsets and MEASURE the X-T5's movie picture dims (the verified-layout
 * gate is body-specific, like the X-H2S) BEFORE writing anything. No geometry is modified yet. */
#include <stdint.h>
#include "x70mod.h"

/* The 0x24-byte picture geometry (fm_movie_picture.h): u16 x,y,source_width,source_height,output_width,
 * output_height,stride,reserved; u32 control10,control14; u8 opacity,pad[3]; u32 control1c,control20. */
extern uint64_t display_set_geometry(unsigned slot, const void *geom);   /* sub_2D07B0C (both pipes) */
extern void movie_display_apply(void);                                   /* sub_2CE8340 (hook caller) */

volatile uint32_t fm_dsq_seen;              /* slot-1 geometry applies captured */
volatile uint32_t fm_dsq_geom[9];           /* the raw 0x24-byte geometry, last apply */
volatile uint32_t fm_dsq_movie, fm_dsq_mode, fm_dsq_outh;   /* movie flag, shooting mode, out_h override */

uint64_t fm_desqueeze_probe(unsigned slot, const void *geom)
{
    const volatile uint32_t *g = geom;
    if (g) {
        for (unsigned i = 0; i < 9; ++i)
            fm_dsq_geom[i] = g[i];
        fm_dsq_movie = *(const volatile uint32_t *)(uintptr_t)0x3D86D98u;   /* live-view movie/aspect flag */
        fm_dsq_mode  = *(const volatile uint32_t *)(uintptr_t)0x266CB74u;   /* shooting mode (Movie == 45?) */
        fm_dsq_outh  = *(const volatile uint32_t *)(uintptr_t)0x3D86D34u;   /* out_h override */
        ++fm_dsq_seen;
    }
    return display_set_geometry(slot, geom);                                /* pass through unchanged */
}
X70_HOOK_CALL(movie_display_apply, display_set_geometry, 1, fm_desqueeze_probe);
