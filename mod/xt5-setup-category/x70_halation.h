/* Vendored from FujiMod lib/halation/include (x70view). */
#ifndef X70_HALATION_CORE_H
#define X70_HALATION_CORE_H
/* Light-source halation on a packed Y0 Y1 Cb Cr raster (camera-independent).
 *
 * 1. Extraction reads every other row once and sums, per reduction cell,
 *    the highlight excess above `threshold` and the linear luma.
 * 2. The mask stage (reduced resolution) pools each cell's excess
 *    compressively, so small clipped cores count nearly as much as large
 *    ones, and weights it by how dark the darkest area within `ring`
 *    cells is (the mean linear luma over `dark_radius` cells, in frame;
 *    small dark details on a bright surface do not count): clipped sources of any size glow
 *    from their edges against darker surroundings (lamps, a flashlight's
 *    hot spot, a window in a dim room), while the interior of a large
 *    clipped area and bright surfaces among bright ones do not, and
 *    unclipped white walls have no source. It then spreads the source three ways: a
 *    narrow orange core, a wide halo and a wider red halo, and removes a
 *    soft knee and bounds the broad light before gain.
 * 3. Compositing interpolates the cell light per pixel with a cubic B-spline (smooth to the
 *    second derivative, so no trace of the cell grid; a forward-differenced cubic along
 *    each row) and adds it in linear light through a dithered luma table; warm light also moves chroma
 *    in proportion to the luma added. Clipped pixels gain nothing.
 * Tiles without light are skipped, so compositing cost follows the lit area.
 *
 * Buffers are word-aligned and strides are bytes; processing is in place.
 * Extraction and compositing take row ranges so two cores can split them;
 * the caller owns cores, caches and synchronization. Algorithm, evidence
 * and limits: research/film-simulation/halation-setting.md. */

enum x70_halo_tint { X70_HALO_TINT_NEUTRAL, X70_HALO_TINT_WARM, X70_HALO_TINT_RED };

struct x70_halo_config {
    unsigned int threshold;        /* luma where excess starts, 128..250 */
    unsigned int pool;             /* pooling exponent, Q8, 16..256 */
    unsigned int ring;             /* surround radius, cells, 1..64: darkest cell within it */
    unsigned int surround_dark;    /* linear-luma Q8 surround with full weight */
    unsigned int surround_bright;  /* surround with no weight (> dark, <= 255) */
    unsigned int core_radius, halo_radius, red_radius;  /* box radii, cells, 1..16 */
    unsigned int core_weight, halo_weight, red_weight;  /* Q8, <= 1024 */
    unsigned int gain;             /* Q8 strength, <= 1024; 0 adds nothing */
    unsigned int floor;            /* Q16 soft-knee scale */
    unsigned int tint;             /* x70_halo_tint */
    unsigned int reduction;        /* cell size, a multiple of 4 from 4 to 64 */
    unsigned int dark_radius;      /* box radius of the area brightness the surround takes, cells, 1..16 */
    /* Spread scale, Q8, 64..512 (0: 256). Every radius above (ring, dark_radius and the three spreads, and
     * the source's denoising box of one cell) is multiplied by it: the spreads to fractional radii (a box
     * whose end taps weigh the fraction), ring and dark_radius rounded to whole cells (at least 1). With a
     * smaller cell (reduction), it keeps every radius's size in pixels: a caller whose picture is scaled up
     * after the glow (a digital teleconverter) shrinks the cell and the radii together, and the glow keeps
     * its size in the saved picture. At 256 every stage is the integer one. */
    unsigned int scale;
    /* Glow size, Q8, 64..256 (0: 256): multiplies only the three spreads, on top of `scale`, so a smaller
     * glow keeps the same sources (ring, dark_radius and the denoising box are unchanged). */
    unsigned int spread;
};

#define X70_HALO_TINT_STEPS 64
struct x70_halo_tables {
    unsigned int ready;
    unsigned int extract[256];           /* excess8 << 16 | linear8 */
    unsigned short linear[512];          /* Q16 linear light of code k/2, k <= 510 */
    unsigned short pool[256];            /* Q16 (i/255)^pool */
    unsigned short weight[256];          /* Q16 surround weight */
    short tint[X70_HALO_TINT_STEPS + 1][2];  /* Cb, Cr per luma added, Q8 */
    unsigned char add[256][256];         /* luma added to Y by each 8-bit light code */
    struct x70_halo_config config;
};

/* Reduced-resolution planes: four of `cells` u16 entries and a u32 row of
 * `column_capacity` entries, all disjoint and outside the raster. */
struct x70_halo_workspace {
    unsigned short *plane[4];
    unsigned int cells;
    unsigned int *columns;
    unsigned int column_capacity;
};

struct x70_halo_raster {
    unsigned char *data;
    unsigned int width, height, stride;
};

/* Validates the configuration and builds the tables. Returns 0 or -22. */
int x70_halo_prepare(const struct x70_halo_config *, struct x70_halo_tables *);

/* Cell geometry of a raster: 0, or -22 for an invalid raster or tables. */
int x70_halo_cells(const struct x70_halo_raster *, const struct x70_halo_tables *,
    unsigned int *columns, unsigned int *rows);

/* Cell rows first..first+count-1 into plane[0] (excess) and plane[1]
 * (linear luma). `accumulators` holds 2 * columns u32 entries owned by the
 * calling core. Returns 0, -22, or -12 when the workspace is too small. */
int x70_halo_extract(const struct x70_halo_raster *, const struct x70_halo_tables *,
    const struct x70_halo_workspace *, unsigned int first, unsigned int count,
    unsigned int *accumulators);

/* After every cell row is extracted: cell light (code | tint << 8) into
 * plane[2]. Returns the number of lit cells, or -22 / -12. */
int x70_halo_mask(const struct x70_halo_raster *, const struct x70_halo_tables *,
    const struct x70_halo_workspace *);

/* Tile rows first..first+count-1 of rows + 1. Tile row t spans pixel rows
 * (t-1)*r + r/2 .. t*r + r/2 - 1, clipped to the raster. Returns the number
 * of lit tiles, or -22. */
int x70_halo_composite(const struct x70_halo_raster *, const struct x70_halo_tables *,
    const struct x70_halo_workspace *, unsigned int first, unsigned int count);

/* All stages on the calling core: lit cells, or a negative error. */
int x70_halo_process(const struct x70_halo_raster *, const struct x70_halo_tables *,
    const struct x70_halo_workspace *, unsigned int *accumulators);
#endif
