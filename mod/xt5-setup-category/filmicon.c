/* LUT FILMS icons: each LUT film's rows get a film-frame icon with its first letter (lutfilm.c), instead of
 * its name squeezed into the icon box.
 *
 * Every stock icon (id 0xff000000 + n, n <= 0x111a) is a GVFF vector resource, read through four getters in
 * section 6 (0x5255374 width, 0x52553c4 height, 0x5255414 kind, 0x5255464 data) from the table 0x58c930
 * (16-byte rows {u16 w, h; u32 kind; u64 GVFF}); id 0x111a is a runtime icon of the camera's own. Ten places
 * in section 6 ask "is this an icon id" with the same bound (mov xN, #0x111a), and only then call the
 * getters (none keeps a per-id array). So:
 *   - 24 new ids, 0x111b + 3 * row + size (size 0 FILM SIMULATION's 150x42 caption, 1 the 36x36 list icon,
 *     2 the Q menu's 80x48 tile), answered by four gates in front of the getters (a branch at each entry);
 *   - the ten bounds raised to 0x1132;
 *   - each icon built in RAM from the stock ETERNA icon of that size (FNV-checked), with its "E" contour
 *     swapped for the row's letter: Source Sans 3 Bold outlines (tools/film_icons.py, which builds the same
 *     bytes for the emulator). The plate, sprocket holes, paints and the camera's renderer stay stock.
 * All 14 words are section 6 (loaded from the camera's flash, not on the card), the same on 4.31 and 4.32,
 * and written at run time only when each still holds its stock value or ours (og_label.c's contract): one
 * foreign word and nothing is written. lutfilm.c moves the rows' icon fields to these ids only once every
 * word is in place, and back to the names (their text slots) if the words are ever lost. */
#include <stdbool.h>
#include <stdint.h>
#include "fm_target.h"
#include "x70mod.h"
#include "film_icons.generated.h"

#define ICON_TABLE 0x0058c930ul
#define MAPPER ((int (*)(uintptr_t, uint64_t, unsigned))(uintptr_t)FM_MAPPER_ADDR)
#define DCACHE ((void (*)(void))(uintptr_t)FM_DCACHE_CLEAN_ADDR)
#define ICACHE ((void (*)(void))(uintptr_t)FM_ICACHE_SYNC_ADDR)

enum {
    SIZES = 3, ROWS = 8, ICONS = SIZES * ROWS, FIRST_ID = 0x111b, BOUND = 0x111a, NEW_BOUND = BOUND + ICONS,
    HEAD = 0x100, PATH_WORDS = 13, CAP = 1000, ICON_ROOM = 2048, RWX = 7,
    GETTERS = 4, BOUNDS = 10, WORDS = GETTERS + BOUNDS,
};
_Static_assert(FIRST_ID + ICONS - 1 == NEW_BOUND, "ids");

/* The gates (below) read these: {w, h, kind, GVFF} like a table row. */
struct icon_desc { uint16_t w, h; uint32_t kind; uint64_t data; };
struct icon_desc fm_icon_desc[ICONS];

static const uint32_t getter[GETTERS] = {0x05255374u, 0x052553c4u, 0x05255414u, 0x05255464u};
#define GETTER_STOCK 0x929fffe1u                      /* mov x1, #-0x10000: the getters' first instruction */
static const uint32_t bound_at[BOUNDS] = {0x04e70214u, 0x04e72090u, 0x04e723ecu, 0x04e7264cu, 0x04e72d38u,
                                          0x0525013cu, 0x05250210u, 0x0525512cu, 0x052555bcu, 0x052556c4u};
static const uint32_t bound_stock[BOUNDS] = {0xd2822341u, 0xd2822340u, 0xd2822341u, 0xd2822341u, 0xd2822341u,
                                             0xd2822343u, 0xd2822341u, 0xd2822342u, 0xd2822341u, 0xd2822341u};

/* Getter k: our ids answer from fm_icon_desc, every other id runs the stock getter (its first instruction
 * here, then a branch back to its second). x16/x17 are free at a call boundary. */
#define GATE(k, load, at)                                                                                  \
    __asm__(".text\n.balign 4\n.global fm_icon_gate" #k "\nfm_icon_gate" #k ":\n"                          \
            "    mov x16, #0x111b\n    movk x16, #0xff00, lsl #16\n    sub x17, x0, x16\n"                     \
            "    cmp x17, #24\n    b.hs 1f\n"                                                              \
            "    adrp x16, fm_icon_desc\n    add x16, x16, :lo12:fm_icon_desc\n    add x16, x16, x17, lsl #4\n" \
            "    " load "\n    ret\n"                                                                      \
            "1:  mov x1, #-0x10000\n    movz x16, #((" #at " + 4) & 0xffff)\n"                               \
            "    movk x16, #((" #at " + 4) >> 16), lsl #16\n    br x16\n")
GATE(0, "ldrh w0, [x16]", 0x05255374);
GATE(1, "ldrh w0, [x16, #2]", 0x052553c4);
GATE(2, "ldr w0, [x16, #4]", 0x05255414);
GATE(3, "ldr x0, [x16, #8]", 0x05255464);
void fm_icon_gate0(void), fm_icon_gate1(void), fm_icon_gate2(void), fm_icon_gate3(void);
static void (*const gate[GETTERS])(void) = {fm_icon_gate0, fm_icon_gate1, fm_icon_gate2, fm_icon_gate3};

volatile uint32_t fm_icon_applied, fm_icon_fault_site, fm_icon_fault_word, fm_icon_bytes[ICONS];
static uint32_t want[WORDS], stock[WORDS], site[WORDS];
static bool built;

static uint32_t fnv(const unsigned char *p, uint32_t n)
{
    uint32_t h = 0x811c9dc5u;
    while (n--)
        h = (h ^ *p++) * 0x01000193u;
    return h;
}

static uint32_t q2f(int64_t q) /* Q16 -> float bits, nearest (og_label.c) */
{
    uint32_t sign = 0;
    if (q < 0)
        sign = 0x80000000u, q = -q;
    if (!q)
        return 0;
    int top = 63 - __builtin_clzll((uint64_t)q);
    int sh = top - 23;
    uint64_t m = sh > 0 ? ((uint64_t)q + (1ull << (sh - 1))) >> sh : (uint64_t)q << -sh;
    if (m >> 24)
        m >>= 1, ++top;
    return sign | (uint32_t)(top - 16 + 127) << 23 | ((uint32_t)m & 0x7fffffu);
}

static uint32_t coords_of(unsigned char seg)
{
    return seg == 12 ? 6u : (seg == 2 || seg == 4) ? 2u : 0u; /* CUBIC, MOVE / LINE, CLOSE */
}

static const unsigned char *template_of(const struct film_template *t)
{
    const volatile uint32_t *row = (const volatile uint32_t *)(ICON_TABLE + t->icon * 16u);
    uintptr_t at = row[2];
    if (row[3] || at < 0x580000ul || at >= 0xc80000ul || fnv((const unsigned char *)at, t->bytes) != t->hash)
        return 0;
    return (const unsigned char *)at;
}

/* Template t with its letter contour replaced by glyph ch, into out (ICON_ROOM bytes). 0 if it does not fit.
 * tools/film_icons.py build() is the same, byte for byte. */
static uint32_t build(unsigned char *out, const unsigned char *g, const struct film_template *t, char ch)
{
    unsigned gi = 0;
    while (FILM_GLYPH_CHARS[gi] && FILM_GLYPH_CHARS[gi] != ch)
        ++gi;
    if (!FILM_GLYPH_CHARS[gi])
        return 0;
    const struct film_glyph *gl = &film_glyphs[gi];
    const uint32_t *rec = (const uint32_t *)(const void *)(g + HEAD);
    uint32_t n = rec[11];
    const unsigned char *segs = g + HEAD + PATH_WORDS * 4;
    const uint32_t *coords = (const uint32_t *)(const void *)(segs + n + (4 - n % 4));
    /* the letter contour: segments [l0, l1), coordinates [c0, c1) */
    uint32_t l0 = n, l1 = n, c0 = 0, c1 = 0, ci = 0;
    int contour = -1;
    for (uint32_t i = 0; i < n; ++i) {
        if (segs[i] == 2) {
            ++contour;
            if (contour == (int)t->letter)
                l0 = i, c0 = ci;
            else if (contour == (int)t->letter + 1)
                l1 = i, c1 = ci;
        }
        ci += coords_of(segs[i]);
    }
    if (l1 == n)
        c1 = ci;
    if (l0 == n)
        return 0;
    uint32_t nseg = n - (l1 - l0) + gl->nseg, ncoord = ci - (c1 - c0) + gl->nxy;
    uint32_t pad = 4 - nseg % 4, size = HEAD + PATH_WORDS * 4 + nseg + pad + ncoord * 4;
    if (size > ICON_ROOM)
        return 0;
    for (uint32_t i = 0; i < HEAD + PATH_WORDS * 4; ++i)
        out[i] = g[i];
    uint32_t *orec = (uint32_t *)(void *)(out + HEAD);
    orec[11] = nseg;
    orec[12] = ncoord * 4;
    unsigned char *os = out + HEAD + PATH_WORDS * 4;
    uint32_t *oc = (uint32_t *)(void *)(os + nseg + pad);
    uint32_t s = 0, c = 0;
    for (uint32_t i = 0; i < n; ++i)
        if (i < l0 || i >= l1)
            os[s++] = segs[i];
    for (uint32_t i = 0; i < gl->nseg; ++i)
        os[s++] = film_glyph_seg[gl->seg + i];
    for (uint32_t i = 0; i < pad; ++i)
        os[s + i] = 0;
    for (uint32_t i = 0; i < ci; ++i)
        if (i < c0 || i >= c1)
            oc[c++] = coords[i];
    int64_t sy = t->cap / CAP, sx = sy, width = gl->width;     /* Q16 per glyph unit */
    if (width * sx > t->room)
        sx = t->room / width;
    int64_t left = t->cx - (width * sx) / 2;
    for (uint32_t i = 0; i < gl->nxy; i += 2) {
        oc[c++] = q2f(left + film_glyph_xy[gl->xy + i] * sx);
        oc[c++] = q2f(t->base + film_glyph_xy[gl->xy + i + 1] * sy);
    }
    return size;
}

/* The icons for letters[0..ROWS) into mem (ICONS * ICON_ROOM bytes). Rows without a letter keep the
 * stock ETERNA icon. 1 when every template checked out. */
int fm_film_icons_build(const char *letters, unsigned char *mem)
{
    for (unsigned z = 0; z < SIZES; ++z) {
        const struct film_template *t = &film_templates[z];
        const unsigned char *g = template_of(t);
        if (!g)
            return 0;
        const volatile struct icon_desc *row = (const volatile struct icon_desc *)(ICON_TABLE + t->icon * 16u);
        for (unsigned k = 0; k < ROWS; ++k) {
            unsigned i = SIZES * k + z;
            unsigned char *out = mem + ICON_ROOM * i;
            uint32_t bytes = letters[k] ? build(out, g, t, letters[k]) : 0;
            fm_icon_bytes[i] = bytes;
            fm_icon_desc[i].w = row->w, fm_icon_desc[i].h = row->h, fm_icon_desc[i].kind = row->kind;
            fm_icon_desc[i].data = bytes ? (uint64_t)(uintptr_t)out : (uint64_t)(uintptr_t)g;
        }
    }
    for (unsigned k = 0; k < GETTERS; ++k) {
        long long off = ((long long)(uintptr_t)gate[k] - (long long)getter[k]) >> 2;
        if (off < -(1 << 25) || off >= (1 << 25))
            return 0;
        site[k] = getter[k], stock[k] = GETTER_STOCK, want[k] = 0x14000000u | ((uint32_t)off & 0x03ffffffu);
    }
    for (unsigned k = 0; k < BOUNDS; ++k)
        site[GETTERS + k] = bound_at[k], stock[GETTERS + k] = bound_stock[k],
        want[GETTERS + k] = (bound_stock[k] & ~(0xffffu << 5)) | (uint32_t)NEW_BOUND << 5;
    built = true;
    return 1;
}

/* Every word ours (on) or stock (off). Refuses, writing nothing, when any word is neither (section 6 not
 * loaded yet reads as foreign too). Returns 1 when every word holds its target. */
int fm_film_icons_write(int on)
{
    if (!built)
        return 0;
    for (unsigned k = 0; k < WORDS; ++k) {
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)site[k];
        if (now != stock[k] && now != want[k]) {
            fm_icon_fault_site = site[k], fm_icon_fault_word = now;
            fm_icon_applied = 0;
            return 0;
        }
    }
    fm_icon_fault_site = fm_icon_fault_word = 0;
    unsigned todo = 0;
    for (unsigned k = 0; k < WORDS; ++k)
        todo += *(const volatile uint32_t *)(uintptr_t)site[k] != (on ? want[k] : stock[k]);
    if (todo) {
        for (unsigned k = 0; k < WORDS; ++k)
            if (MAPPER(site[k] & ~0xfffu, 0x1000, RWX))
                return 0;
        /* Bounds before the gates when turning on (an id past the old bound reaches no getter until both
         * hold), gates before the bounds when turning off. */
        for (unsigned pass = 0; pass < 2; ++pass)
            for (unsigned k = 0; k < WORDS; ++k) {
                bool gate_word = k < GETTERS;
                if (gate_word == (on ? pass == 1 : pass == 0)) {
                    volatile uint32_t *w = (volatile uint32_t *)(uintptr_t)site[k];
                    *w = on ? want[k] : stock[k];
                }
            }
        DCACHE();
        ICACHE();
    }
    unsigned ok = 0;
    for (unsigned k = 0; k < WORDS; ++k)
        ok += *(const volatile uint32_t *)(uintptr_t)site[k] == (on ? want[k] : stock[k]);
    fm_icon_applied = on && ok == WORDS;
    return ok == WORDS;
}

/* The icon id of row k (0..7) in size z: 0 caption, 1 list, 2 Q tile. */
uint64_t fm_film_icon_id(unsigned k, unsigned z)
{
    return 0xff000000ull + FIRST_ID + SIZES * k + z;
}
