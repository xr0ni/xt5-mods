/* LUT: a 3D colour look-up table from the SD card on the developed main plane, at hook B before every
 * other still effect (still_probe.c), so the film effects sit on the graded picture and the primary, its
 * preview and its thumbnail all carry the grade.
 *
 * Files: FUJIMOD\LUTS\LUT1.BIN .. LUT7.BIN, made on a computer from any .cube by tools/lut/cube_to_xlut.py.
 * The converter does the colour work offline: each node is a point of the plane's own full-range BT.601
 * YCbCr cube (17 per axis), and holds where the .cube sends that colour, as an absolute YCbCr built from
 * the node plus the LUT's change (so an identity .cube is an exact identity here, gamut edges included).
 * On the camera a pixel pair is one tetrahedral interpolation in YCbCr: no colour conversion, integers
 * only (the mod is built -mgeneral-regs-only).
 *
 * Node word (u64): three 21-bit lanes, Y | Cb << 21 | Cr << 42, each (value + 128) * 16 in 0..8176
 * (-128..+383.94 codes in 1/16 code). Interpolation weights are in 1/128 of a cell, so a lookup's lane is
 * at most 8176 * 128 < 2^21: the three channels are blended in one 64-bit multiply-add per corner with no
 * lane carrying into the next. A pixel pair (Y0 Y1 Cb Cr, 4:2:2) is one lookup at its mean luma: Cb/Cr
 * come from it, and each luma from the tetrahedron's affine luma slope (lut_row). Camera: the first
 * version (two lookups a pair) cost ~125 instructions a pair, ~2.5 s on an L frame.
 *
 * Loading: the table is read when the row is set (menu.c fm_setup_category_apply) and, failing that, at the
 * first shot that needs it (a value restored at boot). A missing or invalid file leaves the shot ungraded;
 * fm_lut_status says why (DIAG.TXT). */
#include <stdbool.h>
#include <stdint.h>
#include "fm_target.h"
#include "leaks.h"
#include "scratch.h"
#include "smp_pool.h"
#include "trace.h"

uint32_t fm_item_value(unsigned item);
unsigned read_file(const char *name, void *buf, unsigned cap);
extern volatile uint32_t fm_xc_live;

enum { GRID = 17, NODES = GRID * GRID * GRID, STEP = 128, LUT_SLOTS = 7 };
enum { MAGIC = 0x54554c58u /* "XLUT" */, VERSION = 1 };
enum { S_Y = GRID * GRID, S_CB = GRID, S_CR = 1 };

struct lut_file {
    uint32_t magic;
    uint16_t version, grid;
    uint32_t nodes;
    uint32_t sum;                  /* 32-bit sum of the node words' low and high halves */
    char title[32];
    uint64_t node[NODES];
};
_Static_assert(sizeof(struct lut_file) == 48 + 8 * NODES, "tools/lut/cube_to_xlut.py layout");

struct lut_file fm_lut;           /* global: the emulator check writes a file image here */
static uint16_t place[256];        /* code -> cell << 8 | weight (0..128): node i sits at code i*255/16 */
/* The same, ready for the pixel loop: node offset | weight << 16 per axis, the luma position in weight
 * units (cell * 128 + weight), and clamp8 for a lane's code index ((lane + 1024) >> 11, -128 biased). */
static uint32_t at_y[256], at_cb[256], at_cr[256];
static uint16_t at_lin[256];
static uint8_t clamp_lane[512];

/* DIAG.TXT: status 0 never loaded, 1 ready, 2 file missing/short, 3 bad header, 4 bad checksum;
 * the slot that is ready (0 none), runs, ticks of the latest run. */
volatile uint32_t fm_lut_status, fm_lut_ready, fm_lut_tried, fm_lut_runs, fm_lut_ticks;

/* Timing of the last LUT_TIMES shots (generic timer ticks), for FUJIMOD\LUTTIME.TXT (fm_lut_report). */
enum { LUT_TIMES = 8 };
struct fm_lut_time { uint32_t width, height, total, read, work, write; };
static struct fm_lut_time fm_lut_times[LUT_TIMES];
static uint32_t lut_reported;

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static void place_init(void)
{
    if (place[255])
        return;
    for (unsigned v = 0; v < 256; ++v) {
        unsigned pos = (v * (GRID - 1) * STEP * 2 + 255) / (255 * 2);   /* round(v * 16 * 128 / 255) */
        unsigned cell = pos / STEP, weight = pos % STEP;
        if (cell >= GRID - 1)
            cell = GRID - 2, weight = STEP;   /* code 255: the far corner of the last cell */
        place[v] = (uint16_t)(cell << 8 | weight);
        at_y[v] = cell * S_Y | weight << 16;
        at_cb[v] = cell * S_CB | weight << 16;
        at_cr[v] = cell * S_CR | weight << 16;
        at_lin[v] = (uint16_t)(cell * STEP + weight);
    }
    for (unsigned i = 0; i < 512; ++i)
        clamp_lane[i] = (uint8_t)(i < 128 ? 0 : i > 383 ? 255 : i - 128);
}

/* Validate the table in `fm_lut` and make `slot` ready, or record why not. */
static void lut_validate(unsigned slot, unsigned bytes)
{
    if (bytes < sizeof fm_lut) {
        fm_lut_status = 2;
        return;
    }
    if (fm_lut.magic != MAGIC || fm_lut.version != VERSION || fm_lut.grid != GRID || fm_lut.nodes != NODES) {
        fm_lut_status = 3;
        return;
    }
    uint32_t sum = 0;
    for (unsigned i = 0; i < NODES; ++i)
        sum += (uint32_t)fm_lut.node[i] + (uint32_t)(fm_lut.node[i] >> 32);
    if (sum != fm_lut.sum) {
        fm_lut_status = 4;
        return;
    }
    place_init();
    fm_lut_status = 1;
    fm_lut_ready = slot;
}

/* Read FUJIMOD\LUTS\LUT<slot>.BIN (slot 1..7); slot 0 just drops the table. Menu task or still task.
 * In the emulator (fm_xc_live 0) there is no card: the check has written the file image into fm_lut. */
static volatile uint32_t lut_pending;   /* a menu pick postponed while a still was saved (trace.h card guard) */
void fm_lut_select(unsigned slot)
{
    fm_lut_ready = 0;                 /* a shot in flight now skips the LUT rather than read a half-loaded table */
    bool still = fm_trace_log.still_depth != 0;      /* the still task's first-shot load runs as before */
    if (!still && slot && slot <= LUT_SLOTS && fm_card_busy()) {
        /* Menu pick while a still is being saved: read it once the card is quiet. fm_lut_tried is cleared,
         * so if a shot comes first fm_lut_apply loads the table there, as for a value restored at boot. */
        fm_lut_tried = 0;
        lut_pending = slot;
        fm_card_defer(FM_CARD_LUT);
        return;
    }
    lut_pending = 0;
    fm_lut_tried = slot;
    if (!slot || slot > LUT_SLOTS)
        return;
    char name[] = "LUTS\\LUT0.BIN";
    name[8] = (char)('0' + slot);
    fm_trace(FM_EV_LUT_LOAD, slot, still);
    lut_validate(slot, fm_xc_live ? read_file(name, &fm_lut, sizeof fm_lut) : sizeof fm_lut);
    fm_trace(FM_EV_LUT_LOAD_DONE, slot, fm_lut_status);
}

/* The postponed pick (menu.c fm_card_job), unless a shot has loaded it meanwhile. */
void fm_lut_select_pending(void)
{
    unsigned slot = lut_pending;
    if (slot && fm_lut_ready != slot)
        fm_lut_select(slot);
    lut_pending = 0;
}

/* ---- slot names for the MODS menu ----------------------------------------------------------------------
 * The converters store the .cube's name in the 32-byte title of the header. The menu shows "1: Name"; only
 * the 48-byte headers are read (not the 39 KB node tables), once per power-on and again when the LUT list is
 * opened, from the menu (input) task. Names keep the characters the menu font has; '_' becomes a space. */
enum { NAME_MAX = 32 };
enum { NAME_UNREAD, NAME_MISSING, NAME_UNTITLED, NAME_OK };
static char lut_names[LUT_SLOTS + 1][NAME_MAX];
static uint8_t lut_name_state[LUT_SLOTS + 1];
static uint32_t lut_names_read;

/* Take a slot's name from its header (`bytes` read). Also the emulator's entry point (no card there). */
void fm_lut_name_set(unsigned slot, const void *head, unsigned bytes)
{
    if (!slot || slot > LUT_SLOTS)
        return;
    const struct lut_file *f = (const struct lut_file *)head;
    if (bytes < 48 || f->magic != MAGIC || f->version != VERSION || f->grid != GRID || f->nodes != NODES) {
        lut_name_state[slot] = NAME_MISSING;
        return;
    }
    /* Tidy names from LUT packs: "Presetpro - Kodachrome 64.jpg" -> "Kodachrome 64" (a brand before the
     * first " - ", an image/.cube extension at the end). Same rule as tools/lut/xlut.py clean_title. */
    unsigned from = 0, to = 0;
    while (to < sizeof f->title && f->title[to])
        ++to;
    for (unsigned i = 0; i + 3 < to; ++i)
        if (f->title[i] == ' ' && f->title[i + 1] == '-' && f->title[i + 2] == ' ') {
            if (i)
                from = i + 3;
            break;
        }
    static const char *const ext[] = {".jpg", ".jpeg", ".png", ".tif", ".tiff", ".cube"};
    for (unsigned e = 0; e < sizeof ext / sizeof ext[0]; ++e) {
        unsigned n = 0;
        while (ext[e][n]) ++n;
        if (to - from > n) {
            unsigned j = 0;
            while (j < n && (f->title[to - n + j] | 0x20) == ext[e][j]) ++j;
            if (j == n) { to -= n; break; }
        }
    }
    char *d = lut_names[slot];
    unsigned k = 0;
    for (unsigned i = from; i < to && k < NAME_MAX - 1; ++i) {
        char c = f->title[i];
        if (c == '_' || c == '\t')
            c = ' ';
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        int ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        for (const char *p = " ./:-+%'(),&"; !ok && *p; ++p)
            ok = c == *p;
        if (ok && !(c == ' ' && (k == 0 || d[k - 1] == ' ')))
            d[k++] = c;
    }
    while (k && d[k - 1] == ' ')
        --k;
    d[k] = 0;
    lut_name_state[slot] = k ? NAME_OK : NAME_UNTITLED;
}

/* Read the seven headers: once per power-on, or again with `force` (the LUT list opening). Menu task. */
void fm_lut_names_load(int force)
{
    if (!fm_xc_live || (lut_names_read && !force))
        return;
    if (fm_card_skip(FM_CARD_LUT_NAMES))             /* a still is being saved: names at the next open */
        return;
    lut_names_read = 1;
    for (unsigned s = 1; s <= LUT_SLOTS; ++s) {
        char name[] = "LUTS\\LUT0.BIN";
        name[8] = (char)('0' + s);
        union { struct { uint32_t w[4]; char t[32]; } h; uint64_t align; } u;
        fm_lut_name_set(s, &u, read_file(name, &u, sizeof u.h));
    }
}

/* A slot's name; "" when unknown or untitled (the menu shows "LUT n"); 0 when the slot has no usable file. */
const char *fm_lut_name(unsigned slot)
{
    if (!slot || slot > LUT_SLOTS)
        return "";
    switch (lut_name_state[slot]) {
    case NAME_OK: return lut_names[slot];
    case NAME_MISSING: return 0;
    default: return "";
    }
}

enum { LANE = (1u << 21) - 1 };

static inline unsigned clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (unsigned)v; }

/* Grade `pairs` Y0 Y1 Cb Cr groups in place (a cached, 4-byte aligned row). A pair is ONE tetrahedral
 * lookup, at the pair's mean luma and its shared chroma: that gives the pair's new Cb/Cr, and each pixel's
 * luma follows from the mean's luma plus the tetrahedron's luma slope. Inside one tetrahedron the map is
 * affine, so this is exact while both pixels fall in the mean's tetrahedron; the table is continuous and
 * piecewise affine, so the step across a face is tiny. Every lane is (v + 128) * 2048. */
static void lut_row(unsigned char *row, unsigned pairs)
{
    uint32_t *p = (uint32_t *)row;
    const uint64_t *node = fm_lut.node;
    uint32_t last_in = ~p[0], last_out = 0;      /* never equal to the first pair */
    for (unsigned k = 0; k < pairs; ++k) {
        uint32_t in = p[k];
        if (in == last_in) {                     /* flat areas: the same pair as the last one */
            p[k] = last_out;
            continue;
        }
        unsigned y0 = in & 0xff, y1 = in >> 8 & 0xff, m = (y0 + y1 + 1) >> 1;
        uint32_t ty = at_y[m], tb = at_cb[in >> 16 & 0xff], tr = at_cr[in >> 24];
        const uint64_t *n = node + (ty & 0xffff) + (tb & 0xffff) + (tr & 0xffff);
        /* Order the three weights high to low; the path walks the cube's edges in that order. */
        unsigned f1 = ty >> 16, f2 = tb >> 16, f3 = tr >> 16, s1 = S_Y, s2 = S_CB, s3 = S_CR, t;
#define SWAP(a, b) (t = a, a = b, b = t)
        if (f2 > f1) SWAP(f1, f2), SWAP(s1, s2);
        if (f3 > f2) SWAP(f2, f3), SWAP(s2, s3);
        if (f2 > f1) SWAP(f1, f2), SWAP(s1, s2);
#undef SWAP
        (void)s3;
        uint64_t n0 = n[0], na = n[s1], nb = n[s1 + s2], nc = n[S_Y + S_CB + S_CR];
        uint64_t o = n0 * (STEP - f1) + na * (f1 - f2) + nb * (f2 - f3) + nc * f3;
        /* luma slope: the luma lanes' difference across the path's luma edge */
        uint64_t lo = s1 == S_Y ? n0 : s2 == S_Y ? na : nb, hi = s1 == S_Y ? na : s2 == S_Y ? nb : nc;
        int gy = (int)(hi & LANE) - (int)(lo & LANE);
        int ym = (int)(o & LANE) + 1024, lm = at_lin[m];
        unsigned a = clamp8(((ym + gy * (at_lin[y0] - lm)) >> 11) - 128);
        unsigned b = clamp8(((ym + gy * (at_lin[y1] - lm)) >> 11) - 128);
        uint32_t out = a | b << 8 | (uint32_t)clamp_lane[((o >> 21 & LANE) + 1024) >> 11] << 16
                     | (uint32_t)clamp_lane[((o >> 42 & LANE) + 1024) >> 11] << 24;
        p[k] = out;
        last_in = in, last_out = out;
    }
}

/* One LUT pass, static so a worker that finishes late still reads valid memory. Times: lane 0 only. */
static struct lut_pass { uint64_t addr; uint32_t pitch, bytes; uint64_t t_read, t_work; } lut_pass;

static void lut_rows(uint32_t lane, uint32_t first, uint32_t count, void *arg)
{
    const struct lut_pass *p = arg;
    uint64_t addr = p->addr;
    uint32_t pitch = p->pitch, bytes = p->bytes;
    unsigned char *row = fm_smp_lane_row(lane);
    uint64_t t_read = 0, t_work = 0;
    for (uint32_t y = first; y < first + count; ++y) {
        uint64_t *line = (uint64_t *)(uintptr_t)(addr + (uint64_t)y * pitch);
        uint64_t a = ticks();
        fm_scratch_cache(line, bytes, 1);
        fm_plane_read(row, line, bytes);
        uint64_t b = ticks();
        lut_row(row, bytes / 4);
        uint64_t c = ticks();
        fm_plane_write(line, row, bytes);
        fm_scratch_cache(line, bytes, 0);
        t_read += b - a, t_work += c - b;
    }
    if (!lane)
        lut_pass.t_read += t_read, lut_pass.t_work += t_work;
}

void fm_lut_apply(const void *descriptor)
{
    unsigned slot = fm_item_value(FM_ITEM_LUT);
    if (!slot || slot > LUT_SLOTS)
        return;                                    /* OFF: the plane is never read */
    if (fm_lut_ready != slot) {
#ifndef FM_LUT_LOAD_ON_SHOT
#define FM_LUT_LOAD_ON_SHOT 1                      /* X-T5; 0: the still task never reads the card (fm_target.h) */
#endif
        if (FM_LUT_LOAD_ON_SHOT && fm_lut_tried != slot)
            fm_lut_select(slot);                   /* a value restored at boot: load at the first shot */
        if (fm_lut_ready != slot)
            return;
    }
    const volatile uint32_t *d = descriptor;
    if (!d)
        return;
    uint64_t addr = d[2] | (uint64_t)d[3] << 32;
    uint32_t pitch = d[8], bytes = d[9], height = d[10];
    if (!addr || (addr & 3) || (bytes & 3) || !bytes || bytes > FM_SCRATCH_ROW || pitch < bytes || !height)
        return;
    uint64_t t0 = ticks();
    lut_pass = (struct lut_pass){addr, pitch, bytes, 0, 0};
    fm_smp_parallel_for(height, 16, lut_rows, &lut_pass);   /* smp_pool.c: rows across the cores */
    uint64_t total = ticks() - t0, t_read = lut_pass.t_read, t_work = lut_pass.t_work;
    fm_lut_ticks = (uint32_t)total;
    struct fm_lut_time *r = &fm_lut_times[fm_lut_runs % LUT_TIMES];
    r->width = bytes / 2, r->height = height, r->total = (uint32_t)total;
    r->read = (uint32_t)t_read, r->work = (uint32_t)t_work, r->write = (uint32_t)(total - t_read - t_work);
    ++fm_lut_runs;
}

/* LUTTIME.TXT text for the shots since the last report into buf[cap]; 0 if there is nothing new.
 * menu.c writes it when a mod row changes (the menu task, as XT5MOD.BIN). Times in microseconds. */
static unsigned put_u(char *b, unsigned n, unsigned cap, uint64_t v)
{
    char t[20];
    unsigned k = 0;
    do t[k++] = (char)('0' + v % 10), v /= 10; while (v && k < sizeof t);
    while (k && n < cap) b[n++] = t[--k];
    return n;
}
static unsigned put_s(char *b, unsigned n, unsigned cap, const char *s)
{
    while (*s && n < cap) b[n++] = *s++;
    return n;
}
extern uint64_t fm_clock_hz;                       /* datestamp.c */
unsigned fm_lut_report(char *b, unsigned cap)
{
    uint32_t runs = fm_lut_runs;
    if (runs == lut_reported)
        return 0;
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    const char *source = " (cntfrq)";
    if (!hz)                                       /* the X-T5 leaves cntfrq 0: the RTC-measured rate */
        hz = fm_clock_hz, source = " (RTC-measured)";
    if (!hz)                                       /* not measured yet: about 9.8 MHz on the X-T5 */
        hz = 9800000, source = " (assumed)";
    unsigned n = put_s(b, 0, cap, "LUT timing (us): shot WxH total read work write; hz ");
    n = put_u(b, n, cap, hz);
    n = put_s(b, n, cap, source);
    n = put_s(b, n, cap, "\r\n");
    uint32_t first = runs > LUT_TIMES ? runs - LUT_TIMES : 0;
    for (uint32_t i = first; i < runs; ++i) {
        const struct fm_lut_time *r = &fm_lut_times[i % LUT_TIMES];
        n = put_u(b, n, cap, i + 1), n = put_s(b, n, cap, " ");
        n = put_u(b, n, cap, r->width), n = put_s(b, n, cap, "x"), n = put_u(b, n, cap, r->height);
        const uint32_t *v = &r->total;
        for (unsigned k = 0; k < 4; ++k)
            n = put_s(b, n, cap, " "), n = put_u(b, n, cap, (uint64_t)v[k] * 1000000u / hz);
        n = put_s(b, n, cap, "\r\n");
    }
    lut_reported = runs;
    return n;
}
