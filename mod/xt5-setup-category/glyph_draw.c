/* Blit a 12x12 glyph: each scanline's set bits are drawn as merged horizontal runs. */
#include "glyph.h"

void fm_glyph(const struct fm_osd *o, enum xc_glyph g, int x, int y, uint32_t c)
{
    for (int ry = 0; ry < 12; ++ry) {
        unsigned bits = fm_glyph_rows[g][ry];
        int rx = 0;
        while (bits) {
            if (bits & 1u) {
                int start = rx;
                while (bits & 1u) { bits >>= 1; ++rx; }
                fm_osd_span(o, (unsigned)(y + ry), (unsigned)(x + start), (unsigned)(x + rx), c);
            } else {
                bits >>= 1;
                ++rx;
            }
        }
    }
}

/* Blit a glyph scaled by num/den (nearest-neighbour), for the enlarged footer. Source is 12 rows x up to
 * 16 cols; each destination pixel samples source (dy*den/num, dx*den/num) and set runs are merged per row. */
void fm_glyph_scaled(const struct fm_osd *o, enum xc_glyph g, int x, int y, uint32_t c, int num, int den)
{
    int dh = 12 * num / den, dw = 16 * num / den;
    for (int dy = 0; dy < dh; ++dy) {
        unsigned bits = fm_glyph_rows[g][dy * den / num];
        int start = -1;
        for (int dx = 0; dx <= dw; ++dx) {
            int on = dx < dw && ((bits >> (dx * den / num)) & 1u);
            if (on && start < 0) start = dx;
            else if (!on && start >= 0) { fm_osd_span(o, (unsigned)(y + dy), (unsigned)(x + start), (unsigned)(x + dx), c); start = -1; }
        }
    }
}
