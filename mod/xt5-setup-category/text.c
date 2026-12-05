/* UI text rendering: 1-bit Michroma / JetBrains Mono glyphs (ui_font.generated.c) drawn into the RLE OSD
 * plane as solid runs, one fm_osd_line per scanline. Generalizes credits.c's wordmark drawer to arbitrary
 * strings, fonts and sizes for the Xcape menu. Runs per scanline are chunked under fm_osd_line's limit. */
#include "text.h"

enum { TEXT_CHUNK = 390 };  /* flush before fm_osd_line's MAX_RUNS (400) */

static unsigned glyph_index(unsigned char c)
{
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    for (unsigned i = 0; ui_font_order[i]; ++i)
        if ((unsigned char)ui_font_order[i] == c)
            return i;
    return (unsigned)-1;   /* not in the atlas */
}

/* ---- Camera font (camfont) ------------------------------------------------------------------------------
 * The X-T5's own UI font, as FujiMod's Focal draws it: menu.c captures one coverage glyph per character
 * (0x20..0x5f; lower case maps to upper, as the Michroma atlas does) from the stock rasterizer on the first
 * Xcape open. While fm_cf_ready, fm_text / fm_text_width draw with it instead of the 1-bit Michroma face:
 * each Michroma size maps to the camera face scaled so its capitals are about 1.4x as tall as Michroma's
 * (the menu asked for bigger type), centred on where Michroma's capitals sat, so the layout is unchanged.
 * Bold: each source sample takes the darker of it and its left neighbour (the offset-copy bold Focal uses).
 * Edges are blended (fm_osd_run.blend) in 16 levels. Atlas layout: fm_cf_w[i] advance (source px),
 * fm_cf_off[i] NIBBLE offset (even) in fm_cf_px of a fm_cf_w[i] x fm_cf_h block of 4-bit coverage (low nibble
 * first; the stock engine's 16 levels, so lossless): 64 K px in 32 KB. */
enum { CF_N = 64, CF_PIX = 32768 };
volatile uint32_t fm_cf_ready;                     /* set last, after the atlas is complete */
uint32_t fm_cf_h, fm_cf_captop, fm_cf_caph;        /* source line height, 'H' top row and cap height */
uint8_t fm_cf_w[CF_N];
uint32_t fm_cf_off[CF_N];
uint8_t fm_cf_px[CF_PIX];

static int cf_index(unsigned char c)
{
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    return c >= 0x20 && c < 0x20 + CF_N ? c - 0x20 : -1;
}

/* Per Michroma font: its 'H' top row and cap height, the scale (source -> screen, 16.16) and the screen row of
 * the source's top. Computed once per font from the Michroma rows; a handful of fonts. */
struct cf_map { const struct fm_font *f; int top; uint32_t scale, inv; };
static struct cf_map cf_maps[16];

static const struct cf_map *cf_map(const struct fm_font *f)
{
    for (unsigned i = 0; i < 16; ++i) {
        if (cf_maps[i].f == f)
            return &cf_maps[i];
        if (!cf_maps[i].f) {
            unsigned gi = glyph_index('H'), top = 0, bot = 0, seen = 0;
            for (unsigned r = 0; gi != (unsigned)-1 && r < f->h; ++r)
                if (f->rows[gi * f->h + r]) {
                    if (!seen)
                        top = r;
                    bot = r, seen = 1;
                }
            unsigned ch = seen ? bot - top + 1 : f->h / 2;
            /* target cap: ~20% over the first camfont sizes (readability); the footer's key and label fonts
             * (mono13, mich11: used only by the hint strip) larger still, with the bigger key boxes in xcape.c */
            int foot = f == &fm_font_mono13 || f == &fm_font_mich11;
            unsigned tc = foot ? (f == &fm_font_mono13 ? ch * 2 : ch * 5 / 2)
                        : ch <= 7 ? ch * 2 : ch <= 9 ? ch * 12 / 5 : ch <= 15 ? ch * 9 / 5 : ch * 3 / 2;
            uint32_t scale = (uint32_t)(((uint64_t)tc << 16) / (fm_cf_caph ? fm_cf_caph : 21));
            /* screen row of the source's row 0: target caps centred on Michroma's caps */
            int captop_screen = (int)top - (int)(tc - ch) / 2;
            int top0 = captop_screen - (int)(((uint64_t)fm_cf_captop * scale + 0x8000) >> 16);
            cf_maps[i] = (struct cf_map){f, top0, scale, (uint32_t)(((uint64_t)1 << 32) / scale)};
            return &cf_maps[i];
        }
    }
    return 0;
}

static inline unsigned cf_sample(const uint8_t *g, unsigned w, unsigned sx, unsigned sy)
{
    unsigned k = (unsigned)(g - fm_cf_px) * 2 + sy * w + sx;      /* nibble index (g: glyph base, nibble-even) */
    unsigned a = (fm_cf_px[k >> 1] >> ((k & 1) * 4)) & 15, b = 0;
    if (sx)
        --k, b = (fm_cf_px[k >> 1] >> ((k & 1) * 4)) & 15;       /* bold: max with the left neighbour */
    return (a > b ? a : b) * 17;
}

static inline uint64_t cf_adv(const struct cf_map *m, unsigned ci, int track)
{
    (void)track;                                   /* Michroma's tracking: the camera face carries its own spacing */
    return (uint64_t)fm_cf_w[ci] * m->scale;
}

static unsigned cf_width(const struct cf_map *m, const char *s, int track)
{
    uint64_t pen = 0;                                  /* 16.16 screen px */
    for (; s && *s; ++s) {
        int ci = cf_index((unsigned char)*s);
        if (ci >= 0)
            pen += cf_adv(m, (unsigned)ci, track);
    }
    return (unsigned)((pen + 0xffff) >> 16);
}

/* Scaled glyph cache: each (size, character) is resampled once into cf_pool (screen-size coverage, rows =
 * cf_rows(m), width cf_gw), then every frame only copies it (camera: resampling per frame took a frame from
 * ~9 ms to ~40 ms). Pen positions are rounded to whole pixels. When the pool fills, it is emptied and refilled. */
enum { CF_POOL = 64 * 1024 };
static uint8_t cf_pool[CF_POOL];
static uint32_t cf_pool_used;
static uint32_t cf_goff[16][CF_N];                    /* offset + 1 into cf_pool; 0 = not cached */
static uint8_t cf_gw[16][CF_N];

static unsigned cf_rows(const struct cf_map *m)
{
    return (unsigned)(((uint64_t)fm_cf_h * m->scale + 0xffff) >> 16);
}

static const uint8_t *cf_glyph(const struct cf_map *m, unsigned ci, unsigned *width)
{
    unsigned mi = (unsigned)(m - cf_maps), rows = cf_rows(m);
    if (!cf_goff[mi][ci]) {
        unsigned gw = fm_cf_w[ci], dw = (unsigned)(((uint64_t)gw * m->scale + 0xffff) >> 16) + 1;
        if (dw > 255)
            dw = 255;
        if (cf_pool_used + dw * rows > CF_POOL) {   /* full: start over */
            for (unsigned i = 0; i < 16; ++i)
                for (unsigned j = 0; j < CF_N; ++j)
                    cf_goff[i][j] = 0;
            cf_pool_used = 0;
            if (dw * rows > CF_POOL)
                return 0;
        }
        uint8_t *d = cf_pool + cf_pool_used;
        const uint8_t *g = fm_cf_px + fm_cf_off[ci] / 2;
        uint32_t inv = m->inv;
        unsigned sub = inv > 0x10000 ? 3 : 2;
        for (unsigned ry = 0; ry < rows; ++ry)
            for (unsigned dx = 0; dx < dw; ++dx) {
                unsigned acc = 0;
                for (unsigned jy = 0; jy < sub; ++jy) {
                    uint64_t vy = ((uint64_t)ry * 65536 + (uint64_t)(2 * jy + 1) * 65536 / (2 * sub)) * inv >> 32;
                    if (vy >= fm_cf_h)
                        continue;
                    for (unsigned jx = 0; jx < sub; ++jx) {
                        uint64_t vx = (((uint64_t)dx * 65536 + (uint64_t)(2 * jx + 1) * 65536 / (2 * sub)) * inv) >> 32;
                        if (vx < gw)
                            acc += cf_sample(g, gw, (unsigned)vx, (unsigned)vy);
                    }
                }
                d[ry * dw + dx] = (uint8_t)(acc / (sub * sub));
            }
        cf_gw[mi][ci] = (uint8_t)dw;
        cf_goff[mi][ci] = cf_pool_used + 1;
        cf_pool_used += dw * rows;
    }
    *width = cf_gw[mi][ci];
    return cf_pool + cf_goff[mi][ci] - 1;
}

static uint8_t cf_row[1024];                          /* one screen row of coverage (0..255) */
static struct fm_osd_run text_runs[TEXT_CHUNK];       /* static: the drawing task's stack size is unknown */
static const uint8_t *cf_line_g[128];                 /* this string's glyphs, x and width (resolved once) */
static int cf_line_x[128];
static unsigned cf_line_w[128];

static void cf_text(const struct fm_osd *osd, const struct cf_map *m, int x, int y, const char *s, uint32_t color,
                    int track)
{
    unsigned width = cf_width(m, s, track) + 2, ng = 0;
    if (width > sizeof cf_row)
        width = sizeof cf_row;
    unsigned rows = cf_rows(m);
    uint64_t pen = 0;
    for (const char *p = s; *p && ng < 128; ++p) {
        int ci = cf_index((unsigned char)*p);
        if (ci < 0)
            continue;
        unsigned gw;
        const uint8_t *g = cf_glyph(m, (unsigned)ci, &gw);
        if (g && *p != ' ')
            cf_line_g[ng] = g, cf_line_x[ng] = (int)((pen + 0x8000) >> 16), cf_line_w[ng] = gw, ++ng;
        pen += cf_adv(m, (unsigned)ci, track);
    }
    for (unsigned ry = 0; ry < rows; ++ry) {
        int yy = y + m->top + (int)ry;
        if (yy < 0 || yy >= (int)osd->height)
            continue;
        for (unsigned i = 0; i < width; ++i)
            cf_row[i] = 0;
        int any = 0;
        for (unsigned k = 0; k < ng; ++k) {
            const uint8_t *src = cf_line_g[k] + ry * cf_line_w[k];
            for (unsigned dx = 0; dx < cf_line_w[k]; ++dx) {
                unsigned X = (unsigned)cf_line_x[k] + dx;
                if (X < width && src[dx] > cf_row[X])
                    cf_row[X] = src[dx], any = 1;
            }
        }
        if (!any)
            continue;
        struct fm_osd_run *runs = text_runs;
        unsigned n = 0;
        for (unsigned i = 0; i < width; ) {
            unsigned q = (cf_row[i] + 8) >> 4;         /* 0..16 */
            if (!q) {
                ++i;
                continue;
            }
            unsigned e = i + 1;
            while (e < width && ((cf_row[e] + 8) >> 4) == q)
                ++e;
            int x0 = x + (int)i, x1 = x + (int)e;
            if (x1 > 0 && x0 < (int)osd->width) {
                if (n >= TEXT_CHUNK) {
                    fm_osd_line(osd, (unsigned)yy, runs, n);
                    n = 0;
                }
                runs[n++] = (struct fm_osd_run){(unsigned)(x0 < 0 ? 0 : x0),
                                                (unsigned)(x1 > (int)osd->width ? osd->width : x1),
                                                color, q >= 16 ? 0u : q * 16u};
            }
            i = e;
        }
        if (n)
            fm_osd_line(osd, (unsigned)yy, runs, n);
    }
}

unsigned fm_text_width(const struct fm_font *f, const char *s, int track)
{
    if (fm_cf_ready) {
        const struct cf_map *m = cf_map(f);
        if (m)
            return cf_width(m, s, track);
    }
    unsigned w = 0;
    for (; s && *s; ++s) {
        unsigned gi = glyph_index((unsigned char)*s);
        if (gi == (unsigned)-1)
            continue;
        w += (unsigned)f->w[gi] + (unsigned)(track > 0 ? track : 0);
    }
    return w;
}

void fm_text(const struct fm_osd *osd, const struct fm_font *f, int x, int y, const char *s,
             uint32_t color, int track)
{
    if (!s)
        return;
    if (fm_cf_ready) {
        const struct cf_map *m = cf_map(f);
        if (m) {
            cf_text(osd, m, x, y, s, color, track);
            return;
        }
    }
    for (unsigned row = 0; row < f->h; ++row) {
        int yy = y + (int)row;
        if (yy < 0 || yy >= (int)osd->height)
            continue;
        struct fm_osd_run *runs = text_runs;
        unsigned n = 0;
        int cx = x;
        for (const char *p = s; *p; ++p) {
            unsigned gi = glyph_index((unsigned char)*p);
            if (gi == (unsigned)-1)
                continue;
            unsigned adv = f->w[gi];
            uint64_t bits = f->rows[gi * f->h + row];
            bits |= bits << 1;   /* faux-bold: thicken each glyph stem +1px for legibility (keeps the 1-bit Michroma look) */
            for (unsigned c = 0; c < adv && adv <= 64; ) {
                if (bits & (1ULL << c)) {
                    unsigned e = c;
                    while (e < adv && (bits & (1ULL << e)))
                        ++e;
                    int rx0 = cx + (int)c, rx1 = cx + (int)e;
                    if (rx1 > 0 && rx0 < (int)osd->width) {
                        if (n >= TEXT_CHUNK) {          /* flush a chunk; runs stay left-to-right sorted */
                            fm_osd_line(osd, (unsigned)yy, runs, n);
                            n = 0;
                        }
                        runs[n++] = (struct fm_osd_run){(unsigned)(rx0 < 0 ? 0 : rx0),
                                                        (unsigned)(rx1 > (int)osd->width ? osd->width : rx1),
                                                        color};
                    }
                    c = e;
                } else {
                    ++c;
                }
            }
            cx += (int)adv + track;
        }
        if (n)
            fm_osd_line(osd, (unsigned)yy, runs, n);
    }
}
