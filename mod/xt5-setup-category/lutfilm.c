/* LUT FILMS: up to 8 LUTs as their own film simulations, after NOSTALGIC NEG in FILM SIMULATION, the Q menu and
 * the film pop-up, each with its LUT's name and its own LUT OPACITY. A port of sawdsawd's X-T5 LUT films
 * (x70view film_lut, research/xt5-431/lut-film-rows.md and film-lut.md, camera-proven on 4.31), with its
 * dedicated processing slot: NOSTALGIC NEG stays the stock film.
 *
 *   - The rows (builder/film_rows.py, on the card): UI and stored codes 27..34, which the value list maps to
 *     NOSTALGIC NEG's other codes, so every stock check and the pipeline see NOSTALGIC NEG. Row k is the k-th
 *     FILM<n>.BIN on the card (FUJIMOD\LUTS, n = 0..7, FILM0 = plain REC.709); the rows past the last file are
 *     taken out at runtime, the names go into runtime text slots.
 *   - Processing index 14 (look 11), which no film uses: its tone selectors pick curve 9 (no film uses it
 *     either; it gets the log encoding the FILM files carry), its chroma and luma selectors the zero key
 *     (neutral), its 3D table type 2. While a LUT film is selected, the image task's job copy moves
 *     NOSTALGIC NEG's index 12 to 14 (fm_film_copy, four call sites), and table 2 holds the LUT, blended with
 *     FILM0 (the plain base) by the film's LUT OPACITY. Otherwise table 2 is NOSTALGIC NEG's own again.
 *   - The menus land on NOSTALGIC NEG when they derive the selected row from the internal code (the LUT rows
 *     share it): menu_hooks.S sends ui_property_current_option(0x6a3) here, which answers the stored row.
 *   - The two prepared still buffers of type 2 ([0x4ba5e08], [0x4ba5e28]) are repacked with the stock packer
 *     0x137ab88 on every switch. Live view rebuilds its table on its next job (the menu closing).
 * Every address here is the same on 4.31 and 4.32 except the job copy (fm_target.h FM_FILM_COPY_*); the hook
 * words and the stock table are checked before anything is written.
 *
 * Memory: the stock table 2, the loaded file and FILM0 (3 x 47,168 bytes) come from the firmware heap, once.
 * Input task (fm_lutfilm_poll, xcape.c's input gate, ~10 times a second), except fm_film_copy (image task)
 * and fm_film_current_key (UI task). */
#include <stdbool.h>
#include <stdint.h>
#include "fm_target.h"
#include "leaks.h"
#include "scratch.h"
#include "trace.h"
#include "x70mod.h"

unsigned read_file(const char *name, void *buf, unsigned cap);
void write_file(const char *name, const void *data, unsigned size);
uint32_t fm_item_value(unsigned item);
void fm_item_show(unsigned item, uint32_t v);
bool fm_card_busy(void);
const char *fm_lut_name(unsigned slot);
void fm_lut_names_load(int force);
extern volatile uint32_t fm_xc_live;          /* xcape.c: 0 in the emulator (no page mapper, no card there) */
int fm_film_icons_build(const char *letters, unsigned char *mem);   /* filmicon.c */
int fm_film_icons_write(int on);
uint64_t fm_film_icon_id(unsigned row, unsigned size);

typedef int (*mapper_fn)(uintptr_t address, uint64_t size, unsigned flags);
typedef void (*pack_fn)(const void *src, void *dst);
typedef void *(*malloc_fn)(uint64_t bytes);
typedef int (*get_setting_fn)(unsigned id, int index);
typedef void (*copy_fn)(uint64_t dst, uint64_t src);
#define MAPPER ((mapper_fn)(uintptr_t)FM_MAPPER_ADDR)
#define MALLOC ((malloc_fn)(uintptr_t)FM_MALLOC_ADDR)
#define PACK ((pack_fn)0x0137ab88ul)          /* (18^3 source table, hardware buffer) */
#define GET_SETTING ((get_setting_fn)0x0113360cul)   /* fuji_get_property32(id, 0): the stored code */
#define TABLE2 0x01bf1b20ul                   /* 0x1bdaea0 + 2 * 0xb640: NOSTALGIC NEG's table */
#define TABLE_COUNT 0x01c087a0ul              /* 4 */
#define CURVE9 (0x01bc8ce8ul + 76u * 9u)      /* tone record 9: index 14's curve */
#define BUF_PLAIN 0x04ba5e08ul
#define BUF_TONED 0x04ba5e28ul
#define TRANSLATOR_6A3 (0x01bb1a30ul + 8u * 0x6a3u)
#define STOCK_FILM_LIST 0x01759c70ul          /* the card's rows repoint it (film_rows.py) */
#define MENU_CURSOR 0x023aa718ul              /* u64 node, u32 row at +0xc */
#define TEXT_SLOT(id) ((volatile uint16_t *)(0x00bc35f8ul + ((id) - 0x141du) * 0x42ul))

enum {
    TABLE_BYTES = 0xb640, CURVE_BYTES = 3 * 76, RWX = 7, LUT_ROWS = 8, NAME_CHARS = 27, ICON_MEM = 24 * 2048,
    FILM_SETTING = 0x6a3, STORE_LUT1 = 27, NN_UI = 16, NN_INDEX = 12, LUT_INDEX = 14,
    MAGIC = 0x4d4c4658u /* "XFLM" */, VERSION = 1,
    STOCK_TABLE_SUM = 0x65797174u,            /* table 2, u32 sum: NOSTALGIC NEG on 4.31 and 4.32 */
};
static const uint16_t film_text[LUT_ROWS] = {0x1421, 0x1422, 0x1423, 0x1424, 0x1426, 0x1427, 0x1428, 0x1429};
static const uint64_t film_nodes[3] = {0x01831118ul, 0x0180a608ul, 0x017d0a88ul};   /* FILM SIM, Q, pop-up */
static const uint32_t opacity_q8[4] = {256, 192, 128, 64};                         /* LUT OPACITY 100..25% */

/* ---- index 14: neutral stages, curve 9, table type 2 (camera-proven words, x70view film_lut) ---------- */
X70_HOOK_CODE_WORD(0x0336c27cul, 0x0000af30u, 0x0001f2f8u);   /* tone selector kind 0, look 11 -> curve 9 */
X70_HOOK_CODE_WORD(0x0336c2d4ul, 0x0000af30u, 0x0001f310u);   /* kind 1 */
X70_HOOK_CODE_WORD(0x0336c32cul, 0x0000af30u, 0x0001f340u);   /* kind 2 */
X70_HOOK_CODE_WORD(0x0336c384ul, 0x0000af30u, 0x0001f328u);   /* kind 3 */
X70_HOOK_CODE_WORD(0x0336c3dcul, 0x0000af30u, 0x0001f358u);   /* kind 4 */
X70_HOOK_CODE_WORD(0x03364610ul, 0x0000b9b8u, 0x0000af33u);   /* chroma, index 14 -> zero key */
X70_HOOK_CODE_WORD(0x03366c08ul, 0x0000b9b8u, 0x0000bf03u);   /* luma (ctx+0x180 0), index 14 */
X70_HOOK_CODE_WORD(0x03366b18ul, 0x0000b9b8u, 0x0000bf2fu);   /* luma 0x3366ae0, index 14 */
X70_HOOK_CODE_WORD(0x03366b68ul, 0x0000b9b8u, 0x0000bf45u);   /* luma 0x3366b30, index 14 */
X70_HOOK_CODE_WORD(0x03366bb8ul, 0x0000b9b8u, 0x0000bf19u);   /* luma 0x3366b80, index 14 */
X70_HOOK_CODE_WORD(0x0378d780ul, 0x0001fddfu, 0x0001fdd6u);   /* 3D table type, index 14 -> type 2 */

static volatile uint32_t slot_active;         /* a LUT film is selected and table 2 holds it */
volatile uint32_t fm_film_routed;             /* jobs moved 12 -> 14 */

/* Image task: the job's processing index is copied here (src+0x158 -> dst+0x130). */
void fm_film_copy(uint64_t dst, uint64_t src)
{
    ((copy_fn)(uintptr_t)FM_FILM_COPY_FN)(dst, src);
    volatile uint32_t *index = (volatile uint32_t *)(uintptr_t)(dst + 0x130);
    if (slot_active && *index == NN_INDEX) {
        *index = LUT_INDEX;
        ++fm_film_routed;
    }
}
X70_HOOK_BL(FM_FILM_COPY_BL1, fm_film_copy);
X70_HOOK_BL(FM_FILM_COPY_BL2, fm_film_copy);
X70_HOOK_BL(FM_FILM_COPY_BL3, fm_film_copy);
X70_HOOK_BL(FM_FILM_COPY_BL4, fm_film_copy);

struct film {                                 /* tools/lut/film.py */
    uint32_t magic, version, sum, bytes;
    uint8_t curves[CURVE_BYTES], pad[12];     /* records 27, 28, 29: the log encoding */
    uint8_t table[TABLE_BYTES];
};
_Static_assert(sizeof(struct film) == 256 + TABLE_BYTES, "FILM file layout");

/* fm_film_mem: [0] stock table 2, [1] the loaded file, [2] FILM0 (the base for opacity). The emulator
 * sets it (no heap there). fm_film_status: FILM_* below, for the trace and the emulator. */
struct film *fm_film_mem;
enum { FILM_OFF, FILM_ON, FILM_NO_FILE, FILM_BAD_FILE, FILM_NO_MEMORY, FILM_NOT_STOCK, FILM_MAPPER, FILM_NO_BUFFERS };
volatile uint32_t fm_film_status, fm_film_count;
static bool ready, refused, packed, base_ok, curve_ok, names_ok;
static uint8_t present[LUT_ROWS];             /* row k -> FILM<present[k]>.BIN */
static uint8_t opacity[LUT_ROWS];             /* per FILM file: LUT OPACITY value 0..3 */
static bool opacity_dirty;
static int shown_row = -2;                    /* the row table 2 holds (-1 NOSTALGIC NEG's own, -2 not yet) */
static char names[LUT_ROWS][NAME_CHARS + 1];
static char letters[LUT_ROWS];                /* each row's icon letter (filmicon.c) */
static int icons;                             /* 0 not built yet, 1 built, -1 a template did not check out */
static bool icon_fields_on;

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

static bool valid(const struct film *f, unsigned bytes)
{
    return bytes == sizeof *f && f->magic == MAGIC && f->version == VERSION && f->bytes == TABLE_BYTES &&
           sum32(f->curves, sizeof *f - 16) == f->sum &&
           f->curves[0] == 27 && f->curves[76] == 28 && f->curves[152] == 29;
}

static unsigned read_film(unsigned n, struct film *f, unsigned cap)
{
    char name[] = "LUTS\\FILM0.BIN";
    name[9] = (char)('0' + n);
    return read_file(name, f, cap);
}

/* ---- the rows: trimmed to the FILM files on the card ------------------------------------------------
 * At setup each list's stock rows after the 8 LUT rows (the tail, with the end row) are saved; set_rows
 * moves the tail up to just after the first n LUT rows, which stay as the card has them (row k: code 27 + k,
 * text slot film_text[k]). Rows {i32 key, u32, u64} end with key 0x7ffffffe; records are 0x60 bytes. */
enum { TAIL_MAX = 16, END_KEY = 0x7ffffffe };
static struct row_save {
    uint32_t first, tail, ok;
    int32_t rows[TAIL_MAX][4];
    uint32_t recs[TAIL_MAX][24];
} saves[3];

static int save_rows(uint64_t node, struct row_save *sv)
{
    const volatile int32_t *rows = *(const volatile int32_t *const *)(uintptr_t)(node + 0x20);
    const volatile uint32_t *recs = *(const volatile uint32_t *const *)(uintptr_t)(node + 0x28);
    uint32_t total = 0, first = ~0u;
    while (total < 64 && rows[4 * total] != END_KEY) {
        if (first == ~0u && rows[4 * total] == STORE_LUT1)
            first = total;
        ++total;
    }
    if (total >= 64 || first == ~0u || first + LUT_ROWS > total)
        return -1;
    for (uint32_t k = 0; k < LUT_ROWS; ++k)
        if (rows[4 * (first + k)] != (int32_t)(STORE_LUT1 + k))
            return -2;
    uint32_t tail = total - first - LUT_ROWS + 1;             /* with the end row and record */
    if (tail > TAIL_MAX)
        return -3;
    for (uint32_t r = 0; r < tail; ++r) {
        for (uint32_t w = 0; w < 4; ++w)
            sv->rows[r][w] = rows[4 * (first + LUT_ROWS + r) + w];
        for (uint32_t w = 0; w < 24; ++w)
            sv->recs[r][w] = recs[24 * (first + LUT_ROWS + r) + w];
    }
    sv->first = first, sv->tail = tail, sv->ok = 1;
    return 0;
}

static void set_rows(uint64_t node, const struct row_save *sv, uint32_t n)
{
    if (!sv->ok)
        return;
    volatile int32_t *rows = *(volatile int32_t *const *)(uintptr_t)(node + 0x20);
    volatile uint32_t *recs = *(volatile uint32_t *const *)(uintptr_t)(node + 0x28);
    uint32_t total = sv->first + LUT_ROWS + sv->tail;
    if (!map((uintptr_t)rows, 16 * total) || !map((uintptr_t)recs, 0x60 * total))
        return;
    if (n >= LUT_ROWS)
        return;
    uint32_t at = sv->first + n;
    for (uint32_t r = 0; r < sv->tail; ++r, ++at) {
        for (uint32_t w = 0; w < 4; ++w)
            rows[4 * at + w] = sv->rows[r][w];
        for (uint32_t w = 0; w < 24; ++w)
            recs[24 * at + w] = sv->recs[r][w];
    }
    fm_scratch_cache((const volatile void *)rows, 16 * total, 1);
    fm_scratch_cache((const volatile void *)recs, 0x60 * total, 1);
}

/* Row k's caption: FILM0 is "REC.709", FILM n the LUT n row's name (from LUT<n>.BIN), else "LUT n". */
static void make_names(void)
{
    for (uint32_t k = 0; k < LUT_ROWS; ++k) {
        char *o = names[k];
        unsigned i = 0, n = present[k];
        const char *v = n ? fm_lut_name(n) : "REC.709";
        letters[k] = (char)('0' + n);                 /* untitled: the slot's digit */
        if (!v || !v[0]) {
            o[i++] = 'L', o[i++] = 'U', o[i++] = 'T', o[i++] = ' ', o[i++] = (char)('0' + n);
        } else {
            for (; v[i] && i < NAME_CHARS; ++i)
                o[i] = v[i] >= 'a' && v[i] <= 'z' ? (char)(v[i] - 32) : v[i];
            for (unsigned j = 0; j < i; ++j)              /* the name's first letter or digit */
                if ((o[j] >= 'A' && o[j] <= 'Z') || (o[j] >= '0' && o[j] <= '9')) {
                    letters[k] = o[j];
                    break;
                }
        }
        o[i] = 0;
    }
    names_ok = true;
}

/* The XMOD stock-menu pages hand the same slots out while they show (menu.c): put the names back whenever
 * the cursor is not on one of them (the card tables 0x199d100..0x199df00, the arena's picker leaves). */
static void keep_names(void)
{
    uint64_t node = *(const volatile uint64_t *)MENU_CURSOR;
    if ((node >= 0x0199d100ul && node < 0x0199df00ul) || (node >= 0x00400000ul && node < 0x004bc000ul))
        return;
    for (uint32_t k = 0; k < fm_film_count; ++k) {
        volatile uint16_t *slot = TEXT_SLOT(film_text[k]);
        unsigned i = 0;
        bool same = true;
        for (; names[k][i]; ++i)
            same &= slot[i] == (uint8_t)names[k][i];
        if (same && slot[i] == 0)
            continue;
        for (i = 0; names[k][i]; ++i)
            slot[i] = (uint8_t)names[k][i];
        slot[i] = 0;
    }
}

/* LUTS\OPACITY.TXT: one percentage per FILM file (FILM0..7), "100" when missing. */
static void load_opacity(void)
{
    char t[64];
    unsigned got = read_file("LUTS\\OPACITY.TXT", t, sizeof t - 1), k = 0, v = 0, digits = 0;
    for (unsigned i = 0; i <= got && k < LUT_ROWS; ++i) {
        char c = i < got ? t[i] : '\n';
        if (c >= '0' && c <= '9') {
            v = v * 10 + (unsigned)(c - '0'), ++digits;
        } else if (digits) {
            opacity[k++] = v >= 100 ? 0 : v >= 75 ? 1 : v >= 50 ? 2 : 3;
            v = 0, digits = 0;
        }
    }
}

static void save_opacity(void)
{
    static const char *const pct[4] = {"100", "75", "50", "25"};
    char t[64];
    unsigned n = 0;
    for (unsigned k = 0; k < LUT_ROWS; ++k) {
        for (const char *p = pct[opacity[k] & 3]; *p; ++p)
            t[n++] = *p;
        t[n++] = '\r', t[n++] = '\n';
    }
    write_file("LUTS\\OPACITY.TXT", t, n);
    opacity_dirty = false;
}

/* Once, when the card is quiet: the stock check, memory, the files, the rows, the names, the opacities. */
static bool setup(void)
{
    if (ready)
        return true;
    if (refused || fm_card_busy())
        return false;
    if (*(const volatile uint64_t *)TRANSLATOR_6A3 == STOCK_FILM_LIST ||       /* a card without the rows */
        *(const volatile uint32_t *)TABLE_COUNT != 4 || *(const volatile uint32_t *)CURVE9 != 9 ||
        sum32((const volatile void *)TABLE2, TABLE_BYTES) != STOCK_TABLE_SUM) {
        refused = true;
        fm_film_status = FILM_NOT_STOCK;
        return false;
    }
    if (!fm_film_mem && fm_xc_live)
        fm_film_mem = MALLOC(3 * sizeof(struct film) + ICON_MEM);
    if (!fm_film_mem) {
        refused = true;
        fm_film_status = FILM_NO_MEMORY;
        return false;
    }
    const volatile uint32_t *t = (const volatile uint32_t *)TABLE2;
    for (unsigned i = 0; i < TABLE_BYTES / 4; ++i)
        ((uint32_t *)fm_film_mem[0].table)[i] = t[i];
    uint32_t n = 0;
    if (fm_xc_live) {
        for (unsigned f = 0; f < LUT_ROWS; ++f)                    /* a file counts when it starts right */
            if (read_film(f, &fm_film_mem[1], 16) == 16 && fm_film_mem[1].magic == MAGIC)
                present[n++] = (uint8_t)f;
        base_ok = valid(&fm_film_mem[2], read_film(0, &fm_film_mem[2], sizeof(struct film)));
        load_opacity();
        fm_lut_names_load(1);
    } else {
        for (; n < LUT_ROWS; ++n)                                  /* emulator: all eight, no card */
            present[n] = (uint8_t)n;
    }
    fm_film_count = n;
    for (unsigned k = 0; k < 3; ++k)
        if (save_rows(film_nodes[k], &saves[k]) == 0)
            set_rows(film_nodes[k], &saves[k], n);
    make_names();
    ready = true;
    return true;
}

/* ---- the rows' icons (filmicon.c) -------------------------------------------------------------------
 * The card gives every icon field of a LUT row the row's name (its text slot). Once filmicon.c's words are
 * all in place the fields take the row's own icons; if the words are ever lost they go back to the names.
 * Fields: FILM SIMULATION +0x08 caption, +0x20 / +0x30 list icons; Q +0x20 tile; pop-up +0x20 / +0x30. */
static const struct { uint8_t node, at, size; } icon_field[] = {
    {0, 0x08, 0}, {0, 0x20, 1}, {0, 0x30, 1}, {1, 0x20, 2}, {2, 0x20, 1}, {2, 0x30, 1},
};

static void set_icon_fields(bool on)
{
    for (unsigned f = 0; f < sizeof icon_field / sizeof icon_field[0]; ++f) {
        const struct row_save *sv = &saves[icon_field[f].node];
        if (!sv->ok)
            continue;
        uintptr_t recs = *(const volatile uint64_t *)(uintptr_t)(film_nodes[icon_field[f].node] + 0x28);
        for (uint32_t k = 0; k < fm_film_count; ++k) {
            volatile uint64_t *w = (volatile uint64_t *)(recs + 0x60 * (sv->first + k) + icon_field[f].at);
            uint64_t text = film_text[k], icon = fm_film_icon_id(k, icon_field[f].size);
            if (*w != (on ? text : icon) || !map((uintptr_t)w, 8))
                continue;                     /* not a field we gave the row */
            *w = on ? icon : text;
            fm_scratch_cache((const volatile void *)w, 8, 1);
        }
    }
    icon_fields_on = on;
}

/* Each poll: the icons once, then every word checked (and rewritten after a reload) and the fields moved. */
void fm_lutfilm_icons(void)
{
    if (!ready || icons < 0)
        return;
    if (!icons)
        icons = fm_film_icons_build(letters, (unsigned char *)&fm_film_mem[3]) ? 1 : -1;
    bool on = icons > 0 && fm_film_icons_write(1);
    if (on != icon_fields_on)
        set_icon_fields(on);
}

/* table := base + opacity * (LUT - base), node by node (12-bit values, q8 weight). */
static void blend(struct film *f, uint32_t q8)
{
    uint16_t *t = (uint16_t *)f->table;
    const uint16_t *b = (const uint16_t *)fm_film_mem[2].table;
    for (uint32_t i = 0; i < TABLE_BYTES / 2; ++i)
        t[i] = (uint16_t)((b[i] * (256u - q8) + t[i] * q8 + 128u) >> 8);
}

/* The still buffers are prepared by the camera after boot: until both exist, try again on later polls. */
static void repack(const uint8_t *table)
{
    uint64_t plain = *(const volatile uint64_t *)BUF_PLAIN, toned = *(const volatile uint64_t *)BUF_TONED;
    if (!plain || !toned) {
        fm_film_status = FILM_NO_BUFFERS;
        return;
    }
    PACK(table, (void *)plain);
    fm_scratch_cache((const volatile void *)plain, TABLE_BYTES, 1);
    PACK(table, (void *)toned);
    fm_scratch_cache((const volatile void *)toned, TABLE_BYTES, 1);
    packed = true;
    fm_film_status = slot_active ? FILM_ON : FILM_OFF;
}

/* Row k's LUT into table 2 (k < 0: NOSTALGIC NEG's own table), then the still buffers. Also the emulator's
 * entry point (fm_film_mem[1] holds the file there). */
void fm_lutfilm_show(int k)
{
    if (!setup())
        return;
    struct film *f = &fm_film_mem[1];
    bool lut = false;
    uint32_t why = FILM_OFF;
    if (k >= 0 && (uint32_t)k < fm_film_count) {
        unsigned n = fm_xc_live ? read_film(present[k], f, sizeof *f) : sizeof *f;
        lut = valid(f, n);
        why = n ? FILM_BAD_FILE : FILM_NO_FILE;
    }
    if (!map(TABLE2, TABLE_BYTES) || !map(CURVE9, 76)) {
        fm_film_status = FILM_MAPPER;
        return;
    }
    slot_active = 0;                          /* no job routed to 14 while table 2 changes */
    if (lut) {
        if (!curve_ok) {                      /* curve 9 := the files' log encoding (record 27, id kept) */
            put(CURVE9 + 4, f->curves + 4, 72);
            curve_ok = true;
        }
        uint32_t q8 = opacity_q8[opacity[present[k]] & 3];
        if (base_ok && q8 < 256 && present[k] != 0)
            blend(f, q8);
        put(TABLE2, f->table, TABLE_BYTES);
        slot_active = 1;
    } else {
        put(TABLE2, fm_film_mem[0].table, TABLE_BYTES);
    }
    shown_row = lut ? k : -1;
    packed = false;
    repack(lut ? f->table : fm_film_mem[0].table);
    if (!lut && k >= 0 && fm_film_status == FILM_OFF)
        fm_film_status = why;
    fm_trace(FM_EV_LUTFILM, (uint32_t)(k + 1), fm_film_status);
}

/* The LUT row the stored film is, or -1. */
static int stored_row(void)
{
    uint32_t code = (uint32_t)GET_SETTING(FILM_SETTING, 0);
    uint32_t rows = ready ? fm_film_count : LUT_ROWS;
    return code >= STORE_LUT1 && code < STORE_LUT1 + rows ? (int)(code - STORE_LUT1) : -1;
}

/* menu_hooks.S: ui_property_current_option(0x6a3). Stock derives the row from the internal code, which
 * the LUT rows share with NOSTALGIC NEG (UI 16): answer the stored LUT row instead. */
int fm_current_option_stock(unsigned id);
int fm_film_current_key(unsigned id)
{
    int key = fm_current_option_stock(id);
    if (key == NN_UI) {
        int k = stored_row();
        if (k >= 0)
            return STORE_LUT1 + k;
    }
    return key;
}

void fm_lutfilm_poll(void)
{
    if (!fm_xc_live || !setup())
        return;
    keep_names();
    fm_lutfilm_icons();
    int k = stored_row();
    uint32_t v = fm_item_value(FM_ITEM_LUTFILM);
    if (k != shown_row) {
        if (fm_card_busy())                   /* a still is being saved: switch afterwards */
            return;
        if (k >= 0)
            fm_item_show(FM_ITEM_LUTFILM, opacity[present[k]]);   /* LUT OPACITY shows this film's */
        fm_lutfilm_show(k);
    } else if (k >= 0 && v != opacity[present[k]] && v < 4) {   /* LUT OPACITY changed for this film */
        if (fm_card_busy())
            return;
        opacity[present[k]] = (uint8_t)v;
        opacity_dirty = true;
        fm_lutfilm_show(k);
    }
    if (opacity_dirty && !fm_card_busy())
        save_opacity();
    if (!packed && !fm_card_busy())           /* buffers that were not ready yet, never during a still */
        repack(shown_row >= 0 ? fm_film_mem[1].table : fm_film_mem[0].table);
}
