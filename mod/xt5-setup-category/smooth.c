/* Vendored unchanged from FujiMod decomp/mods/lib/film-border (x70view), built with the mod flags. */
/* Edge printing in smooth glyphs (lib/film-border/smooth.h): the glyph bitmaps are scaled
 * to the capital height with bilinear sampling and blended over the raster by their
 * coverage, so the picture shows through the letters' edges. */
#include "x70_film_border.h"
#include "smooth.h"

#ifdef XPP_BORDER_FONT_INDEXED
#include "xpp/font_smooth_indexed.generated.c"

static const unsigned char *unpack_row(unsigned int index, int row, unsigned char *out)
{
    const unsigned char *p, *end;
    unsigned int slot;
    unsigned char *pixels = out;
    if (row < 0 || row >= (int)X70_SMOOTH_ROWS)
        return 0;
    slot = index * X70_SMOOTH_ROWS + (unsigned int)row;
    p = packed_rows + packed_row_offsets[slot];
    end = packed_rows + packed_row_offsets[slot + 1];
    while (p < end) {
        unsigned int code = *p++, count;
        if (code < 0x80u) {
            for (count = code + 1u; count; --count)
                *out++ = *p++;
        } else {
            unsigned char value = (code & 0x40u) ? 255u : 0u;
            for (count = (code & 0x3fu) + 1u; count; --count)
                *out++ = value;
        }
    }
    return pixels;
}
#else
static const unsigned char *bitmap_row(const unsigned char *bitmap, unsigned int cols, int row)
{
    return row >= 0 && row < (int)X70_SMOOTH_ROWS ? bitmap + row * cols : 0;
}
#endif

unsigned int x70_border_glyph(unsigned int c);

static unsigned int advance(unsigned int index, unsigned int cap)
{
    return (x70_border_smooth_cols[index] * cap + X70_SMOOTH_CAP / 2) / X70_SMOOTH_CAP;
}

unsigned int x70_border_smooth_width(const char *s, unsigned int cap)
{
    unsigned int width = 0;
    for (; s && *s && *s != '|'; ++s)
        width += advance(x70_border_glyph((unsigned char)*s), cap);
    return width;
}

static unsigned int source(const unsigned char *row, unsigned int cols, int col)
{
    if (!row || col < 0 || col >= (int)cols)
        return 0;
    return row[col];
}

/* One glyph with its left edge at x and bitmap row 0 at y, pixels at x_end and beyond left alone. */
static void glyph(const struct x70_border_raster *r, unsigned int index, int x, int y, unsigned int cap,
                  int x_end, unsigned int ink, unsigned int alpha)
{
#ifdef XPP_BORDER_FONT_INDEXED
    unsigned char row0[X70_SMOOTH_MAX_COLS], row1[X70_SMOOTH_MAX_COLS];
#else
    const unsigned char *bitmap = x70_border_smooth_data + x70_border_smooth_offset[index];
#endif
    unsigned int cols = x70_border_smooth_cols[index], width = advance(index, cap);
    unsigned int height = (X70_SMOOTH_ROWS * cap + X70_SMOOTH_CAP / 2) / X70_SMOOTH_CAP, row;
    unsigned int step = (X70_SMOOTH_CAP << 16) / cap;
    int first = x & ~1, last = x + (int)width;
    if (last > x_end)
        last = x_end;
    for (row = 0; row < height; ++row) {
        int sy = (int)(row * step + step / 2) - 0x8000, iy = sy >> 16, px;
        unsigned int fy = (unsigned int)sy & 0xffff;
        unsigned int *word;
        const unsigned char *upper, *lower;
        if (y + (int)row < 0 || y + (int)row >= (int)r->height)
            continue;
#ifdef XPP_BORDER_FONT_INDEXED
        upper = unpack_row(index, iy, row0);
        lower = unpack_row(index, iy + 1, row1);
#else
        upper = bitmap_row(bitmap, cols, iy);
        lower = bitmap_row(bitmap, cols, iy + 1);
#endif
        word = (unsigned int *)(r->data + (unsigned int)(y + (int)row) * r->stride) + first / 2;
        for (px = first; px < last; px += 2, ++word) {
            unsigned int c[2], k;
            for (k = 0; k < 2; ++k) {
                int pixel = px + (int)k - x;
                int sx, ix;
                unsigned int fx, a, b;
                c[k] = 0;
                if (pixel < 0 || pixel >= (int)width || px + (int)k >= last)
                    continue;
                sx = (int)((unsigned int)pixel * step + step / 2) - 0x8000;
                ix = sx >> 16;
                fx = (unsigned int)sx & 0xffff;
                a = (source(upper, cols, ix) * (65536 - fx) + source(upper, cols, ix + 1) * fx) >> 8;
                b = (source(lower, cols, ix) * (65536 - fx) + source(lower, cols, ix + 1) * fx) >> 8;
                c[k] = (a * (65536 - fy) + b * fy) >> 24;
            }
            if (c[0] | c[1]) {
                unsigned int old = *word, mixed = 0, shift, a[4];
                a[0] = alpha * (c[0] + (c[0] >> 7)) >> 8;
                a[1] = alpha * (c[1] + (c[1] >> 7)) >> 8;
                a[2] = a[3] = (a[0] + a[1]) / 2;
                for (shift = 0; shift < 32; shift += 8)
                    mixed |= (((old >> shift & 255) * (256 - a[shift / 8]) + (ink >> shift & 255) * a[shift / 8] + 128) >> 8) << shift;
                *word = mixed;
            }
        }
    }
}

void x70_border_smooth_text(const struct x70_border_raster *r, int x, int cap_top, const char *s,
                            unsigned int cap, int x_end, unsigned int ink, unsigned int alpha)
{
    int y = cap_top - (int)((X70_SMOOTH_PAD * cap + X70_SMOOTH_CAP / 2) / X70_SMOOTH_CAP);
    for (; s && *s && *s != '|' && x < x_end; ++s) {
        unsigned int index = x70_border_glyph((unsigned char)*s);
        glyph(r, index, x, y, cap, x_end, ink, alpha);
        x += (int)advance(index, cap);
    }
}
