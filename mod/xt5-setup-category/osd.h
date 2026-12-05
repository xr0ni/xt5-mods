#ifndef FM_XT5_OSD_H
#define FM_XT5_OSD_H

#include <stdbool.h>
#include <stdint.h>

/* One converted OSD plane, after the stock converter and before it is installed (osd.c). Line y
 * is lengths[y] bytes of 5-byte records (alpha, blue, green, red, run - 1) at lines + y * stride
 * that cover exactly width pixels. */
struct fm_osd {
    uint8_t *lines;
    uint16_t *lengths;
    unsigned width, height, stride;
};

/* Record color: the bytes A, B, G, R little-endian (X-H2S camera-verified; alpha 0 transparent). */
#define FM_OSD_RGBA(r, g, b, a) \
    ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(g) << 16 | (uint32_t)(r) << 24)

/* A span [x0, x1) of one color. blend 0 (the default in an initializer): the span replaces what is under it;
 * 1..255: the color is mixed over the line's own pixels at blend/255 (smooth text edges, camfont). */
struct fm_osd_run {
    unsigned x0, x1;
    uint32_t color;
    unsigned blend;
};

/* Paint runs (sorted by x0, not overlapping) into line y in one pass over the line; the buffers
 * are non-cacheable, so draw a line's spans together. False (line unchanged) for a line that is
 * malformed or would not fit. */
bool fm_osd_line(const struct fm_osd *osd, unsigned y, const struct fm_osd_run *runs, unsigned count);
bool fm_osd_span(const struct fm_osd *osd, unsigned y, unsigned x0, unsigned x1, uint32_t color);
/* Paint `color` UNDER line y's graphics in [x0, x1): only transparent pixels (alpha 0) change; the
 * stock info (any record with alpha) is kept as converted. False (line unchanged) as fm_osd_line. */
bool fm_osd_under(const struct fm_osd *osd, unsigned y, unsigned x0, unsigned x1, uint32_t color);
void fm_osd_fill(const struct fm_osd *osd, unsigned x0, unsigned y0, unsigned x1, unsigned y1, uint32_t color);
/* Takeover base: replace line y with one full-width run of `color` (discards stock records). After it, the
 * overlay funcs above draw onto the line. For a full-screen menu: graphite base per line, then bars + text. */
bool fm_osd_base(const struct fm_osd *osd, unsigned y, uint32_t color);
void fm_osd_frame(const struct fm_osd *osd, unsigned x0, unsigned y0, unsigned x1, unsigned y1,
                  unsigned thickness, uint32_t color);

/* Drawers: called for every converted plane (rear LCD, EVF, HDMI) on the stock GUI task, one
 * plane at a time. Keep stack use small (static state): the task's stack size is unknown. */
void fm_osd_draw(const struct fm_osd *osd);

/* Credits wordmark (credits.c), drawn top-left on every live-view plane, hidden while MENU is open. */
void fm_credits_draw(const struct fm_osd *osd);

/* Focal UI overlay (focal.c): composites the Focal software-renderer output onto the plane when FOCAL UI
 * is ON (jacintosalz #1993). Phase 1: a 16x16 render-test marker. */
void fm_focal_draw(const struct fm_osd *osd);

/* Xcape UI (xcape.c): the full-screen custom menu (graphite + bone, Michroma). When fm_xcape_on, it takes
 * over the whole plane (fm_osd_base graphite per line, then the UI). Phase 1: canvas test. */
extern volatile uint32_t fm_xcape_on;
void fm_xcape_draw(const struct fm_osd *osd);

/* Overlays are drawn only while ui_mode is REC (osd.c). Diagnostics: the last 16 ui_mode changes seen
 * at a converted plane {plane number, current, previous, pending}, the change count, planes skipped. */
extern volatile uint32_t fm_osd_mode_log[16][4], fm_osd_mode_changes, fm_osd_skipped_frames;

#endif
