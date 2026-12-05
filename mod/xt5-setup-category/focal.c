/* Focal UI driver (mod side, FP-free). Owns the output buffer and calls the lib/focal-ui renderer, so the
 * whole Focal float pipeline stays in the lib and the mod's -mgeneral-regs-only hook code only composites
 * the finished RGBA onto the OSD plane. Phase 1: a 16x16 marker, gated behind the FOCAL UI menu toggle
 * (COMPOSE), to prove jacintosalz's XP5 software-OSD pipeline (justjake/x70view#1993) renders on this body.
 * fm_focal_rgba / fm_focal_built are mod symbols so the emulator and DIAG can see them. */
#include <stdint.h>
#include "osd.h"

enum { FM_FOCAL_W = 16, FM_FOCAL_H = 16, FM_FOCAL_X = 40, FM_FOCAL_Y = 60 };

uint8_t fm_focal_rgba[FM_FOCAL_W * FM_FOCAL_H * 4];   /* straight RGBA8 */
volatile uint32_t fm_focal_built;                     /* 1 once the marker rasterizes */
/* Phase-1 bring-up gate: default ON so the render-test marker shows on live view (there is no menu toggle
 * yet -- adding a stock one hit the firmware's 13 text-slot limit, which is the very thing Focal UI exists
 * to escape; the real toggle arrives with the Focal menu). The emulator clears it for osd_check. */
volatile uint32_t fm_focal_on = 1;

extern int fm_focal_render_marker(uint8_t *rgba, int w, int h);   /* lib/focal-ui (does the float work) */

/* Render the marker once into fm_focal_rgba; returns 1 when ready. used+retain: it is only called (inlined)
 * from fm_focal_draw, but the emulator's focal_check calls it by symbol to verify the renderer on-ISA. */
__attribute__((used, retain)) int fm_focal_marker(void)
{
    if (!fm_focal_built)
        fm_focal_built = (uint32_t)fm_focal_render_marker(fm_focal_rgba, FM_FOCAL_W, FM_FOCAL_H);
    return (int)fm_focal_built;
}

/* Composite the Focal-rendered marker onto a live-view plane when FOCAL UI is ON. One fm_osd_line per row
 * (the plane is non-cacheable), merging equal adjacent pixels into runs. */
void fm_focal_draw(const struct fm_osd *osd)
{
    if (!fm_focal_on)                       /* OFF: leave the plane alone */
        return;
    if (!fm_focal_marker())
        return;
    for (unsigned y = 0; y < FM_FOCAL_H; ++y) {
        struct fm_osd_run runs[FM_FOCAL_W];
        unsigned n = 0;
        for (unsigned x = 0; x < FM_FOCAL_W; ++x) {
            const uint8_t *p = &fm_focal_rgba[(y * FM_FOCAL_W + x) * 4];
            if (!p[3])                      /* transparent pixel */
                continue;
            uint32_t color = FM_OSD_RGBA(p[0], p[1], p[2], p[3]);
            unsigned px = FM_FOCAL_X + x;
            if (n && runs[n - 1].x1 == px && runs[n - 1].color == color)
                runs[n - 1].x1 = px + 1;
            else
                runs[n++] = (struct fm_osd_run){px, px + 1, color};
        }
        if (n)
            fm_osd_line(osd, FM_FOCAL_Y + y, runs, n);
    }
}
