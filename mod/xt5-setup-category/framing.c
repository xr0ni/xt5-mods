/* FRAMING GUIDELINE (FujiMod framing-guideline's guides, drawn on the X-T5 OSD planes): GOLDEN
 * RATIO, GOLDEN SPIRAL in four orientations and DYNAMIC SYMMETRY, over the 3:2 image area centered
 * on each plane (rear LCD, EVF, HDMI), hidden while MENU is open. Integer geometry only; each line
 * of the plane is edited once with every span the guide puts on it (osd.h). */
#include <stdbool.h>
#include "fm_target.h"
#include "items.h"
#include "leaks.h"
#include "osd.h"
#include "xcape.h"
#include "xpan.h"
#include "airdrop.h"

uint32_t fm_item_value(unsigned item);
extern const volatile unsigned char menu_cursor[];

enum { CURSOR_ACTIVE = FM_MENU_OPEN_OFFSET };   /* menu_cursor + this != 0 while MENU is open (fm_target.h) */
enum { GUIDE_OFF, GUIDE_GOLDEN_RATIO, GUIDE_SPIRAL_TOP_LEFT, GUIDE_SPIRAL_TOP_RIGHT, GUIDE_SPIRAL_BOTTOM_LEFT,
       GUIDE_SPIRAL_BOTTOM_RIGHT, GUIDE_DYNAMIC_SYMMETRY, GUIDES };
enum { MAX_SPANS = 24, MAX_SEGMENTS = 8, MAX_ARCS = 12, EYES = 4 };

struct segment { int x0, y0, x1, y1; };          /* y0 < y1 */
struct arc { int cx, cy, r, sx, sy; };           /* quarter: x - cx has sign sx, y - cy sign sy */
struct guide {
    int left, top, right, bottom, thickness;
    unsigned verticals, horizontals, segments, arcs, dots;
    int vertical[4], horizontal[4], dot_radius;
    struct segment segment[MAX_SEGMENTS];
    struct arc arc[MAX_ARCS];
    int dot_x[EYES], dot_y[EYES];
};

static unsigned isqrt(unsigned long long v)
{
    unsigned long long r = 0, bit = 1ull << 62;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (unsigned)r;
}

/* Golden spiral in a w x h golden rectangle (w = phi * h) at (x, y): squares cut from the left,
 * top, right, bottom in turn, one quarter arc in each, so the spiral winds into the bottom-right
 * corner region; flip_x / flip_y mirror it into the other three. */
static void spiral(struct guide *g, int x, int y, int w, int h, bool flip_x, bool flip_y)
{
    int rx = 0, ry = 0, rw = w, rh = h;
    for (unsigned d = 0; g->arcs < MAX_ARCS && rw > 1 && rh > 1; d = (d + 1) & 3) {
        struct arc a;
        if (d == 0) {
            a = (struct arc){rx + rh, ry + rh, rh, -1, -1};
            rx += rh, rw -= rh;
        } else if (d == 1) {
            a = (struct arc){rx, ry + rw, rw, 1, -1};
            ry += rw, rh -= rw;
        } else if (d == 2) {
            a = (struct arc){rx + rw - rh, ry, rh, 1, 1};
            rw -= rh;
        } else {
            a = (struct arc){rx + rw, ry + rh - rw, rw, -1, 1};
            rh -= rw;
        }
        if (a.r < 1 || rw < 0 || rh < 0)
            break;
        if (flip_x)
            a.cx = w - a.cx, a.sx = -a.sx;
        if (flip_y)
            a.cy = h - a.cy, a.sy = -a.sy;
        a.cx += x, a.cy += y;
        g->arc[g->arcs++] = a;
    }
}

static bool plan(struct guide *g, const struct fm_osd *osd, unsigned type)
{
    *g = (struct guide){0};
    int pw = (int)osd->width, ph = (int)osd->height;
    int w = pw, h = ph;
    if (w * 2 > h * 3)
        w = h * 3 / 2;
    else
        h = w * 2 / 3;
    int l = (pw - w) / 2, t = (ph - h) / 2;
    g->left = l, g->top = t, g->right = l + w, g->bottom = t + h;
    g->thickness = osd->width / 480 > 2 ? (int)osd->width / 480 : 2;
    switch (type) {
    case GUIDE_GOLDEN_RATIO:                     /* 1/phi^2 = 0.381966, 1/phi = 0.618034 */
        g->verticals = g->horizontals = 2;
        g->vertical[0] = l + (int)((long long)w * 381966 / 1000000);
        g->vertical[1] = l + (int)((long long)w * 618034 / 1000000);
        g->horizontal[0] = t + (int)((long long)h * 381966 / 1000000);
        g->horizontal[1] = t + (int)((long long)h * 618034 / 1000000);
        return true;
    case GUIDE_SPIRAL_TOP_LEFT: case GUIDE_SPIRAL_TOP_RIGHT:
    case GUIDE_SPIRAL_BOTTOM_LEFT: case GUIDE_SPIRAL_BOTTOM_RIGHT: {
        int sw = w, sh = h;                      /* fit a golden rectangle, as FujiMod */
        if ((long long)w * 1000000 >= (long long)h * 1618034)
            sw = (int)(((long long)h * 1618034 + 500000) / 1000000);
        else
            sh = (int)(((long long)w * 1000000 + 809017) / 1618034);
        bool right = type == GUIDE_SPIRAL_TOP_RIGHT || type == GUIDE_SPIRAL_BOTTOM_RIGHT;
        bool bottom = type == GUIDE_SPIRAL_BOTTOM_LEFT || type == GUIDE_SPIRAL_BOTTOM_RIGHT;
        spiral(g, l + (w - sw) / 2, t + (h - sh) / 2, sw, sh, !right, !bottom);
        return true;
    }
    case GUIDE_DYNAMIC_SYMMETRY: {
        /* Diagonals; from each corner the reciprocal (perpendicular to the diagonal that misses
         * the corner) to the far long side; eyes = feet of those perpendiculars; lines through them. */
        long long ww = (long long)w * w, hh = (long long)h * h;
        int ex = (int)((long long)w * hh / (ww + hh)), ey = (int)((long long)h * ww / (ww + hh));
        int run = (int)(hh / w);                 /* reciprocal's run along the far side: h^2 / w */
        struct segment s[] = {
            {l, t, l + w, t + h}, {l + w, t, l, t + h},
            {l, t, l + run, t + h}, {l + w, t, l + w - run, t + h},
            {l + run, t, l, t + h}, {l + w - run, t, l + w, t + h},
        };
        for (unsigned i = 0; i < sizeof s / sizeof s[0]; ++i)
            g->segment[g->segments++] = s[i];
        g->verticals = g->horizontals = 2;
        g->vertical[0] = l + ex, g->vertical[1] = l + w - ex;
        g->horizontal[0] = t + ey, g->horizontal[1] = t + h - ey;
        g->dots = EYES;
        g->dot_radius = g->thickness * 3;
        const int dx[EYES] = {l + ex, l + w - ex, l + ex, l + w - ex}, dy[EYES] = {t + ey, t + ey, t + h - ey, t + h - ey};
        for (unsigned i = 0; i < EYES; ++i)
            g->dot_x[i] = dx[i], g->dot_y[i] = dy[i];
        return true;
    }
    default:
        return false;
    }
}

/* ASPECT RATIO (xpan.c): the rectangle of the 3:2 area that the saved JPEG keeps (the same math as the
 * crop, at display scale). */
/* FM_XC_LIVE_DCROP (X-E5): the live-view guides show DIGITAL CROP's window too (combined with ASPECT RATIO, the
 * same rectangle the saved JPEG keeps), and SURROUND VIEW BLACK also covers the wordmark. */
#ifndef FM_XC_LIVE_DCROP
#define FM_XC_LIVE_DCROP 0
#endif
#if FM_XC_LIVE_DCROP
static unsigned live_dcrop;                      /* DIGITAL CROP value for this frame (fm_osd_draw) */
#endif
static struct fm_aspect_rect kept(const struct guide *g, unsigned value)
{
#if FM_XC_LIVE_DCROP
    struct fm_aspect_rect r = fm_picture_rect(value, live_dcrop, (unsigned)(g->right - g->left), (unsigned)(g->bottom - g->top));
#else
    struct fm_aspect_rect r = fm_aspect_rect(value, (unsigned)(g->right - g->left), (unsigned)(g->bottom - g->top));
#endif
    r.left += (unsigned)g->left, r.top += (unsigned)g->top;
    return r;
}

/* SURROUND VIEW LINE: the kept rectangle's cut edges, beside any guide (horizontal[] and vertical[] hold
 * 4; guides use 2 at most). */
static bool plan_aspect(struct guide *g, unsigned value)
{
    struct fm_aspect_rect r = kept(g, value);
    bool rows = r.height < (unsigned)(g->bottom - g->top), cols = r.width < (unsigned)(g->right - g->left);
    if (rows && g->horizontals + 2 <= 4) {
        g->horizontal[g->horizontals++] = (int)r.top;
        g->horizontal[g->horizontals++] = (int)(r.top + r.height);
    }
    if (cols && g->verticals + 2 <= 4) {
        g->vertical[g->verticals++] = (int)r.left;
        g->vertical[g->verticals++] = (int)(r.left + r.width);
    }
    return rows || cols;
}

struct row {
    unsigned n;
    struct fm_osd_run span[MAX_SPANS];
};

static void add(struct row *row, const struct guide *g, int x0, int x1, uint32_t color)
{
    if (x0 < g->left)
        x0 = g->left;
    if (x1 > g->right)
        x1 = g->right;
    if (x0 >= x1 || row->n == MAX_SPANS)
        return;
    row->span[row->n++] = (struct fm_osd_run){(unsigned)x0, (unsigned)x1, color};
}

static int x_at(const struct segment *s, int y)
{
    return s->x0 + (int)((long long)(y - s->y0) * (s->x1 - s->x0) / (s->y1 - s->y0));
}

static int arc_x(const struct arc *a, int dy)
{
    if (dy < -a->r)
        dy = -a->r;
    if (dy > a->r)
        dy = a->r;
    return a->cx + a->sx * (int)isqrt((unsigned long long)((long long)a->r * a->r - (long long)dy * dy));
}

/* Sort by x0 and merge overlapping or touching spans in place. */
static unsigned merge(struct row *row)
{
    for (unsigned i = 1; i < row->n; ++i)
        for (unsigned j = i; j && row->span[j - 1].x0 > row->span[j].x0; --j) {
            struct fm_osd_run t = row->span[j];
            row->span[j] = row->span[j - 1];
            row->span[j - 1] = t;
        }
    unsigned n = 0;
    for (unsigned i = 0; i < row->n; ++i) {
        if (n && row->span[i].x0 <= row->span[n - 1].x1) {
            if (row->span[i].x1 > row->span[n - 1].x1)
                row->span[n - 1].x1 = row->span[i].x1;
        } else {
            row->span[n++] = row->span[i];
        }
    }
    return n;
}

static void draw(const struct fm_osd *osd, const struct guide *g, uint32_t color)
{
    int half = g->thickness / 2, t = g->thickness;
    static struct row row;                   /* static: see osd.h (one plane at a time) */
    for (int y = g->top; y < g->bottom; ++y) {
        row.n = 0;
        for (unsigned i = 0; i < g->horizontals; ++i)
            if (y >= g->horizontal[i] - half && y < g->horizontal[i] - half + t)
                add(&row, g, g->left, g->right, color);
        for (unsigned i = 0; i < g->verticals; ++i)
            add(&row, g, g->vertical[i] - half, g->vertical[i] - half + t, color);
        for (unsigned i = 0; i < g->segments; ++i) {
            const struct segment *s = &g->segment[i];
            if (y < s->y0 || y >= s->y1)
                continue;
            int a = x_at(s, y), b = x_at(s, y + 1 < s->y1 ? y + 1 : s->y1);
            add(&row, g, (a < b ? a : b) - half, (a > b ? a : b) - half + t, color);
        }
        for (unsigned i = 0; i < g->arcs; ++i) {
            const struct arc *a = &g->arc[i];
            int dy = y - a->cy;
            if (a->sy > 0 ? dy < 0 || dy > a->r : dy > 0 || dy < -a->r)
                continue;
            int next = dy + 1;                   /* the next row, kept inside the quarter */
            if (a->sy < 0 && next > 0)
                next = 0;
            int x0 = arc_x(a, dy), x1 = arc_x(a, next);
            add(&row, g, (x0 < x1 ? x0 : x1) - half, (x0 > x1 ? x0 : x1) - half + t, color);
        }
        for (unsigned i = 0; i < g->dots; ++i) {
            int dy = y - g->dot_y[i], r = g->dot_radius;
            if (dy < -r || dy > r)
                continue;
            int dx = (int)isqrt((unsigned long long)(r * r - dy * dy));
            add(&row, g, g->dot_x[i] - dx, g->dot_x[i] + dx + 1, color);
        }
        unsigned n = merge(&row);
        if (n)
            fm_osd_line(osd, (unsigned)y, row.span, n);
    }
}

#ifndef FM_XC_GUIDE_CACHE
#define FM_XC_GUIDE_CACHE 0
#endif
#if FM_XC_GUIDE_CACHE
/* The guide's spans per row depend only on the plan (and so on the setting and plane size), not on the frame, but
 * draw() recomputes them, arcs with two square roots per row, on every converted plane. The shooting screen
 * converts planes many times a second before focus, on the OSD task. Keep the merged spans of the last plan and
 * only redo the merge into each line per frame. A plan that doesn't fit falls back to draw(). */
enum { CACHE_ROWS = 640, CACHE_SPANS = 4096 };
static struct guide cached;
static uint16_t cache_first[CACHE_ROWS + 1];
static struct { uint16_t x0, x1; } cache_span[CACHE_SPANS];
static bool cache_valid;

static bool same_plan(const struct guide *a, const struct guide *b)
{
    const uint32_t *p = (const uint32_t *)a, *q = (const uint32_t *)b;
    for (unsigned i = 0; i < sizeof *a / 4; ++i)
        if (p[i] != q[i])
            return false;
    return true;
}

static bool build(const struct guide *g)
{
    int half = g->thickness / 2, t = g->thickness;
    static struct row row;
    if (g->top < 0 || g->bottom - g->top > CACHE_ROWS)
        return false;
    unsigned used = 0;
    for (int y = g->top; y < g->bottom; ++y) {
        cache_first[y - g->top] = (uint16_t)used;
        row.n = 0;
        for (unsigned i = 0; i < g->horizontals; ++i)
            if (y >= g->horizontal[i] - half && y < g->horizontal[i] - half + t)
                add(&row, g, g->left, g->right, 0);
        for (unsigned i = 0; i < g->verticals; ++i)
            add(&row, g, g->vertical[i] - half, g->vertical[i] - half + t, 0);
        for (unsigned i = 0; i < g->segments; ++i) {
            const struct segment *s = &g->segment[i];
            if (y < s->y0 || y >= s->y1)
                continue;
            int a = x_at(s, y), b = x_at(s, y + 1 < s->y1 ? y + 1 : s->y1);
            add(&row, g, (a < b ? a : b) - half, (a > b ? a : b) - half + t, 0);
        }
        for (unsigned i = 0; i < g->arcs; ++i) {
            const struct arc *a = &g->arc[i];
            int dy = y - a->cy;
            if (a->sy > 0 ? dy < 0 || dy > a->r : dy > 0 || dy < -a->r)
                continue;
            int next = dy + 1;
            if (a->sy < 0 && next > 0)
                next = 0;
            int x0 = arc_x(a, dy), x1 = arc_x(a, next);
            add(&row, g, (x0 < x1 ? x0 : x1) - half, (x0 > x1 ? x0 : x1) - half + t, 0);
        }
        for (unsigned i = 0; i < g->dots; ++i) {
            int dy = y - g->dot_y[i], r = g->dot_radius;
            if (dy < -r || dy > r)
                continue;
            int dx = (int)isqrt((unsigned long long)(r * r - dy * dy));
            add(&row, g, g->dot_x[i] - dx, g->dot_x[i] + dx + 1, 0);
        }
        unsigned n = merge(&row);
        if (used + n > CACHE_SPANS)
            return false;
        for (unsigned i = 0; i < n; ++i)
            cache_span[used + i].x0 = (uint16_t)row.span[i].x0, cache_span[used + i].x1 = (uint16_t)row.span[i].x1;
        used += n;
    }
    cache_first[g->bottom - g->top] = (uint16_t)used;
    return true;
}

static void draw_cached(const struct fm_osd *osd, const struct guide *g, uint32_t color)
{
    if (!cache_valid || !same_plan(&cached, g)) {
        uint32_t *d = (uint32_t *)&cached;
        const uint32_t *from = (const uint32_t *)g;
        for (unsigned i = 0; i < sizeof cached / 4; ++i)
            ((volatile uint32_t *)d)[i] = from[i];   /* no memcpy in the image */
        cache_valid = build(g);
    }
    if (!cache_valid) {
        draw(osd, g, color);
        return;
    }
    static struct fm_osd_run run[MAX_SPANS];
    for (int y = g->top; y < g->bottom; ++y) {
        unsigned a = cache_first[y - g->top], n = cache_first[y - g->top + 1] - a;
        for (unsigned i = 0; i < n; ++i)
            run[i] = (struct fm_osd_run){cache_span[a + i].x0, cache_span[a + i].x1, color};
        if (n)
            fm_osd_line(osd, (unsigned)y, run, n);
    }
}
#define DRAW_GUIDE draw_cached
#else
#define DRAW_GUIDE draw
#endif

/* SURROUND VIEW SEMI-TRANSPARENT / BLACK: the 3:2 area outside the kept rectangle, under the stock info. */
static void surround(const struct fm_osd *osd, const struct guide *g, unsigned value, uint32_t color)
{
    struct fm_aspect_rect r = kept(g, value);
    unsigned l = (unsigned)g->left, rt = (unsigned)g->right;
    for (int y = g->top; y < g->bottom; ++y) {
        if ((unsigned)y < r.top || (unsigned)y >= r.top + r.height) {
            fm_osd_under(osd, (unsigned)y, l, rt, color);
            continue;
        }
        if (r.left > l)
            fm_osd_under(osd, (unsigned)y, l, r.left, color);
        if (r.left + r.width < rt)
            fm_osd_under(osd, (unsigned)y, r.left + r.width, rt, color);
    }
}

void fm_osd_draw(const struct fm_osd *osd)
{
    if (fm_airdrop_active()) {           /* AirDrop app owns the whole plane while open */
        fm_airdrop_draw(osd);
        return;
    }
    if (fm_xcape_on) {                   /* Xcape owns the whole plane; input drives it (stock menu stays closed) */
        fm_xcape_draw(osd);
        return;
    }
#if FM_XC_LIVE_DCROP
    unsigned type = fm_item_value(FM_ITEM_FRAMING);
    unsigned aspect = fm_item_value(FM_ITEM_ASPECT), view = fm_item_value(FM_ITEM_SURROUND);
    unsigned dcrop = fm_item_value(FM_ITEM_DCROP);
    if (dcrop >= FM_DCROP_VALUES)
        dcrop = 0;
    live_dcrop = dcrop;
    if (aspect >= FM_ASPECT_VALUES)
        aspect = 0;
    int cut = aspect || dcrop;                   /* the saved picture is smaller than the 3:2 frame */
    if (!(cut && view == FM_SURROUND_BLACK))
        fm_credits_draw(osd);                    /* BLACK surround: the wordmark goes dark with it */
#else
    if (*(const volatile uint8_t *)(uintptr_t)FM_MOVIE_FLAG_ADDR != 1)
        fm_credits_draw(osd);            /* the XMOD badge: not in MOVIE, where it covered the camera's own text */
    unsigned type = fm_item_value(FM_ITEM_FRAMING);
    unsigned aspect = fm_item_value(FM_ITEM_ASPECT), view = fm_item_value(FM_ITEM_SURROUND);
    if (aspect >= FM_ASPECT_VALUES)
        aspect = 0;
    int cut = aspect != 0;
#endif
    if (type >= GUIDES)
        type = GUIDE_OFF;
    if ((type == GUIDE_OFF && !cut) || *(const volatile uint32_t *)(menu_cursor + CURSOR_ACTIVE))
        return;
    static struct guide g;                   /* static: see osd.h (one plane at a time) */
    bool guide = plan(&g, osd, type);        /* sets the 3:2 area even for GUIDE_OFF */
    if (cut && (view == FM_SURROUND_HALF || view == FM_SURROUND_BLACK))
        surround(osd, &g, aspect, view == FM_SURROUND_BLACK ? FM_OSD_RGBA(0, 0, 0, 0xff) : FM_OSD_RGBA(0, 0, 0, 0x80));
    else if (cut)
        guide = plan_aspect(&g, aspect) || guide;
    if (guide)
        DRAW_GUIDE(osd, &g, FM_OSD_RGBA(255, 255, 255, 0xd0));
}
