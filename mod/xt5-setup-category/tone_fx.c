/* Vendored unchanged from FujiMod decomp/mods/lib/tone-effects (x70view 7a81835192), built with the mod flags. */
/* Tone effects: per-shot tables and pixel rows (x70_tone_fx.h). Integer
 * arithmetic only; tests/test_tone_fx.py checks it against a Python model.
 */
#include "x70_tone_fx.h"

/* The library builds -Os (the tables are set-up code); the pixel loops are hot. */
#ifdef __clang__
#define HOT                     /* host checks: clang has no optimize attribute */
#else
#define HOT __attribute__((optimize("O2")))
#endif

/* VIGNETTE: a lens's natural falloff, cos^4 of the field angle, 1 / (1 + K t)^2
 * at t = r^2 / R^2, so the corners lose 1/3, 2/3 and 1 EV (WEAK, MEDIUM,
 * STRONG) wide open: K = 2^(EV / 2) - 1, Q16. Stopped down a lens vignettes
 * less: the EV is scaled by 1, 0.8, 0.65 and 0.5 at F2.8, F4, F5.6 and F8 or
 * narrower (columns). */
static const unsigned short vignette_k[3][4] = {
    {8026, 6346, 5111, 3897}, {17034, 13305, 10620, 8026}, {27146, 20939, 16559, 12400}
};

/* HIGHLIGHT ROLLOFF: a film shoulder. Above the knee the curve is a cubic
 * Hermite from slope 1 at the knee to `end` (Q8) at white, with black and
 * white fixed: highlights approach 255 gradually instead of running into it,
 * and the upper midtones lift a little (as film's straight-line section
 * does). Chroma eases toward neutral above CHROMA_KNEE, to `chroma` (Q8) at
 * white, so clipped colors fade to white instead of banding. */
static const struct { unsigned char knee, end, chroma; } rolloff_grades[2] = {
    {160, 128, 154},    /* WEAK: slope 0.5 at white, chroma 60 % */
    {128, 64, 90},      /* STRONG: slope 0.25, chroma 35 % */
};
#define CHROMA_KNEE 192

/* MONOCHROMATIC COLOR, per step at full weight (sixteenths of a code value):
 * WC + warm (Cb down, Cr up), - cool; MG + green, - magenta. +9 is about
 * 11 code values of chroma, a clear but not sepia-strong tone. */
#define WC_B (-19)
#define WC_R 16
/* MG + is green, as on Fujifilm bodies (MakerNote BWMagentaGreen 0x104b,
 * positive values green; upstream f8c7e59c53). */
#define MG_B (-14)
#define MG_R (-18)

/* SPLIT TONING: unit hue directions in (Cb, Cr), Q7, of RED, ORANGE,
 * YELLOW, GREEN, CYAN, BLUE, PURPLE and MAGENTA (BT.601 of the RGB
 * primaries and their mixes), and the tint at full weight per strength. */
static const signed char hues[X70_TONE_HUES][2] = {
    {-41, 120}, {-96, 83}, {-125, 20}, {-79, -100}, {41, -120}, {125, -20}, {118, 48}, {79, 100}
};
static const unsigned char tint_amounts[X70_TONE_STRENGTHS] = {0, 6, 12};
#define BALANCE_STEP 24             /* pivot moves 24 lumas per BALANCE step */

static int in(int value, int low, int high)
{
    return value >= low && value <= high;
}

static int valid(const struct x70_tone_settings *s)
{
    return in(s->vignette, 0, X70_TONE_VIGNETTE_GRADES - 1) && in(s->rolloff, 0, X70_TONE_ROLLOFF_GRADES - 1) &&
           in(s->wc, X70_TONE_MONO_MIN, X70_TONE_MONO_MAX) && in(s->mg, X70_TONE_MONO_MIN, X70_TONE_MONO_MAX) &&
           in(s->shadow, 0, X70_TONE_STRENGTHS - 1) && in(s->highlight, 0, X70_TONE_STRENGTHS - 1) &&
           in(s->shadow_hue, 0, X70_TONE_HUES - 1) && in(s->highlight_hue, 0, X70_TONE_HUES - 1) &&
           in(s->balance, X70_TONE_BALANCE_MIN, X70_TONE_BALANCE_MAX);
}

static int toned(const struct x70_tone_settings *s, int mono)
{
    return (mono && (s->wc || s->mg)) || s->shadow || s->highlight;
}

int x70_tone_active(const struct x70_tone_settings *s, int mono)
{
    return valid(s) && (s->vignette || s->rolloff || toned(s, mono));
}

static unsigned int aperture_column(unsigned int f_number_100)
{
    return f_number_100 < 340 ? 0 : f_number_100 < 480 ? 1 : f_number_100 < 680 ? 2 : 3;
}

/* (1 - x)^(1/2.2) for x <= 0.5 (Q16): four terms of its series, within
 * 0.2 % (a gain in linear light, applied to gamma-coded values). */
static unsigned int gamma_gain(unsigned int linear)
{
    unsigned int x = 65536u - linear, x2 = x * x >> 16, x3 = x2 * x >> 16, x4 = x2 * x2 >> 16;
    return 65536u - (29789u * x >> 16) - (8124u * x2 >> 16) - (4185u * x3 >> 16) - (2664u * x4 >> 16);
}

static void build_gain(struct x70_tone_tables *t, unsigned int k)
{
    unsigned int i;
    for (i = 0; i < X70_TONE_GAIN_ENTRIES; ++i) {
        unsigned int t16 = (i * 65536u + 511u) / 1023u;
        unsigned int a = 65536u + (k * t16 >> 16), inverse = 0xffffffffu / a;
        t->gain[i] = (unsigned short)(gamma_gain(inverse * inverse >> 16) >> 1);
    }
}

static void build_luma(struct x70_tone_tables *t, int rolloff)
{
    int x;
    for (x = 0; x < 256; ++x) {
        int y = x;
        if (rolloff && x > rolloff_grades[rolloff - 1].knee) {
            int k = rolloff_grades[rolloff - 1].knee, span = 255 - k, end = rolloff_grades[rolloff - 1].end;
            int u = ((x - k) << 15) / span, u2 = u * u >> 15, u3 = u2 * u >> 15;   /* Q15 */
            int f = (u3 - 2 * u2 + u) + (3 * u2 - 2 * u3) + (end * (u3 - u2) >> 8);
            y = k + ((span * f + 16384) >> 15);
            y = y < 0 ? 0 : y > 255 ? 255 : y;
        }
        t->luma[x] = (unsigned char)y;
    }
}

/* Q8 weight of the shadows (1 at black, 0 from 2 * pivot) or the highlights. */
static int falloff(int distance, int span)
{
    int u = span > 0 ? (distance << 8) / span : 256;
    return u >= 256 ? 0 : (256 - u) * (256 - u) >> 8;
}

static int clamp_offset(int q12)
{
    int v = (q12 + 2048) >> 12;
    return v < -127 ? -127 : v > 127 ? 127 : v;
}

static void build_chroma(struct x70_tone_tables *t, const struct x70_tone_settings *s, int mono)
{
    int m, pivot = 128 - BALANCE_STEP * s->balance;
    int mono_b = mono ? s->wc * WC_B + s->mg * MG_B : 0, mono_r = mono ? s->wc * WC_R + s->mg * MG_R : 0;
    int shadow = tint_amounts[s->shadow], highlight = tint_amounts[s->highlight];
    for (m = 0; m < 256; ++m) {
        int scale = 256, b = 0, r = 0, taper, p, w;
        if (s->rolloff && m > CHROMA_KNEE) {
            unsigned int v = (unsigned int)((m - CHROMA_KNEE) << 15) / (255 - CHROMA_KNEE);   /* Q15 */
            unsigned int smooth = (v * v >> 15) * (3u * 32768u - 2u * v) >> 15;
            scale = 256 - (int)((256u - rolloff_grades[s->rolloff - 1].chroma) * smooth >> 15);
        }
        /* Mono toning weight: 1 - (1 - p)^2 of p = 4 t (1 - t), a broad bell
         * over the midtones, falling to 0 at black and white (Q8). */
        p = m * (255 - m) * 4 / 255;
        w = p * (512 - p) >> 8;
        b = w * mono_b;                                /* Q12 */
        r = w * mono_r;
        if (shadow) {
            int ws = falloff(m, 2 * pivot) * shadow;  /* Q8 code */
            b += ws * hues[s->shadow_hue][0] >> 3;     /* Q15 -> Q12 */
            r += ws * hues[s->shadow_hue][1] >> 3;
        }
        if (highlight) {
            int wh = falloff(255 - m, 2 * (255 - pivot)) * highlight;
            b += wh * hues[s->highlight_hue][0] >> 3;
            r += wh * hues[s->highlight_hue][1] >> 3;
        }
        /* Black and white stay neutral: the tint fades in over 16 lumas. */
        taper = m * 16 < (255 - m) * 16 ? m * 16 : (255 - m) * 16;
        taper = taper > 256 ? 256 : taper;
        b = b * taper >> 8;
        r = r * taper >> 8;
        t->chroma[m] = (unsigned int)scale | (unsigned int)(clamp_offset(b) + 128) << 16 |
                       (unsigned int)(clamp_offset(r) + 128) << 24;
    }
}

int x70_tone_prepare(const struct x70_tone_settings *s, int mono, unsigned int f_number_100,
                     unsigned int width, unsigned int height, struct x70_tone_tables *t)
{
    unsigned int r2, shift = 0;
    if (!x70_tone_active(s, mono) || width < 2 || height < 2)
        return 0;
    build_luma(t, s->rolloff);
    build_chroma(t, s, mono);
    for (r2 = 0; r2 < 511; ++r2) {
        unsigned int c = t->chroma[r2 >> 1];
        int scale = (int)(c & 0x1ffu);
        t->sums[r2].scale = scale;
        t->sums[r2].cb = 128 - 128 * scale + (int)(c >> 16 & 255u) * 256;
        t->sums[r2].cr = 128 - 128 * scale + (int)(c >> 24) * 256;
        t->sums[r2].unused = 0;
    }
    t->pairs = width / 2;
    t->center_x2 = (int)width - 1;
    t->center_y2 = (int)height - 1;
    t->vignette = s->vignette > 0;
    if (t->vignette) {
        build_gain(t, vignette_k[s->vignette - 1][aperture_column(f_number_100)]);
        r2 = (width - 1) * (width - 1) + (height - 1) * (height - 1);
        while (r2 >> shift >= 65536u)
            ++shift;
        t->index_shift = shift;
        t->index_scale = ((X70_TONE_GAIN_ENTRIES - 1u) << 16) / ((r2 >> shift) ? r2 >> shift : 1u);
    }
    return 1;
}

#if defined(__arm__)
/* tone_run.S: the pixel loop below (pair()), byte for byte. */
void x70_tone_run(const struct x70_tone_tables *, unsigned int *words, unsigned int count, unsigned int gain);
#else
static HOT unsigned int saturate(int v)
{
    return v < 0 ? 0u : v > 255 ? 255u : (unsigned int)v;
}

static HOT unsigned int pair(const struct x70_tone_tables *t, unsigned int w, unsigned int gain)
{
    unsigned int y0 = t->luma[w & 255u], y1 = t->luma[w >> 8 & 255u];
    unsigned int c = t->chroma[(y0 + y1) >> 1];
    int scale = (int)(c & 0x1ffu);
    int cb = ((((int)(w >> 16 & 255u) - 128) * scale + 128) >> 8) + (int)(c >> 16 & 255u) - 128;
    int cr = ((((int)(w >> 24) - 128) * scale + 128) >> 8) + (int)(c >> 24) - 128;
    if (gain != X70_TONE_UNITY) {
        y0 = (y0 * gain + 16384u) >> 15;
        y1 = (y1 * gain + 16384u) >> 15;
        cb = (cb * (int)gain + 16384) >> 15;
        cr = (cr * (int)gain + 16384) >> 15;
    }
    return y0 | y1 << 8 | saturate(cb + 128) << 16 | saturate(cr + 128) << 24;
}

static void x70_tone_run(const struct x70_tone_tables *t, unsigned int *words, unsigned int count, unsigned int gain)
{
    unsigned int i;
    for (i = 0; i < count; ++i)
        words[i] = pair(t, words[i], gain);
}
#endif

void x70_tone_pairs(const struct x70_tone_tables *t, unsigned int *words, unsigned int count)
{
    x70_tone_run(t, words, count, X70_TONE_UNITY);
}

/* The vignette's gain changes slowly: one gain per block of BLOCK pairs (32
 * pixels), taken at the block's middle pair, so the radius is computed once
 * per block. Over a block the gain moves by well under one code value. */
#define BLOCK 16u

HOT void x70_tone_rows(const struct x70_tone_tables *t, unsigned char *rows, unsigned int pairs, unsigned int count,
                       unsigned int stride, unsigned int first_row)
{
    unsigned int r, p, q;
    for (r = 0; r < count; ++r) {
        unsigned int *words = (unsigned int *)(rows + r * stride);
        int dy;
        unsigned int dy2;
        if (!t->vignette) {
            x70_tone_pairs(t, words, pairs);
            continue;
        }
        dy = 2 * (int)(first_row + r) - t->center_y2;
        dy2 = (unsigned int)(dy * dy);
        for (p = 0; p < pairs; p = q) {
            /* The block's middle pair's center, in half pixels from the window's. */
            int dx = 4 * (int)(p + BLOCK / 2) + 1 - t->center_x2;
            unsigned int index = (((unsigned int)(dx * dx) + dy2) >> t->index_shift) * t->index_scale >> 16;
            unsigned int gain = t->gain[index < X70_TONE_GAIN_ENTRIES ? index : X70_TONE_GAIN_ENTRIES - 1u];
            q = p + BLOCK < pairs ? p + BLOCK : pairs;
            x70_tone_run(t, words + p, q - p, gain);
        }
    }
}
