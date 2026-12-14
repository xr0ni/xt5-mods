/* LUT FILM: a LUT in the camera's own colour pipeline (X-T5 4.31), after sawdsawd's X-T5 research (x70view
 * research/xt5-431/film-lut, realtime-luts.md, lut-film-rows.md and the film_lut module, camera-proven there).
 *
 * The X-T5 has four hardware 3D colour tables (0x1bdaea0 + type * 0xb640, section 4, never reloaded); table 2
 * is NOSTALGIC NEG's. With LUT FILM on, NOSTALGIC NEG's slot develops neutrally and table 2 holds the LUT:
 *   - its seven colour-selector words (section 5 data) point at a zero key, so the film stage is neutral;
 *   - its tone curves 27/28/29 hold a log encoding of camera linear;
 *   - table 2 maps that, through plain Rec.709, to the LUT's look (tools/lut/film.py builds it offline:
 *     FUJIMOD\LUTS\FILM<n>.BIN, FILM0 = plain REC.709);
 *   - the two prepared still buffers of type 2 ([0x4ba5e08] plain, [0x4ba5e28] toned) are repacked with the
 *     stock packer 0x137ab88. Live view rebuilds its own table from table 2 on its next job (a film or
 *     setting change), so pick LUT FILM first, then NOSTALGIC NEG.
 * LUT FILM OFF puts the stock words, curves and table back (saved from RAM at the first use, after checking
 * they are the stock 4.31 bytes: on any other firmware nothing is touched), so NOSTALGIC NEG is stock again.
 * The section 5 reload (~22 s after power-on) restores the words: fm_lutfilm_poll writes them again.
 *
 * Memory: the stock copy and the loaded file (2 x 46,912 bytes) come from the firmware heap (malloc
 * 0x15e1c58, as smp_pool.c), once; the mod region has no room for them. Input task only (fm_lutfilm_poll,
 * from xcape.c's input gate, ~10 times a second). */
#include <stdbool.h>
#include <stdint.h>
#include "fm_target.h"
#include "leaks.h"
#include "scratch.h"
#include "trace.h"

unsigned read_file(const char *name, void *buf, unsigned cap);
uint32_t fm_item_value(unsigned item);
bool fm_card_busy(void);
extern volatile uint32_t fm_xc_live;          /* xcape.c: 0 in the emulator (no page mapper there) */

typedef int (*mapper_fn)(uintptr_t address, uint64_t size, unsigned flags);
typedef void (*pack_fn)(const void *src, void *dst);
typedef void *(*malloc_fn)(uint64_t bytes);
#define MAPPER ((mapper_fn)(uintptr_t)FM_MAPPER_ADDR)
#define PACK ((pack_fn)0x0137ab88ul)          /* (18^3 source table, hardware buffer) */
#define MALLOC ((malloc_fn)(uintptr_t)FM_MALLOC_ADDR)
#define TABLE2 0x01bf1b20ul                   /* 0x1bdaea0 + 2 * 0xb640 */
#define TABLE_COUNT 0x01c087a0ul              /* 4 on 4.31 */
#define CURVES (0x01bc8ce8ul + 76u * 27u)     /* tone records 27, 28, 29 */
#define BUF_PLAIN 0x04ba5e08ul
#define BUF_TONED 0x04ba5e28ul

enum {
    TABLE_BYTES = 0xb640, CURVE_BYTES = 3 * 76, WORDS = 7, ZERO_KEY = 0xb9b8, RWX = 7,
    MAGIC = 0x4d4c4658u /* "XFLM" */, VERSION = 1,
    STOCK_TABLE_SUM = 0x65797174u, STOCK_CURVE_SUM = 0x7720235au,   /* 4.31 table 2 / curves 27-29, u32 sums */
};
static const uint32_t site[WORDS] = {0x0336d4f4u, 0x03364608u, 0x03366c00u, 0x03366b10u,
                                     0x03366b60u, 0x03366bb0u, 0x03366448u};
static const uint16_t stock_word[WORDS] = {0xac47, 0xaf31, 0xbf01, 0xbf2d, 0xbf43, 0xbf17, 0xb999};

struct film {                                 /* tools/lut/film.py */
    uint32_t magic, version, sum, bytes;
    uint8_t curves[CURVE_BYTES], pad[12];
    uint8_t table[TABLE_BYTES];
};
_Static_assert(sizeof(struct film) == 256 + TABLE_BYTES, "FILM file layout");

/* fm_film_mem: [0] the stock bytes, [1] the loaded file (the emulator sets it; no heap there).
 * fm_film_status: FILM_* below, for DIAG and the trace. */
struct film *fm_film_mem;
enum { FILM_OFF, FILM_ON, FILM_NO_FILE, FILM_BAD_FILE, FILM_NO_MEMORY, FILM_NOT_STOCK, FILM_MAPPER, FILM_NO_BUFFERS };
volatile uint32_t fm_film_status, fm_film_rewrites;
static uint32_t done = ~0u;                   /* the value last acted on */
static bool saved, active, packed, refused;

static uint32_t sum32(const volatile void *p, uint32_t bytes)
{
    const volatile uint32_t *w = p;
    uint32_t s = 0;
    for (uint32_t i = 0; i < bytes / 4; ++i)
        s += w[i];
    return s;
}

static bool map(uintptr_t at, uint32_t bytes)
{
    if (!fm_xc_live)
        return true;
    for (uintptr_t page = at & ~(uintptr_t)0xfff; page < at + bytes; page += 0x1000)
        if (MAPPER(page, 0x1000, RWX))
            return false;
    return true;
}

static void put(uintptr_t at, const void *src, uint32_t bytes)
{
    volatile uint32_t *d = (volatile uint32_t *)at;
    const uint32_t *s = src;
    for (uint32_t i = 0; i < bytes / 4; ++i)
        d[i] = s[i];
    fm_scratch_cache((const volatile void *)at, bytes, 1);
}

static void write_words(bool lut)
{
    for (unsigned k = 0; k < WORDS; ++k) {
        volatile uint32_t *w = (volatile uint32_t *)(uintptr_t)site[k];
        uint32_t want = lut ? ZERO_KEY : stock_word[k];
        if (*w != want && map(site[k], 4)) {
            *w = want;
            fm_scratch_cache(w, 4, 1);
        }
    }
}

/* The still buffers are prepared by the camera after boot: until both exist, try again on later polls. */
static void repack(const struct film *f)
{
    uint64_t plain = *(const volatile uint64_t *)BUF_PLAIN, toned = *(const volatile uint64_t *)BUF_TONED;
    if (!plain || !toned) {
        fm_film_status = FILM_NO_BUFFERS;
        return;
    }
    PACK(f->table, (void *)plain);
    fm_scratch_cache((const volatile void *)plain, TABLE_BYTES, 1);
    PACK(f->table, (void *)toned);
    fm_scratch_cache((const volatile void *)toned, TABLE_BYTES, 1);
    packed = true;
    fm_film_status = active ? FILM_ON : FILM_OFF;
}

/* First use: the bytes must be stock 4.31's (else nothing is ever written); keep a copy for OFF. */
static bool save_stock(void)
{
    if (saved)
        return true;
    if (refused)
        return false;
    bool words_ok = true;
    for (unsigned k = 0; k < WORDS; ++k)
        words_ok &= *(const volatile uint32_t *)(uintptr_t)site[k] == stock_word[k];
    if (*(const volatile uint32_t *)TABLE_COUNT != 4 || !words_ok ||
        sum32((const volatile void *)TABLE2, TABLE_BYTES) != STOCK_TABLE_SUM ||
        sum32((const volatile void *)CURVES, CURVE_BYTES) != STOCK_CURVE_SUM) {
        refused = true;
        fm_film_status = FILM_NOT_STOCK;
        return false;
    }
    if (!fm_film_mem && fm_xc_live)
        fm_film_mem = MALLOC(2 * sizeof(struct film));
    if (!fm_film_mem) {
        fm_film_status = FILM_NO_MEMORY;
        return false;
    }
    struct film *s = &fm_film_mem[0];
    const volatile uint8_t *c = (const volatile uint8_t *)CURVES;
    for (unsigned i = 0; i < CURVE_BYTES; ++i)
        s->curves[i] = c[i];
    const volatile uint32_t *t = (const volatile uint32_t *)TABLE2;
    for (unsigned i = 0; i < TABLE_BYTES / 4; ++i)
        ((uint32_t *)s->table)[i] = t[i];
    saved = true;
    return true;
}

static bool valid(const struct film *f, unsigned bytes)
{
    return bytes == sizeof *f && f->magic == MAGIC && f->version == VERSION && f->bytes == TABLE_BYTES &&
           sum32(f->curves, sizeof *f - 16) == f->sum &&
           f->curves[0] == 27 && f->curves[76] == 28 && f->curves[152] == 29;
}

/* Table, curves and words for f (lut: a LUT film; else the stock copy), then the still buffers. */
static void install(const struct film *f, bool lut)
{
    if (!map(TABLE2, TABLE_BYTES) || !map(CURVES, CURVE_BYTES)) {
        fm_film_status = FILM_MAPPER;
        return;
    }
    put(TABLE2, f->table, TABLE_BYTES);
    put(CURVES, f->curves, CURVE_BYTES);
    active = lut;
    write_words(lut);
    packed = false;
    repack(f);
}

/* Value v of the LUT FILM row: 0 OFF, 1 REC.709 (FILM0.BIN), 2..8 LUT 1..7 (FILM1..7.BIN). */
static void select(uint32_t v)
{
    if (!save_stock())
        return;
    uint32_t why = FILM_OFF;
    if (v) {
        char name[] = "LUTS\\FILM0.BIN";
        name[9] = (char)('0' + v - 1);
        struct film *f = &fm_film_mem[1];
        unsigned n = fm_xc_live ? read_file(name, f, sizeof *f) : sizeof *f;
        if (valid(f, n)) {
            install(f, true);
            return;
        }
        why = n ? FILM_BAD_FILE : FILM_NO_FILE;
    }
    install(&fm_film_mem[0], false);          /* OFF, or no usable file: stock NOSTALGIC NEG */
    if (why && fm_film_status == FILM_OFF)
        fm_film_status = why;
}

void fm_lutfilm_poll(void)
{
    uint32_t v = fm_item_value(FM_ITEM_LUTFILM);
    if (v != done) {
        if (!v && !saved) {                   /* OFF and never used: nothing to undo */
            done = v;
            return;
        }
        if (fm_card_busy())                   /* a still is being saved: read the file afterwards */
            return;
        done = v;
        select(v);
        fm_trace(FM_EV_LUTFILM, v, fm_film_status);
        return;
    }
    if (!saved)
        return;
    const struct film *f = &fm_film_mem[active];
    if (active && *(const volatile uint32_t *)(uintptr_t)site[0] != ZERO_KEY) {   /* section 5 reload */
        write_words(true);
        ++fm_film_rewrites;
    }
    if (!packed && !fm_card_busy())          /* buffers that were not ready yet, never during a still */
        repack(f);
}
