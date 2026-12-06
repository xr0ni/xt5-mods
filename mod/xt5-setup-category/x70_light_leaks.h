/* Vendored unchanged from FujiMod decomp/mods/lib/light-leaks (x70view), built here with the mod flags
 * (-Os -mgeneral-regs-only): the library's -O2 build uses NEON, which stock tasks may not allow. */
#ifndef X70_LIGHT_LEAKS_H
#define X70_LIGHT_LEAKS_H
/* Film-camera light leaks and an "expired film" look on a packed
 * Y0 Y1 Cb Cr raster (camera-independent; two pixels per 32-bit word, byte 0
 * first).
 *
 * A shot's look is a small plan drawn from a seed (x70_leak_plan): zero to
 * three leaks, each a soft elliptical glow centered on a frame edge or
 * corner whose color runs from a hot core to a cooler fringe, and, with
 * `expired`, three 256-entry maps (luma, Cb, Cr) that lift the blacks,
 * flatten contrast, desaturate a little and add a slight color cast.
 *
 * Applying the plan (x70_leak_apply) evaluates every leak exactly at
 * every pixel pair: its squared distance from the leak's center, in radii,
 * is a quadratic walked along each row, and indexes a 512-step table of
 * the leak's light (the glow smoothstep(1 - d^2) and a color that runs
 * smoothly from core to fringe), so there is no grid to show. The light is
 * screened over the picture in YCbCr: Y += L (255 - Y) / 255, and Cb and Cr
 * move by the light's own chroma, scaled the same way, so shadows take the
 * light and white stays white. A coordinate hash dithers the fraction, so
 * the result is the same for any order or split of rows. Pixels outside
 * every leak, without the expired maps, are not touched.
 *
 * The caller owns the raster, the field memory and the caches. The same
 * seed, level, color, expired flag and raster always give the same bytes. */

enum x70_leak_level { X70_LEAK_OFF, X70_LEAK_SUBTLE, X70_LEAK_STRONG, X70_LEAK_LEVELS };
enum x70_leak_color { X70_LEAK_WARM, X70_LEAK_RED, X70_LEAK_RAINBOW, X70_LEAK_COLORS };

#define X70_LEAK_CELL 64u                /* the tiles x70_leak_tiles counts */
#define X70_LEAK_STEPS 512u              /* light table entries over the squared radius 0..1 */
#define X70_LEAK_SIDE_MAX 16384u         /* the widest and tallest raster */
#define X70_LEAK_BLOBS_MAX 3u
#define X70_LEAK_LIGHT_MAX 200      /* the most luma the light adds to black, however many leaks overlap */

/* Bounds of the expired look, for tests and documentation. */
#define X70_LEAK_EXPIRED_LIFT_MAX 14u    /* black level, codes */
#define X70_LEAK_EXPIRED_CAST_MAX 8      /* |Cb| and |Cr| offset, codes */
#define X70_LEAK_EXPIRED_SAT_MIN 205u    /* chroma gain, Q8 */

struct x70_leak_blob {
    int center_x, center_y;              /* Q12 of the width and height; may lie outside the frame */
    unsigned int inverse_x, inverse_y;   /* Q8 inverse of the radii (fractions of width and height) */
    unsigned int strength;               /* Q8, <= 256 */
    short ramp[3][3];                    /* Y, Cb, Cr of the light at the core, middle and fringe */
};

struct x70_leak_plan {
    unsigned int level, color, expired;
    unsigned int blobs;                  /* 0 on a frame without a leak */
    struct x70_leak_blob blob[X70_LEAK_BLOBS_MAX];
    unsigned char luma[256], cb[256], cr[256];   /* the expired look; identity when not expired */
    unsigned int lift, saturation;       /* the expired look's parameters (black level, Q8 chroma gain) */
    int cast_cb, cast_cr;
};

/* One leak on one raster: its position across the leak in Q24 radii (u at the center of pixel pair 0 and per
 * pair, v at the center of row 0 and per row), and its light by squared radius (Q8 Y, Cb and Cr). */
struct x70_leak_glow {
    int u0, du, v0, dv;
    unsigned short y[X70_LEAK_STEPS];
    short cb[X70_LEAK_STEPS], cr[X70_LEAK_STEPS];
};

/* The plan's leaks on one raster. */
struct x70_leak_field {
    unsigned int width, height, glows;
    struct x70_leak_glow glow[X70_LEAK_BLOBS_MAX];
};

struct x70_leak_raster {
    unsigned char *data;
    unsigned int width, height, stride;  /* width even; stride in bytes, a multiple of 4 */
};

/* Draws a shot's plan from `seed`. A level of OFF draws no leak. */
void x70_leak_plan_draw(struct x70_leak_plan *, unsigned int seed, unsigned int level,
                        unsigned int color, unsigned int expired);

/* 1 when the plan changes pixels (a leak or the expired look). */
int x70_leak_plan_active(const struct x70_leak_plan *);

/* The plan's leaks on a raster of this size: 0, or -22 for a side of 0 or
 * over X70_LEAK_SIDE_MAX. */
int x70_leak_field_build(const struct x70_leak_plan *, unsigned int width, unsigned int height,
                         struct x70_leak_field *);

/* Raster rows first..first+count-1, the first at `rows`, `stride` bytes apart, `width` pixels each, after
 * x70_leak_field_build for this raster. Rows are independent: any split of a raster into row ranges, run in any
 * order or on either core, gives the bytes x70_leak_apply gives. Reads the plan and the field, writes the rows. */
void x70_leak_rows(const struct x70_leak_plan *, const struct x70_leak_field *, unsigned char *rows,
                   unsigned int stride, unsigned int width, unsigned int first, unsigned int count);

/* Raster rows first..end-1 hold every pixel the plan changes (every row under the expired look; none, first ==
 * end, when nothing changes), after x70_leak_field_build. */
/* xt5-mods addition (light_leaks.c): the lit pairs first..end-1 of row y; returns the glow count. */
unsigned int x70_leak_row_range(const struct x70_leak_field *, unsigned int y, unsigned int width, unsigned int *first,
                                unsigned int *end);
void x70_leak_span(const struct x70_leak_plan *, const struct x70_leak_field *, unsigned int width, unsigned int height,
                   unsigned int *first, unsigned int *end);

/* The 64-pixel tiles a plan reaches on a raster of this size (x70_leak_apply's count), after
 * x70_leak_field_build: every tile under the expired look. */
int x70_leak_tiles(const struct x70_leak_plan *, const struct x70_leak_field *, unsigned int width,
                   unsigned int height);

/* Applies the plan in place: the number of tiles changed, or -22. */
int x70_leak_apply(const struct x70_leak_raster *, const struct x70_leak_plan *, struct x70_leak_field *);
#endif
