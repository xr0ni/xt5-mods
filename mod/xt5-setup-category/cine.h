/* CINE halation: a CineStill-style red disc around lights (look picked from host renders, camera-tested), integer only.
 * Float spec and host tests: tools/cine (cine_ref.py is the model this engine matches).
 *
 * The frame is packed 4:2:2 YCbCr, one 32-bit word per pixel pair, Y0 | Y1 << 8 | Cb << 16 | Cr << 24,
 * JFIF / BT.601 full range (chroma centred at 128), processed in place.
 *
 * 1. Analysis (sparse reads): per cell (default 24 x 24 px) a centred grid of (cell/step)^2 luma
 *    samples at in-cell offsets step/2 + k step (default 3, 9, 15, 21); each sample's source S(Y) is a clipped-highlight term plus a gentle ramp
 *    from Y 225 so lit windows add a little. The cell's mean S is splatted bilinearly at the cell's
 *    S-weighted centroid, so discs stay centred on lights smaller than a cell. Partial cells at the
 *    right/bottom edge are not sampled (their pixels take the nearest cell's light).
 * 2. Cell light (no frame access): a gaussian blur (sigma 1.25 cells, zero padded) times 2 pi sigma^2,
 *    h = blur^0.75 * E (tier gain), written back into the caller's map.
 * 3. Compositing (lit tiles only): h and its peak A over a radius-4-cell disc are interpolated
 *    bilinearly from cell centres; the radius-scaled edge P (0 below h = 0.2) shapes the disc, and
 *    h * P is added in linear light to red (with a little green and blue at the core). Only the added
 *    light passes the soft shoulder above 0.75 (x + sh(x + add) - sh(x)), so the disc has no step at
 *    its edge, even on bright surfaces. A tile between four cell centres whose corners are all dark is neither read
 *    nor written; within a lit tile only words with light are read. Pixels without light keep their
 *    bytes. Frame loads (the camera's still plane is uncached) go out in batches of up to 8.
 *
 * Static state (aarch64): 9.5 KB BSS (row buffers sized for 8192 px at the default cell, three more
 * lanes' tile-row words, encode's bucket table), 4.3 KB of constant tables, 8.9 KB of code at the camera
 * build's -O2 (7.2 KB at -Os). Not reentrant (one frame at a time). */
#ifndef FM_CINE_H
#define FM_CINE_H
#include <stdint.h>

struct fm_cine_frame {
    uint8_t *data;       /* first row, 4-byte aligned */
    uint32_t width;      /* pixels, even, 2..8192 */
    uint32_t height;     /* rows, 1..8192 */
    uint32_t pitch;      /* bytes per row, multiple of 4, >= 2 * width */
};

enum {
    FM_CINE_TIER_LIGHT = 1, FM_CINE_TIER_MEDIUM = 2, FM_CINE_TIER_STRONG = 3,   /* RED LIGHT/MEDIUM/STRONG */
    FM_CINE_EINVAL = -22,  /* bad frame, tier, map pointer, or map overlapping the frame */
    FM_CINE_ENOMEM = -12,  /* map_cells < fm_cine_cells_needed() */
    FM_CINE_E2BIG = -7,    /* more cell columns than the static row buffers hold (only with a small host cell) */
};

/* Apply the effect in place. tier 1..3. map: caller scratch of map_cells uint16 cells, 2-byte aligned,
 * not overlapping the frame (contents destroyed; cached memory is best, it is read many times).
 * Returns the number of lit tiles (>= 0; 0 = nothing written) or a negative FM_CINE_E* error, in
 * which case the frame was neither read nor written. A frame narrower or shorter than one cell has no
 * cells and returns 0. */
int fm_cine_apply(const struct fm_cine_frame *f, unsigned tier, uint16_t *map, uint32_t map_cells);

/* The same in two steps, so the compositing can run on several cores (the X-T5 build). fm_cine_prepare does
 * fm_cine_apply's checks, the analysis and the blur, and returns the number of tile rows to composite (0: no
 * cells, nothing to do) or a negative FM_CINE_E* error. fm_cine_composite then runs tile rows
 * [first, first + count) with lane's own row buffer (lane < FM_CINE_LANES, one caller per lane at a time)
 * and returns their lit tiles. Tile rows cover disjoint frame rows and only read the map, so any split
 * gives fm_cine_apply's bytes. The frame and map must stay as they are until the last composite returns. */
enum { FM_CINE_LANES = 4 };
int fm_cine_prepare(const struct fm_cine_frame *f, unsigned tier, uint16_t *map, uint32_t map_cells);
uint32_t fm_cine_composite(uint32_t first, uint32_t count, unsigned lane);

/* Map cells a frame needs: (width / cell) * (height / cell), floor (partial cells are not mapped).
 * Default geometry, 7728 x 5152: 322 * 214 = 68,908 cells (137,816 bytes). */
uint32_t fm_cine_cells_needed(uint32_t width, uint32_t height);

/* Host/test only: cell size and sample step in pixels (defaults 24, 6; half-resolution tests use 12, 3).
 * cell: multiple of 4 (tiles stay word aligned), 4..64; step divides cell, cell / step <= 16.
 * Returns 0, or FM_CINE_EINVAL leaving the geometry unchanged. */
int fm_cine_set_geometry(unsigned cell, unsigned step);

#endif
