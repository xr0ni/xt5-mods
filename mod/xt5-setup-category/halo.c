/* HALATION on X-T5 stills (FujiMod lib/halation, vendored aarch64 path: halo_core/extract/setting):
 * a warm/red glow bleeding from clipped highlights, at the preview-resize hook after LIGHT LEAKS and
 * before FILM BORDERS. The library is built for this hardware: it extracts highlights at a reduced
 * resolution (every other row once), pools a surround-weighted source, spreads an orange core and red
 * halo in linear light, and composites only the lit tiles, so the cost follows the lit area, not the
 * 40 MP frame.
 *
 * Memory: the plane is uncached, so the reduced-resolution workspace and the 68 KB tables live in cached
 * RAM: one 200 KB block from the firmware heap (malloc 0x15e1c58, as smp_pool.c and lutfilm.c), taken
 * once from the input task the first time HALATION is on (fm_halo_reserve), because the mod region has
 * no room for it. Without the block (heap short, or not normal cacheable memory) a shot gets no glow
 * (fm_halo_status 6) and nothing else changes. To bound the workspace on any aspect ratio, the cell is forced
 * to the coarsest (reduction 64) and the glow's pixel size is preserved through config.scale; a plane
 * that would still exceed MAX_CELLS is skipped (no glow, never an overflow). The cubic B-spline
 * compositing hides the coarse cell grid.
 *
 * One row HALATION (items.c): OFF, SUBTLE / MEDIUM / STRONG (warm), RED LIGHT / MEDIUM / STRONG and
 * MIST / MIST STRONG (white). OFF (value 0) adds nothing and is skipped before any work.
 *
 * RED tiers: the cine engine (cine.c, from the X-E5 port: the library's red came out as a thin outline,
 * and cannot make the soft red disc CineStill 800T puts around lights). Its cell map shares memory with
 * the library's tables and planes (one halation a shot), so a RED shot makes the library build its tables
 * again; it reads the plane through the cached view and composites its tile rows on all four cores. */
#include <stdbool.h>
#include <stdint.h>
#include "fm_target.h"
#include "x70_halation.h"
#include "x70_halation_setting.h"
#include "leaks.h"
#include "smp_pool.h"
#include "scratch.h"
#include "cine.h"

uint32_t fm_item_value(unsigned item);

/* reduction 64: columns,rows each <= ceil(8192/64) = 128, so cells <= 128*128. */
enum { REDUCTION = 64, MAX_COLUMNS = 128, MAX_CELLS = MAX_COLUMNS * MAX_COLUMNS };

/* value 1.. -> (strength, color, size, red); red > 0: a RED tier, run by cine.c (tier = red). */
static const struct { unsigned char strength, color, size, red; } presets[] = {
    {X70_HALO_WEAK,   X70_HALO_WARM, X70_HALO_SIZE_REALISTIC, 0},   /* SUBTLE */
    {X70_HALO_MEDIUM, X70_HALO_WARM, X70_HALO_SIZE_MEDIUM, 0},      /* MEDIUM */
    {X70_HALO_STRONG, X70_HALO_WARM, X70_HALO_SIZE_LARGE, 0},       /* STRONG */
    {0, 0, 0, FM_CINE_TIER_LIGHT},                                  /* RED LIGHT */
    {0, 0, 0, FM_CINE_TIER_MEDIUM},                                 /* RED MEDIUM */
    {0, 0, 0, FM_CINE_TIER_STRONG},                                 /* RED STRONG */
    {X70_HALO_MEDIUM, X70_HALO_NEUTRAL, X70_HALO_SIZE_LARGE, 0},    /* MIST: soft, wide, white diffusion glow */
    {X70_HALO_STRONG, X70_HALO_NEUTRAL, X70_HALO_SIZE_LARGE, 0},    /* MIST STRONG */
};

/* The library's tables (~68 KB, built once per preset) and four planes, or the cine map over the same
 * 200 KB: the map is 68,908 cells (137,816 bytes) at 7728 x 5152, so no RAM of its own. */
union halo_block {
    struct {
        struct x70_halo_tables tables;
        unsigned short plane[4][MAX_CELLS];
    } lib;
    uint16_t cine_map[1];
};
union halo_block *fm_halo_mem;                      /* heap block (fm_halo_reserve); the emulator sets it */
#define halo_mem (*fm_halo_mem)
#define tables (halo_mem.lib.tables)
enum { CINE_MAP_CELLS = sizeof(union halo_block) / sizeof(uint16_t) };
static unsigned int columns_row[MAX_COLUMNS];
static struct x70_halo_workspace workspace;       /* planes point into the heap block (set_workspace) */

static void set_workspace(void)
{
    for (unsigned i = 0; i < 4; ++i)
        workspace.plane[i] = halo_mem.lib.plane[i];
    workspace.cells = MAX_CELLS;
    workspace.columns = columns_row;
    workspace.column_capacity = MAX_COLUMNS;
}

/* Input task (xcape.c), ~10 times a second: the first time HALATION is on, take the block. One attempt per
 * power-on; malloc's entry words and the block's attributes are checked first, as in smp_pool.c. */
typedef void *(*malloc_fn)(uint64_t);
#define MALLOC ((malloc_fn)(uintptr_t)FM_MALLOC_ADDR)
static uint64_t at_par(uintptr_t va)
{
    uint64_t par;
    __asm__ volatile("at s1e1w, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    return par;
}
void fm_halo_reserve(void)
{
    static int tried;
    if (fm_halo_mem || tried || !fm_item_value(FM_ITEM_HALO))
        return;
    tried = 1;
    const volatile uint32_t *entry = (const volatile uint32_t *)(uintptr_t)FM_MALLOC_ADDR;
    if ((at_par(FM_MALLOC_ADDR) & 1) || entry[0] != FM_MALLOC_WORD0 || entry[1] != FM_MALLOC_WORD1)
        return;
    uint8_t *block = MALLOC(sizeof(union halo_block) + 64);
    if (!block)
        return;
    block = (uint8_t *)(((uintptr_t)block + 63) & ~(uintptr_t)63);
    for (uintptr_t p = (uintptr_t)block & ~(uintptr_t)4095; p < (uintptr_t)block + sizeof(union halo_block); p += 4096) {
        uint64_t par = at_par(p);
        if ((par & 1) || (par >> 56) != 0xff)
            return;                               /* not normal cacheable RAM: leaked, never used */
    }
    fm_halo_mem = (union halo_block *)block;
}
static unsigned built_preset;                    /* value the tables were built for, 0 none */

uint32_t fm_halo_status;                          /* last shot: 0 drawn, 1 off, 2 geometry, 3 prepare, 4 too big, 5 process,
                                                   * 6 no memory (heap block not taken) */
uint32_t fm_halo_cells, fm_halo_lit;              /* for DIAG.TXT */

static uint64_t timer_now(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}
uint32_t fm_halo_ticks;                           /* process ticks (cntvct), for DIAG timing */

/* The library extracts highlights by reading every other row of the whole plane. The plane is
 * uncached, so that full-frame read is seconds on the camera (xcape8: a shot never saved). The glow
 * only needs a coarse highlight map, so this samples a GRID per cell (SAMPLES x SAMPLES words) instead,
 * ~1/32 of the reads, and fills plane[0]/plane[1] with the same averages the library's extract writes
 * (excess*256/n and linear*256/n). The per-pixel math (chroma-weighted excess, extract table) matches
 * x70_halo_extract exactly. plane[2]/plane[3] are left for the mask stage. */
enum { SAMPLES = 8 };

static void extract_sparse(const struct x70_halo_raster *raster, const struct x70_halo_tables *t,
                           const struct x70_halo_workspace *w, unsigned mw, unsigned mh)
{
    unsigned r = t->config.reduction;
    for (unsigned by = 0; by < mh; ++by) {
        unsigned y0 = by * r, y1 = y0 + r > raster->height ? raster->height : y0 + r;
        unsigned dy = (y1 - y0) / SAMPLES ? (y1 - y0) / SAMPLES : 1;
        for (unsigned bx = 0; bx < mw; ++bx) {
            unsigned x0 = bx * r, x1 = x0 + r > raster->width ? raster->width : x0 + r;
            unsigned words = (x1 - x0) / 2, dx = words / SAMPLES ? words / SAMPLES : 1;
            unsigned sum_e = 0, sum_b = 0, n = 0;
            for (unsigned y = y0; y < y1; y += dy) {
                const unsigned *row = (const unsigned *)(raster->data + (uintptr_t)y * raster->stride);
                for (unsigned wx = 0; wx < words; wx += dx) {
                    unsigned pixel = row[(x0 >> 1) + wx];
                    unsigned cb = (pixel >> 16) & 255, cr = pixel >> 24;
                    unsigned a = cb > 128 ? cb - 128 : 128 - cb, b = cr > 128 ? cr - 128 : 128 - cr;
                    unsigned weight = 256 - 2 * (a > b ? a : b);
                    if (weight < 64)
                        weight = 64;
                    unsigned v0 = t->extract[pixel & 255], v1 = t->extract[(pixel >> 8) & 255];
                    sum_e += ((v0 >> 16) * weight >> 8) + ((v1 >> 16) * weight >> 8);
                    sum_b += (v0 & 0xffff) + (v1 & 0xffff);
                    n += 2;
                }
            }
            unsigned at = by * mw + bx;
            w->plane[0][at] = n ? (unsigned short)((sum_e << 8) / n) : 0;
            w->plane[1][at] = n ? (unsigned short)((sum_b << 8) / n) : 0;
        }
    }
}

int x70_halo_mask(const struct x70_halo_raster *, const struct x70_halo_tables *,
                  const struct x70_halo_workspace *);
int x70_halo_composite(const struct x70_halo_raster *, const struct x70_halo_tables *,
                       const struct x70_halo_workspace *, unsigned first, unsigned count);

/* Composite tile rows across the cores (smp_pool.c): tile rows cover disjoint plane rows, the tables and
 * the light map are read-only, and the tile dither keys on coordinates, so any split gives the same pixels.
 * Static so a worker that finishes late still reads valid memory. */
static struct x70_halo_raster halo_raster;
static volatile int halo_lit[FM_SMP_LANES], halo_error;

static void halo_rows(uint32_t lane, uint32_t first, uint32_t count, void *arg)
{
    (void)arg;
    int n = x70_halo_composite(&halo_raster, &tables, &workspace, first, count);
    if (n < 0)
        halo_error = n;
    else if (lane < FM_SMP_LANES)
        halo_lit[lane] += n;
}

/* cine.c's frame reads (FM_CINE_VIEW, mod.json): the cached view with the lines dropped first (earlier
 * effects wrote the plane), else the plane itself. */
const volatile void *fm_cine_view(const volatile void *p, uint32_t bytes)
{
    const volatile void *view = fm_plane_alias_of(p, bytes);
    if (!view)
        return p;
    fm_scratch_cache(view, bytes, 1);
    return view;
}

_Static_assert(FM_SMP_LANES <= FM_CINE_LANES, "a cine row buffer per pool lane");
static volatile uint32_t cine_lit[FM_SMP_LANES];

static void cine_rows(uint32_t lane, uint32_t first, uint32_t count, void *arg)
{
    (void)arg;
    if (lane < FM_SMP_LANES)
        cine_lit[lane] += fm_cine_composite(first, count, lane);
}

/* RED LIGHT / MEDIUM / STRONG. Status as the library's: 4 the map is too small, 5 running, 0 drawn. */
static void cine_apply(unsigned char *data, uint32_t width, uint32_t height, uint32_t pitch, unsigned tier)
{
    const struct fm_cine_frame frame = {data, width, height, pitch};
    built_preset = 0;                             /* the map overwrites the library's tables */
    fm_halo_cells = fm_cine_cells_needed(width, height);
    uint64_t t0 = timer_now();
    fm_halo_status = 5;
    int rows = fm_cine_prepare(&frame, tier, halo_mem.cine_map, CINE_MAP_CELLS);
    if (rows > 0) {
        for (unsigned l = 0; l < FM_SMP_LANES; ++l)
            cine_lit[l] = 0;
        fm_smp_parallel_for((uint32_t)rows, 2, cine_rows, 0);   /* two 24-px tile rows per chunk */
        rows = (int)(cine_lit[0] + cine_lit[1] + cine_lit[2] + cine_lit[3]);
    }
    fm_halo_ticks = (uint32_t)(timer_now() - t0);
    if (rows < 0) {
        fm_halo_status = 4;
        return;
    }
    fm_halo_lit = (uint32_t)rows;
    fm_halo_status = 0;
}

void fm_halation_apply(const void *descriptor)
{
    unsigned value = fm_item_value(FM_ITEM_HALO);
    fm_halo_status = 1;
    if (!value || value > sizeof presets / sizeof presets[0])
        return;
    const volatile uint32_t *d = descriptor;
    unsigned char *data = (unsigned char *)(uintptr_t)(d[2] | (uint64_t)d[3] << 32);
    uint32_t pitch = d[8], bytes = d[9], height = d[10];
    fm_halo_status = 2;
    if (!data || ((uintptr_t)data & 7) || (pitch & 7) || (bytes & 7) || pitch < bytes || height < 64 || bytes / 2 > 8192)
        return;
    fm_halo_status = 6;
    if (!fm_halo_mem)
        return;
    set_workspace();
    if (presets[value - 1].red) {
        cine_apply(data, bytes / 2, height, pitch, presets[value - 1].red);
        return;
    }

    if (built_preset != value) {
        struct x70_halo_config config;
        const typeof(presets[0]) *p = &presets[value - 1];
        fm_halo_status = 3;
        if (x70_halo_setting_config(p->strength, p->color, p->size, bytes / 2, &config))
            return;
        /* Coarsest cell, same glow in pixels: scale compensates for the larger cell. */
        unsigned r0 = config.reduction ? config.reduction : REDUCTION;
        unsigned s0 = config.scale ? config.scale : 256;
        unsigned scale = s0 * r0 / REDUCTION;
        config.reduction = REDUCTION;
        config.scale = scale < 64 ? 64 : scale > 512 ? 512 : scale;
        config.gain = config.gain * 5 / 4;           /* every preset 25% stronger (header max 1024) */
        if (config.gain > 1024)
            config.gain = 1024;
        if (x70_halo_prepare(&config, &tables))
            return;
        built_preset = value;
    }

    const struct x70_halo_raster raster = {data, bytes / 2, height, pitch};
    unsigned columns, rows;
    fm_halo_status = 4;
    if (x70_halo_cells(&raster, &tables, &columns, &rows) || columns > MAX_COLUMNS || (uint64_t)columns * rows > MAX_CELLS)
        return;
    fm_halo_cells = columns * rows;

    uint64_t t0 = timer_now();
    fm_halo_status = 5;
    extract_sparse(&raster, &tables, &workspace, columns, rows);   /* cheap highlight map, not a full-frame read */
    int lit = x70_halo_mask(&raster, &tables, &workspace);
    if (lit > 0) {                                                 /* HALATION runs before LIGHT LEAKS, so */
        halo_raster = raster;                                      /* leaks no longer brightens the whole frame into it */
        halo_error = 0;
        for (unsigned l = 0; l < FM_SMP_LANES; ++l)
            halo_lit[l] = 0;
        fm_smp_parallel_for(rows + 1, 1, halo_rows, 0);           /* one tile row (64 plane rows) per chunk */
        lit = halo_error ? halo_error : halo_lit[0] + halo_lit[1] + halo_lit[2] + halo_lit[3];
    }
    fm_halo_ticks = (uint32_t)(timer_now() - t0);
    if (lit < 0)
        return;
    fm_halo_lit = (uint32_t)lit;
    fm_halo_status = 0;
}
