/* Vendored unchanged from FujiMod decomp/mods/lib/seven-segment (header only; the library has not opted into xt5-431). */
#ifndef FM_SEVEN_SEGMENT_H
#define FM_SEVEN_SEGMENT_H
/* Seven-segment lettering, as an LCD or LED counter draws it: digits, space,
 * apostrophe and colon. Geometry is in quarter pixels ("Q2"): a
 * segment is a hexagon with 45-degree tips, centered, with a half length and
 * half thickness; its signed distance (negative inside) gives an
 * anti-aliased core and, for a glowing LED, a soft halo. A pixel consults
 * only its own character's segments: characters are spaced farther apart
 * than twice the halo radius, so no halo overlaps a neighbor's cell.
 *
 * Header only, with no firmware symbols: a caller's own compiler options
 * (date-stamp's XPP port runs on core registers only) apply, and host tests
 * compile it as is. A renderer walks each character's cell and asks
 * FM_SevenSegment_coverage for every pixel. */

#define FM_SEVEN_SEGMENT_Q 4                 /* quarter pixels */
#define FM_SEVEN_SEGMENT_HALO_PEAK 110       /* halo alpha at the digit edge, of 255 */
#define FM_SEVEN_SEGMENT_MAX 7               /* segments in one character */

struct FM_SevenSegment {
    unsigned int height, width, thickness, narrow, space, gap, halo;
    int cell_q, height_q, half_q, tip_q;     /* Q2 */
};

struct FM_SevenSegmentStroke { int cx, cy, a, b, vertical; };

/* Metrics for digits `height` pixels tall (at least 12). */
static inline void FM_SevenSegment_init(struct FM_SevenSegment *m, unsigned int height)
{
    unsigned int h = height < 12u ? 12u : height;
    m->height = h;
    m->width = h * 11u / 20u;
    m->thickness = (h + 4u) / 9u < 2u ? 2u : (h + 4u) / 9u;
    m->narrow = m->thickness * 2u;
    m->space = m->width / 2u;
    m->halo = h / 14u < 2u ? 2u : h / 14u;
    m->gap = h / 5u > 2u * m->halo + 2u ? h / 5u : 2u * m->halo + 2u;
    m->cell_q = (int)m->width * FM_SEVEN_SEGMENT_Q;
    m->height_q = (int)h * FM_SEVEN_SEGMENT_Q;
    m->half_q = (int)m->thickness * FM_SEVEN_SEGMENT_Q / 2;
    m->tip_q = (int)m->thickness * FM_SEVEN_SEGMENT_Q / 8 < 2 ? 2 :
        (int)m->thickness * FM_SEVEN_SEGMENT_Q / 8;
}

/* The width of c's cell; 0 for a character it cannot draw. */
static inline unsigned int FM_SevenSegment_cellWidth(const struct FM_SevenSegment *m, char c)
{
    if (c >= '0' && c <= '9')
        return m->width;
    return c == ' ' ? m->space : c == '\'' || c == ':' ? m->narrow : 0;
}

/* The width of text with gaps between its cells; 0 when a character cannot
 * be drawn. */
static inline unsigned int FM_SevenSegment_textWidth(const struct FM_SevenSegment *m, const char *text)
{
    unsigned int total = 0, i;
    for (i = 0; text[i]; ++i) {
        unsigned int width = FM_SevenSegment_cellWidth(m, text[i]);
        if (!width)
            return 0;
        total += width + (i ? m->gap : 0u);
    }
    return total;
}

static inline struct FM_SevenSegmentStroke FM_SevenSegment__horizontal(const struct FM_SevenSegment *m, int cy)
{
    struct FM_SevenSegmentStroke s = {m->cell_q / 2, cy, m->cell_q / 2 - m->half_q - m->tip_q, m->half_q, 0};
    return s;
}

static inline struct FM_SevenSegmentStroke FM_SevenSegment__vertical(const struct FM_SevenSegment *m,
                                                                     int cx, int upper)
{
    int top = (m->half_q + m->height_q / 2) / 2;
    int a = (m->height_q / 2 - m->half_q) / 2 - m->tip_q;
    struct FM_SevenSegmentStroke s = {cx, upper ? top : m->height_q - top, a, m->half_q, 1};
    return s;
}

/* The strokes of c in its cell (origin at the cell's top left, Q2); returns
 * their count. Segments A top, B top right, C bottom right, D bottom,
 * E bottom left, F top left, G middle. */
static inline unsigned int FM_SevenSegment_glyph(const struct FM_SevenSegment *m, char c,
                                                 struct FM_SevenSegmentStroke *out)
{
    static const unsigned char digit_segments[10] = {
        0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f
    };
    unsigned int n = 0, mask;
    if (c >= '0' && c <= '9') {
        mask = digit_segments[c - '0'];
        if (mask & 1) out[n++] = FM_SevenSegment__horizontal(m, m->half_q);
        if (mask & 2) out[n++] = FM_SevenSegment__vertical(m, m->cell_q - m->half_q, 1);
        if (mask & 4) out[n++] = FM_SevenSegment__vertical(m, m->cell_q - m->half_q, 0);
        if (mask & 8) out[n++] = FM_SevenSegment__horizontal(m, m->height_q - m->half_q);
        if (mask & 16) out[n++] = FM_SevenSegment__vertical(m, m->half_q, 0);
        if (mask & 32) out[n++] = FM_SevenSegment__vertical(m, m->half_q, 1);
        if (mask & 64) out[n++] = FM_SevenSegment__horizontal(m, m->height_q / 2);
    } else if (c == '\'') {
        struct FM_SevenSegmentStroke s = {(int)m->narrow * FM_SEVEN_SEGMENT_Q / 2, m->height_q / 5,
                                          m->height_q / 9, m->half_q, 1};
        out[n++] = s;
    } else if (c == ':') {
        struct FM_SevenSegmentStroke dot = {(int)m->narrow * FM_SEVEN_SEGMENT_Q / 2, m->height_q * 3 / 10,
                                            m->half_q * 3 / 2, m->half_q, 0};
        out[n++] = dot;
        dot.cy = m->height_q * 7 / 10;
        out[n++] = dot;
    }
    return n;
}

/* Signed distance to a stroke in Q2: negative inside. Edges at 45 degrees
 * are scaled by 1/sqrt(2). */
static inline int FM_SevenSegment__distance(const struct FM_SevenSegmentStroke *s, int x, int y)
{
    int dx = x - s->cx, dy = y - s->cy, edge, tip;
    if (s->vertical) {
        int swap = dx;
        dx = dy;
        dy = swap;
    }
    dx = dx < 0 ? -dx : dx;
    dy = dy < 0 ? -dy : dy;
    edge = dy - s->b;
    tip = ((dx + dy - s->a) * 181) >> 8;
    return edge > tip ? edge : tip;
}

/* Core and halo alpha (of 255) at (x, y), a pixel center in Q2 within the
 * character's cell, among its strokes. halo_q is the halo radius in Q2; 0
 * draws no halo. */
static inline void FM_SevenSegment_coverage(const struct FM_SevenSegmentStroke *strokes, unsigned int count,
                                            int x, int y, int halo_q, unsigned int *core, unsigned int *halo)
{
    unsigned int i, c = 0, h = 0;
    for (i = 0; i < count; ++i) {
        int d = FM_SevenSegment__distance(&strokes[i], x, y), v;
        if (d < 2) {
            v = d <= -2 ? 255 : (2 - d) * 64 > 255 ? 255 : (2 - d) * 64;
            if ((unsigned int)v > c)
                c = (unsigned int)v;
        }
        if (halo_q && d > 0 && d < halo_q) {
            unsigned int g = (unsigned int)(halo_q - d);
            unsigned int v2 = g * g * FM_SEVEN_SEGMENT_HALO_PEAK / ((unsigned int)halo_q * (unsigned int)halo_q);
            if (v2 > h)
                h = v2;
        }
    }
    *core = c;
    *halo = h;
}

/* Core alpha at (x, y) for the strokes grown by grow_q on every side: an
 * outline drawn under the core when grow_q is its width. */
static inline unsigned int FM_SevenSegment_grown(const struct FM_SevenSegmentStroke *strokes, unsigned int count,
                                                 int x, int y, int grow_q)
{
    unsigned int i, c = 0;
    for (i = 0; i < count; ++i) {
        int d = FM_SevenSegment__distance(&strokes[i], x, y) - grow_q, v;
        if (d < 2) {
            v = d <= -2 ? 255 : (2 - d) * 64 > 255 ? 255 : (2 - d) * 64;
            if ((unsigned int)v > c)
                c = (unsigned int)v;
        }
    }
    return c;
}

#endif
