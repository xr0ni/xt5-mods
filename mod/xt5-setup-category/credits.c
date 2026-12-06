/* Credits overlay: a "MODS" wordmark (shows the mod is loaded) (Michroma, credits_font.generated.c) with a small version line
 * beneath it, drawn top-left on every live-view OSD plane, hidden while MENU is open. Solid runs only
 * (the plane is RLE, osd.h), so the glyphs are 1-bit; a dark drop shadow keeps them legible over bright
 * scenes. Wordmark and version are two natively-rendered font sizes. Text/style are the #defines below.
 *
 * Saving spinner: while a photo is being processed and saved (fm_card_busy(): a still hook running, or
 * within FM_CARD_QUIET_SECONDS of the last one, the window in which the MODS push is refused), eight dots
 * turn in a ring at the plate's right. It is drawn only on frames the stock GUI presents anyway (no forced
 * repaint during a save), so it may hold still while the camera is not refreshing the display. */
#include "osd.h"
#include "credits_font.h"
#include "trace.h"

extern const volatile unsigned char menu_cursor[];
enum { CURSOR_ACTIVE = 0x1ab8 };

#define CREDITS_TEXT   "MODS"
#define CREDITS_VER    "V1.0"              /* small line beneath; "" to drop it */
#define CREDITS_STYLE  2               /* 0 = plain white, 1 = drop shadow, 2 = dark plate */
#define CREDITS_MARGIN_DIV 44u         /* margin = plane width / this (22px at 960) */
#define CREDITS_LINE_GAP  5            /* px between wordmark and version, before scale */

#define WHITE   FM_OSD_RGBA(255, 255, 255, 0xf0)
#define DIM     FM_OSD_RGBA(205, 205, 205, 0xf0)
#define SHADOW  FM_OSD_RGBA(0, 0, 0, 0xc0)
#define PLATE   FM_OSD_RGBA(0, 0, 0, 0x80)

#ifndef CREDITS_SPINNER
#define CREDITS_SPINNER 0       /* OFF for the camera A/B test: runs 6-9 (spinner builds) froze after a shot */
#endif
#define SPIN_STEPS 8u           /* dots in the ring */
#define SPIN_RATE  10u          /* steps a second */

enum { MAXR = 24 };   /* fm_osd_line's per-line run limit */

struct cfont {
    const unsigned long long *rows;   /* flat [glyph * h + row] */
    const unsigned char *w;
    unsigned h;
};

static unsigned credits_glyph(unsigned c)
{
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    for (unsigned i = 0; credits_font_order[i]; ++i)
        if ((unsigned char)credits_font_order[i] == c)
            return i;
    return 0;
}

static unsigned text_width(const struct cfont *f, const char *s, unsigned scale)
{
    unsigned w = 0;
    for (; s && *s; ++s)
        w += f->w[credits_glyph((unsigned char)*s)] * scale;
    return w;
}

/* One string, top-left glyph pixel at (x, y), integer-scaled; one fm_osd_line per output scanline. */
static void put_string(const struct fm_osd *osd, const struct cfont *f, int x, int y, const char *s,
                       unsigned scale, uint32_t color)
{
    for (unsigned row = 0; row < f->h; ++row) {
        for (unsigned sy = 0; sy < scale; ++sy) {
            int yy = y + (int)(row * scale + sy);
            if (yy < 0 || yy >= (int)osd->height)
                continue;
            struct fm_osd_run runs[MAXR];
            unsigned n = 0;
            int cx = x;
            for (const char *p = s; *p && n < MAXR; ++p) {
                unsigned gi = credits_glyph((unsigned char)*p);
                unsigned adv = f->w[gi];
                unsigned long long bits = f->rows[gi * f->h + row];
                for (unsigned c = 0; c < adv && n < MAXR; ) {
                    if (bits & (1ULL << c)) {
                        unsigned e = c;
                        while (e < adv && (bits & (1ULL << e)))
                            ++e;
                        runs[n++] = (struct fm_osd_run){(unsigned)(cx + (int)(c * scale)),
                                                        (unsigned)(cx + (int)(e * scale)), color};
                        c = e;
                    } else {
                        ++c;
                    }
                }
                cx += (int)(adv * scale);
            }
            if (n)
                fm_osd_line(osd, (unsigned)yy, runs, n);
        }
    }
}

static void put_line(const struct fm_osd *osd, const struct cfont *f, int x, int y, const char *s,
                     unsigned scale, uint32_t ink)
{
#if CREDITS_STYLE == 1
    put_string(osd, f, x + (int)scale, y + (int)scale, s, scale, SHADOW);
#endif
    put_string(osd, f, x, y, s, scale, ink);
}

/* Dot centres of the ring, x/y in 1/64 of the radius, clockwise from 12 o'clock. */
static const signed char spin_xy[SPIN_STEPS][2] = {
    {0, -64}, {45, -45}, {64, 0}, {45, 45}, {0, 64}, {-45, 45}, {-64, 0}, {-45, -45},
};

/* The ring in the square [x, x + size) x [y, y + size); `phase` is the lit dot, the three before it fade. */
static void spinner(const struct fm_osd *osd, int x, int y, unsigned size, unsigned phase, unsigned scale)
{
    int dot = (int)(2 * scale + size / 10u);
    int radius = ((int)size - dot) / 2;
    int cx = x + (int)size / 2, cy = y + (int)size / 2;
    for (unsigned i = 0; i < SPIN_STEPS; ++i) {
        unsigned age = (phase - i) % SPIN_STEPS;            /* 0 = head */
        unsigned a = age == 0 ? 0xf0 : age == 1 ? 0xb0 : age == 2 ? 0x80 : age == 3 ? 0x60 : 0x40;
        int dx = cx + spin_xy[i][0] * radius / 64 - dot / 2;
        int dy = cy + spin_xy[i][1] * radius / 64 - dot / 2;
        if (dx < 0 || dy < 0)
            continue;
        fm_osd_fill(osd, (unsigned)dx, (unsigned)dy, (unsigned)(dx + dot), (unsigned)(dy + dot),
                    FM_OSD_RGBA(255, 255, 255, a));
    }
}

void fm_credits_draw(const struct fm_osd *osd)
{
    if (*(const volatile uint32_t *)(menu_cursor + CURSOR_ACTIVE))
        return;                                  /* MENU open: hide the credit */
    const struct cfont main = {(const unsigned long long *)credits_main_rows, credits_main_w, credits_main_h};
    const struct cfont small = {(const unsigned long long *)credits_small_rows, credits_small_w, credits_small_h};
    unsigned scale = osd->width / 960u ? osd->width / 960u : 1u;
    int margin = (int)(osd->width / CREDITS_MARGIN_DIV);
    int x = margin, y = margin;
    int vy = y + (int)(main.h * scale) + CREDITS_LINE_GAP * (int)scale;

    unsigned tw = text_width(&main, CREDITS_TEXT, scale);
    unsigned vw = CREDITS_VER[0] ? text_width(&small, CREDITS_VER, scale) : 0u;
    unsigned w = tw > vw ? tw : vw;
    int bottom = CREDITS_VER[0] ? vy + (int)(small.h * scale) : y + (int)(main.h * scale);
    int pad = (int)(4 * scale);
    unsigned phase = 0;
    bool saving = CREDITS_SPINNER && fm_card_busy_phase(SPIN_RATE, &phase);
    unsigned spin = (unsigned)(bottom - y);                 /* the ring is as tall as the text block */
    int spin_x = x + (int)w + 2 * pad;
    unsigned plate_w = saving ? w + 2u * (unsigned)pad + spin : w;

#if CREDITS_STYLE == 2
    fm_osd_fill(osd, (unsigned)(x - pad), (unsigned)(y - pad), (unsigned)(x + (int)plate_w + pad),
                (unsigned)(bottom + pad), PLATE);
#else
    (void)plate_w;
#endif

    put_line(osd, &main, x, y, CREDITS_TEXT, scale, WHITE);
    if (CREDITS_VER[0])
        put_line(osd, &small, x, vy, CREDITS_VER, scale, DIM);
    if (saving)
        spinner(osd, spin_x, y, spin, phase % SPIN_STEPS, scale);
}
