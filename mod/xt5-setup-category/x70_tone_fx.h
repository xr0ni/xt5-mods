/* Vendored unchanged from FujiMod decomp/mods/lib/tone-effects/include (x70view 7a81835192). */
#ifndef X70_TONE_FX_H
#define X70_TONE_FX_H
/* Tone effects on a packed Y0 Y1 Cb Cr raster (full-range BT.601, 4:2:2 pairs):
 * HIGHLIGHT ROLLOFF (a luma shoulder and chroma rolloff into white),
 * MONOCHROMATIC COLOR (WC / MG toning of monochrome films), SPLIT TONING
 * (shadow and highlight tints with a balance) and VIGNETTE (a cos^4-style
 * radial gain). One per-shot table object drives all four in one walk of the
 * pixels. Camera-independent: the caller owns the raster, the tables' memory,
 * cores and caches.
 *
 * Per pair: Y = luma[Y] for each Y; m = (Y0 + Y1) / 2 of the new lumas;
 * C = (C - 128) * scale(m) / 256 + offset(m) for Cb and Cr; then, with the
 * vignette, Y and C - 128 are multiplied by gain(r^2 / R^2), r measured from
 * the window's center and R its half diagonal. Black (Y 0) and white (Y 255)
 * keep their luma and get no tint. */

/* Settings, the menus' indices. */
#define X70_TONE_VIGNETTE_GRADES 4      /* OFF, WEAK, MEDIUM, STRONG */
#define X70_TONE_ROLLOFF_GRADES 3       /* OFF, WEAK, STRONG */
#define X70_TONE_STRENGTHS 3            /* split tints: OFF, WEAK, STRONG */
#define X70_TONE_HUES 8                 /* RED ORANGE YELLOW GREEN CYAN BLUE PURPLE MAGENTA */
#define X70_TONE_MONO_MIN (-9)          /* MONOCHROMATIC COLOR WC and MG, as Fuji's */
#define X70_TONE_MONO_MAX 9
#define X70_TONE_BALANCE_MIN (-2)
#define X70_TONE_BALANCE_MAX 2

struct x70_tone_settings {
    int vignette, rolloff;
    int wc, mg;                         /* applied only to a monochrome film */
    int shadow, shadow_hue, highlight, highlight_hue, balance;
};

#define X70_TONE_GAIN_ENTRIES 1024u
#define X70_TONE_UNITY 32768u           /* gain Q15 */

struct x70_tone_tables {
    unsigned char luma[256];
    /* By pair luma: scale Q8 (bits 0-8), Cb offset + 128 (16-23), Cr offset + 128 (24-31). */
    unsigned int chroma[256];
    unsigned short gain[X70_TONE_GAIN_ENTRIES];   /* Q15 by r^2 / R^2 */
    /* chroma[] by the pair's luma sum Y0 + Y1, for the ARM loop (tone_run.S): the scale and, for Cb and Cr,
     * 128 - 128 scale + 256 (offset + 128), so (C scale + that) >> 8 is the output code before the gain. */
    struct { int scale, cb, cr, unused; } sums[511];
    unsigned int pairs;                 /* the window's pairs per row (width / 2) */
    unsigned int vignette;              /* 1: gain applies */
    int center_x2, center_y2;           /* window center, in half pixels: width - 1, height - 1 */
    /* gain index = (r2 >> index_shift) * index_scale >> 16, r2 in quarter pixels (half-pixel units squared) */
    unsigned int index_shift, index_scale;
};

/* 0 when the settings leave every pixel unchanged (nothing to run), else 1
 * with the tables built for a window of width x height pixels. mono: the
 * shot's film is monochrome (WC / MG apply). f_number_100: the shot's
 * aperture in hundredths (0 unknown: wide open); the vignette is strongest
 * wide open, as a lens's. About 70 K instructions; nothing else is read. */
int x70_tone_prepare(const struct x70_tone_settings *, int mono, unsigned int f_number_100,
                     unsigned int width, unsigned int height, struct x70_tone_tables *);

/* 1 when any setting changes pixels for this kind of film (cheap; no tables). */
int x70_tone_active(const struct x70_tone_settings *, int mono);

/* `count` rows of `pairs` pairs, `stride` bytes apart, in place: window rows
 * first_row..first_row+count-1, the pointer at the window's left column. The
 * same bytes for any split into rows. */
void x70_tone_rows(const struct x70_tone_tables *, unsigned char *rows, unsigned int pairs, unsigned int count,
                   unsigned int stride, unsigned int first_row);

/* `count` packed pairs anywhere, without the vignette (position-free). */
void x70_tone_pairs(const struct x70_tone_tables *, unsigned int *words, unsigned int count);

#endif
