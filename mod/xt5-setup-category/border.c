/* Vendored unchanged from FujiMod decomp/mods/lib/film-border (x70view), built with the mod flags. */
/* Film borders (lib/film-border/include/x70_film_border.h). All geometry is
 * integer arithmetic on the raster's size; every rectangle starts and ends
 * on an even pixel so each store is one Y0 Y1 Cb Cr word. */
#include "x70_film_border.h"
#include "fm_color.h"
#include "smooth.h"

/* Full-range BT.601 words of the colors (RGB in the comments); the host test
 * recomputes them from the RGB values. */
#define NEGATIVE_GROUND FM_COLOR_RGB_TO_YUYV601_WORD(78, 38, 14)      /* orange-brown rebate */
#define NEGATIVE_INK FM_COLOR_RGB_TO_YUYV601_WORD(236, 158, 52)      /* edge printing */
#define NEGATIVE_HOLE FM_COLOR_RGB_TO_YUYV601_WORD(238, 230, 214)    /* scanner light through the perforation */
#define SLIDE_GROUND FM_COLOR_RGB_TO_YUYV601_WORD(8, 8, 8)
#define SLIDE_INK FM_COLOR_RGB_TO_YUYV601_WORD(236, 236, 230)
#define SLIDE_HOLE FM_COLOR_RGB_TO_YUYV601_WORD(232, 232, 226)
#define INSTANT_GROUND FM_COLOR_RGB_TO_YUYV601_WORD(244, 242, 234)
#define THIN_GROUND FM_COLOR_RGB_TO_YUYV601_WORD(6, 6, 6)
#define CONVERSION_HOLE FM_COLOR_RGB_TO_YUYV601_WORD(0, 0, 0)        /* opaque black, neutral chroma */
#define CONVERSION_INK FM_COLOR_RGB_TO_YUYV601_WORD(250, 240, 215)   /* pale cream, light-struck print */
#define CONVERSION_ALPHA 125                    /* of 256 over the picture; the bar strip uses 80 % of it */

extern const unsigned char x70_border_font[][7];
unsigned int x70_border_smooth_width(const char *s, unsigned int cap);
void x70_border_smooth_text(const struct x70_border_raster *r, int x, int cap_top, const char *s, unsigned int cap,
                            int x_end, unsigned int ink, unsigned int alpha);
unsigned int x70_border_glyph(unsigned int c);

static unsigned int even(unsigned int v) { return v & ~1u; }

int x70_border_layout(unsigned int style, unsigned int width, unsigned int height,
                      struct x70_border_layout *out)
{
    unsigned int small = width < height ? width : height, band, used, span;
    unsigned int *words = (unsigned int *)out, n;
    if (!out || style >= X70_BORDER_STYLES || (width & 1) || small < 128)
        return -22;
    for (n = 0; n < sizeof *out / 4; ++n)
        words[n] = 0;
    out->style = style;
    out->width = width;
    out->height = height;
    switch (style) {
    case X70_BORDER_INSTANT:
        out->left = out->right = out->top = even(small * 40 / 1000);
        out->bottom = even(out->top * 7 / 2);
        out->ground = INSTANT_GROUND;
        break;
    case X70_BORDER_THIN:
        out->left = out->right = out->top = out->bottom = even(small * 12 / 1000);
        if (out->left < 2)
            out->left = out->right = out->top = out->bottom = 2;
        out->ground = THIN_GROUND;
        break;
    case X70_BORDER_CONVERSION:
        /* 35 mm film on a 120 camera: the film's 35 mm width spans the frame's short side. Perforations
         * 2.8 x 1.98 mm with 0.5 mm corners on a 4.75 mm pitch, 2 mm in from the edge (outer side). */
        out->bleed = 1;
        out->hole_w = even(small * 28 / 350);
        out->hole_h = even(small * 198 / 3500);
        out->hole_pitch = even(small * 475 / 3500);
        out->hole_radius = even(small * 5 / 350);
        out->hole_y = even(small * 20 / 350);
        if (out->hole_h < 8 || out->hole_pitch <= out->hole_w || out->hole_y + out->hole_h >= height / 2)
            return -22;
        out->holes = 1;
        out->hole_count = (width + out->hole_pitch - out->hole_w) / out->hole_pitch;
        used = out->hole_count * out->hole_pitch - (out->hole_pitch - out->hole_w);
        out->hole_x = even((width - used) / 2);
        out->top = out->bottom = out->hole_y + out->hole_h;
        /* Edge printing in the rebate between the edge and the holes: capitals 1.6 mm tall, centered. */
        out->smooth_h = even(small * 16 / 350);
        out->text_x = even(small * 30 / 350);
        out->text_top = out->text_bottom = even((out->hole_y - out->smooth_h) / 2);
        out->text_gap = even(out->smooth_h * 3);
        if (out->smooth_h < 8 || out->text_x * 2 >= width)
            out->smooth_h = 0;
        /* A DX-style bar strip the height of a hole, in the top rebate at the right end. */
        out->barcode_unit = even(small / 140);
        out->barcode_bars = 24;
        out->barcode_x = width - out->text_x;
        out->barcode_y = out->hole_y > out->hole_h ? even((out->hole_y - out->hole_h) / 2) : 0;
        out->ground = 0;
        out->hole_color = CONVERSION_HOLE;
        out->ink = CONVERSION_INK;
        out->ink_alpha = CONVERSION_ALPHA;
        break;
    default:
        band = even(height * 85 / 1000);
        if (band < 32)
            return -22;
        out->top = out->bottom = band;
        out->left = out->right = even(band / 5);
        out->holes = 1;
        out->hole_h = even(band * 36 / 100);
        out->hole_w = even(band * 52 / 100);
        out->hole_pitch = even(band * 88 / 100);
        out->hole_radius = even(band * 8 / 100);
        out->hole_y = even(band * 30 / 100 - out->hole_h / 2);
        span = width - 2 * out->left;
        out->hole_count = (span + out->hole_pitch - out->hole_w) / out->hole_pitch;
        used = out->hole_count * out->hole_pitch - (out->hole_pitch - out->hole_w);
        out->hole_x = even(out->left + (span - used) / 2);
        out->text_scale = even(band * 28 / 100 / 7);
        if (out->text_scale < 2)
            out->text_scale = 2;
        out->text_x = even(out->left + band * 6 / 10);
        out->text_top = out->text_bottom = even(band * 58 / 100);
        if (out->text_top + 7 * out->text_scale > band * 95 / 100 || out->text_x >= width - out->right)
            out->text_scale = 0;
        else
            out->text_limit = (width - out->right - out->text_x) / (6 * out->text_scale);
        out->ground = style == X70_BORDER_SLIDE ? SLIDE_GROUND : NEGATIVE_GROUND;
        out->ink = style == X70_BORDER_SLIDE ? SLIDE_INK : NEGATIVE_INK;
        out->hole_color = style == X70_BORDER_SLIDE ? SLIDE_HOLE : NEGATIVE_HOLE;
        break;
    }
    if (out->left + out->right >= width || out->top + out->bottom >= height)
        return -22;
    return 0;
}

unsigned int x70_border_text_width(const struct x70_border_layout *layout, unsigned int length)
{
    return length * 6 * layout->text_scale;
}

/* Words [x0, x1) of row y (pixels, both even). */
static void fill(const struct x70_border_raster *r, unsigned int y, unsigned int x0, unsigned int x1,
                 unsigned int word)
{
    unsigned int *p = (unsigned int *)(r->data + y * r->stride) + x0 / 2, *end = (unsigned int *)(r->data + y * r->stride) + x1 / 2;
    while (p < end)
        *p++ = word;
}

/* Words [x0, x1) of row y blended toward the ink by alpha / 256 (the picture shows through). */
static void blend(const struct x70_border_raster *r, unsigned int y, unsigned int x0, unsigned int x1,
                  unsigned int ink, unsigned int alpha)
{
    unsigned int *p = (unsigned int *)(r->data + y * r->stride) + x0 / 2, *end = (unsigned int *)(r->data + y * r->stride) + x1 / 2;
    for (; p < end; ++p) {
        unsigned int old = *p, mixed = 0, k;
        for (k = 0; k < 32; k += 8)
            mixed |= (((old >> k & 255) * (256 - alpha) + (ink >> k & 255) * alpha + 128) >> 8) << k;
        *p = mixed;
    }
}

/* One run of ink: solid in the framed styles, translucent where ink_alpha is set. */
static void paint(const struct x70_border_raster *r, const struct x70_border_layout *l, unsigned int y,
                  unsigned int x0, unsigned int x1, unsigned int alpha)
{
    if (alpha)
        blend(r, y, x0, x1, l->ink, alpha);
    else
        fill(r, y, x0, x1, l->ink);
}

/* DX-style bars the height of a hole, right-aligned to barcode_x: the seed picks each bar's width (1 or 2
 * units) and the gaps are 1 unit. Returns the strip's width, drawing only when `draw` is set. */
static unsigned int barcode(const struct x70_border_raster *r, const struct x70_border_layout *l, int draw)
{
    unsigned int pass, bar, row, total = 0, x = 0, bits;
    for (pass = 0; pass < 2; ++pass) {
        bits = l->barcode * 2654435761u + 0x9e3779b9u;
        for (bar = 0; bar < l->barcode_bars; ++bar, bits = bits * 1664525u + 1013904223u) {
            unsigned int width = (1 + (bits >> 16 & 1)) * l->barcode_unit;
            if (pass) {
                for (row = 0; draw && row < l->hole_h; ++row)
                    paint(r, l, l->barcode_y + row, x, x + width, l->ink_alpha * 8 / 10);
                x += width + l->barcode_unit;
            } else {
                total += width + l->barcode_unit;
            }
        }
        total -= pass ? 0 : l->barcode_unit;
        x = l->barcode_x - total;
    }
    return total;
}

/* The items of a string repeated along [x0, x1), evenly spaced: as many as fit with at least text_gap
 * between them, the spare room shared out. Cut at x1 when not even one fits. */
static void edge(const struct x70_border_raster *r, const struct x70_border_layout *l, unsigned int x0,
                 unsigned int x1, int cap_top, const char *text)
{
    const char *items[4];
    unsigned int count = 0, slots = 0, total = 0, n, avail, gap, x;
    const char *c;
    if (!text || !*text || x1 <= x0)
        return;
    for (c = text, items[count++] = c; *c && count < 4; ++c)
        if (*c == '|')
            items[count++] = c + 1;
    avail = x1 - x0;
    for (;;) {
        unsigned int w = x70_border_smooth_width(items[slots % count], l->smooth_h);
        unsigned int need = total + (slots ? l->text_gap : 0) + w;
        if (need > avail || slots >= 64)
            break;
        total = need;
        ++slots;
    }
    if (!slots) {
        x70_border_smooth_text(r, (int)x0, cap_top, items[0], l->smooth_h, (int)x1, l->ink, l->ink_alpha);
        return;
    }
    gap = slots > 1 ? l->text_gap + (avail - total) / (slots - 1) : 0;
    for (x = x0, n = 0; n < slots; ++n) {
        const char *item = items[n % count];
        x70_border_smooth_text(r, (int)x, cap_top, item, l->smooth_h, (int)x1, l->ink, l->ink_alpha);
        x += x70_border_smooth_width(item, l->smooth_h) + gap;
    }
}

static unsigned int isqrt(unsigned int v)
{
    unsigned int root = 0, bit = 1u << 30;
    while (bit > v)
        bit >>= 2;
    for (; bit; bit >>= 2) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

/* One perforation: a rounded rectangle at (x, y), drawn row by row with the
 * corner inset rounded up to an even pixel. */
static void hole(const struct x70_border_raster *r, const struct x70_border_layout *l,
                 unsigned int x, unsigned int y)
{
    unsigned int dy, radius = l->hole_radius;
    for (dy = 0; dy < l->hole_h; ++dy) {
        unsigned int edge = dy < l->hole_h - 1 - dy ? dy : l->hole_h - 1 - dy, inset = 0;
        if (edge < radius) {
            /* Twice the distance from this row's center to the corner arc's center. */
            unsigned int k = 2 * (radius - edge) - 1;
            inset = radius - isqrt(4 * radius * radius - k * k) / 2;
        }
        inset = (inset + 1) & ~1u;
        if (2 * inset < l->hole_w)
            fill(r, y + dy, x + inset, x + l->hole_w - inset, l->hole_color);
    }
}

/* Edge printing: scale pixels per font pixel, 6 font columns per character. */
static void text(const struct x70_border_raster *r, const struct x70_border_layout *l,
                 unsigned int x, unsigned int y, const char *s)
{
    unsigned int scale = l->text_scale, row, sy;
    if (!s || !scale)
        return;
    for (row = 0; row < 7; ++row) {
        for (sy = 0; sy < scale; ++sy) {
            unsigned int px = x, index = 0;
            const char *c;
            for (c = s; *c && index < l->text_limit; ++c, ++index, px += 6 * scale) {
                unsigned int bits = x70_border_font[x70_border_glyph((unsigned char)*c)][row], col = 0;
                while (col < 5) {
                    unsigned int run;
                    if (!(bits >> (4 - col) & 1)) { ++col; continue; }
                    for (run = 1; col + run < 5 && (bits >> (4 - col - run) & 1); ++run);
                    paint(r, l, y + row * scale + sy, px + col * scale, px + (col + run) * scale, l->ink_alpha);
                    col += run;
                }
            }
        }
    }
}

int x70_border_draw(const struct x70_border_raster *r, const struct x70_border_layout *l,
                    const char *top_text, const char *bottom_text)
{
    unsigned int y, i;
    if (!r || !l || !r->data || r->width != l->width || r->height != l->height ||
        (r->width & 1) || ((unsigned long)r->data & 3) || (r->stride & 3) || r->stride < r->width * 2 ||
        l->style >= X70_BORDER_STYLES)
        return -22;
    for (y = 0; !l->bleed && y < l->height; ++y) {
        if (y < l->top || y >= l->height - l->bottom)
            fill(r, y, 0, l->width, l->ground);
        else {
            fill(r, y, 0, l->left, l->ground);
            fill(r, y, l->width - l->right, l->width, l->ground);
        }
    }
    if (l->holes)
        for (i = 0; i < l->hole_count; ++i) {
            unsigned int x = l->hole_x + i * l->hole_pitch;
            hole(r, l, x, l->hole_y);
            hole(r, l, x, l->height - l->hole_y - l->hole_h);
        }
    if (l->smooth_h) {
        unsigned int strip = l->barcode ? barcode(r, l, 0) : 0, left = l->text_x, right = l->width - l->text_x;
        unsigned int cap_bottom = l->height - l->text_bottom - l->smooth_h;
        edge(r, l, left, l->barcode && strip ? right - strip - l->text_gap : right, (int)l->text_top, top_text);
        edge(r, l, left, right, (int)cap_bottom, bottom_text);
        if (l->barcode && l->barcode_unit)
            (void)barcode(r, l, 1);
    } else if (l->text_scale) {
        unsigned int bottom_y = l->height - l->text_bottom - 7 * l->text_scale;
        text(r, l, l->text_x, l->text_top, top_text);
        text(r, l, l->text_x, bottom_y, bottom_text);
    }
    return 0;
}
