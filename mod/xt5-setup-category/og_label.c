/* OPEN GATE label: the MOVIE shooting screen reads "[4K]3:2" and drops "CROP 1.23x".
 *
 * Ported from x70view/FujiMod `decomp/mods/xt5-431-payload-runtime/modules/open_gate/` (option
 * `open_gate_label=3x2`, his default; his camera is an X-T5 on this same 4.31). Two independent halves:
 *
 * 1. THE CROP TEXT. The LCD and EVF shooting panels (0x5186440 / 0x51898e8) ask 0x4ebb834 for a crop
 *    index (call sites 0x51864bc / 0x5189960, kept at [sp,#0x14c] / [sp,#0x134], read once) and only
 *    when it is nonzero call the crop drawers 0x510c17c / 0x510c474, which draw ICO_CROP plus one of
 *    ICO_MOVIECROP_X110..X125. 0x4ebb834 answers 6 ("1.23x") when 0x4ec4518(8) holds (movie size 4K HQ
 *    16:9). Our BL returns 0 for that index, so the panel takes its own no-crop path. Every other size
 *    and every other index stays stock.
 *
 * 2. THE "[4K]3:2" ICON. Every stock icon (ICO_*, id 0xff000000 + n) is a GVFF vector resource; the
 *    getters 0x52553c4 / 0x5255414 / 0x5255464 read its row in the table 0x58c930 (16-byte rows
 *    {u16 w, h; u32 kind; u64 GVFF}, row n). A GVFF is a 0x100-byte head (header, three paints: red
 *    outline, black body, white back, and the white back path) plus one path record holding every glyph
 *    contour (OpenVG MOVE / LINE / CUBIC, absolute float coordinates, y up, stroke 0.75, non-zero fill).
 *    We build two icons in RAM out of stock contours and point their rows at them (one word each; the
 *    payload is below 4 GiB, so the row's high word stays 0):
 *      - ICO_4K_HQ_OL (0x20f, the shooting screen's 4K HQ, LCD and EVF): its plate (contours 3..14), and
 *        the "3" and "2" of the frame-rate icon "23.98" (0x222, contours 7 and 6) with its "." twice as
 *        the colon. Scaled to the stock H's height (1.013) and 0.70 wide so "3:2" spans HQ's x range
 *        (46.6..70.6) with 0.9 between glyphs; the dots sit at 20 % and 80 % of the glyph height.
 *      - the Q menu's 4K HQ 16:9 tile (0xac7): its top row (contours 0..14) and 0xac5's 3:2, moved by
 *        0xac5's own canvas offset (same font, same size: no scaling).
 *    The renderer, sprites, colours and every other icon stay stock; nothing outside our two buffers
 *    changes but the two row words. Each stock GVFF is FNV-hashed before anything is built.
 *
 * WHY THIS IS A RUNTIME TABLE AND NOT LOADER HOOKS. Both halves live at 0x51xxxxx / 0x4exxxxx (section 6)
 * and 0x58exxx, which the SD card's ffboot.bin does not carry (it is zero there; the camera loads it from
 * internal flash). So the stock words cannot be verified at build time -- but they can be at run time,
 * which is stricter anyway: every word must still hold its stock value before any write, and the label is
 * only ever applied from a menu interaction, long after section 6 is live. Same fail-closed contract as
 * og_words.c: one foreign word and nothing is written.
 *
 * The BL words are computed here, not linked: a BL reaches +-128 MB, our payload sits at 0x400000, and
 * the sites are at 0x5186xxx, so the offset is well inside range. */
#include <stdint.h>
#include <stdbool.h>
#include "x70mod.h"
#include "fm_target.h"
#include "og_label.h"
#include "og_words.h"   /* fm_og4k_on: the label rides on the capture patch */

#define OG_MAPPER ((og_mapper_fn)(uintptr_t)FM_MAPPER_ADDR)
#define OG_DCACHE ((og_cache_fn)(uintptr_t)FM_DCACHE_CLEAN_ADDR)
#define OG_ICACHE ((og_cache_fn)(uintptr_t)FM_ICACHE_SYNC_ADDR)

typedef int (*og_mapper_fn)(uintptr_t address, uint64_t size, unsigned flags);
typedef void (*og_cache_fn)(void);

enum { OG_PAGE = 0x1000, OG_RWX = 7 };

/* ---- the four sites ------------------------------------------------------------------------------- */
#define OG_LABEL_COUNT 5u

#define OG_CROP_LCD   0x051864bcu   /* bl 0x4ebb834 in the LCD shooting panel */
#define OG_CROP_LCD_W 0x97f4d4deu   /* his 4.31 word (section 6: not in ffboot.bin) */
#define OG_CROP_EVF   0x05189960u   /* bl 0x4ebb834 in the EVF shooting panel */
#define OG_CROP_EVF_W 0x97f4c7b5u
#define OG_ICON_SHOOT 0x0058ea28u   /* icon table row 0x20f + 8: the GVFF pointer */
#define OG_ICON_SHOOT_W 0x005dbf20u
#define OG_ICON_Q     0x005975a8u   /* icon table row 0xac7 + 8 */
#define OG_ICON_Q_W   0x0098ff98u
#define OG_ICON_62K   0x0058e9e8u   /* icon table row 0x20b + 8: ICO_62K_OL */
#define OG_ICON_62K_W 0x005dfa38u

/* The stock helpers the crop BL relies on (his 4.31 words; section 6, so checked live in setup). */
#define OG_CROP_INDEX 0x04ebb834u   /* () -> crop index 0..7 */
#define OG_MOVIE_IS   0x04ec4518u   /* (kind) -> 1 when the movie size is that kind; 8 = 4K HQ 16:9 */
static const struct { uint32_t at, word; } og_label_stock[] = {
    {OG_CROP_INDEX, 0xa9bf7bfdu},      /* stp x29, x30, [sp, #-0x10]! */
    {OG_CROP_INDEX + 8, 0x5280b1c0u},  /* mov w0, #0x58e */
    {OG_MOVIE_IS, 0xa9be7bfdu},        /* stp x29, x30, [sp, #-0x20]! */
    {OG_MOVIE_IS + 0x10, 0x5280c6a0u}, /* mov w0, #0x635 */
};
#define OG_CROP_4K_HQ 6u           /* ICO_MOVIECROP_X123 */
#define OG_KIND_4K_HQ 8u
#define OG_KIND_6K    10u          /* 0x4ec4518(10): the movie size setting is 6.2K */

volatile uint32_t fm_og_label_on = 1;   /* his open_gate_og default: on, so the label rides on open gate */
volatile uint32_t fm_og_label_applied;
volatile uint32_t fm_og_label_reinstalls;
volatile uint32_t fm_og_label_fault_site, fm_og_label_fault_word;
volatile uint32_t fm_og_label_calls, fm_og_label_hidden, fm_og_label_icon_bytes[3];

/* ---- 1. the crop text ------------------------------------------------------------------------------ */
static int movie_is_4k_hq(void)
{
    return ((int (*)(int))OG_MOVIE_IS)(OG_KIND_4K_HQ) == 1;
}

/* 6.2K, the other mode the crop getter answers index 6 for. Only while OPEN GATE 6K is on does its
 * container become 3:2, so only then is dropping "CROP 1.23x" honest. */
static int movie_is_6k(void)
{
    return fm_og6k_on && ((int (*)(int))OG_MOVIE_IS)(OG_KIND_6K) == 1;
}

__attribute__((used)) uint32_t open_gate_crop_index(void)
{
    uint32_t index = ((uint32_t (*)(void))OG_CROP_INDEX)();
    ++fm_og_label_calls;
    if (index != OG_CROP_4K_HQ || !(movie_is_4k_hq() || movie_is_6k()))
        return index;
    ++fm_og_label_hidden;
    return 0;                             /* the panel's no-crop path: no CROP, no 1.23x */
}

/* ---- 2. the "[4K]3:2" icon ------------------------------------------------------------------------- */
#define ICON_TABLE 0x0058c930u
#define GVFF_HEAD 0x100u     /* header + 3 paints + the back path: copied as is */
#define PATH_WORDS 13u       /* the glyph path record: [11] segment count, [12] coordinate bytes */
#define Q16(v) ((int)((v) * 65536.0 + ((v) < 0 ? -0.5 : 0.5)))

struct og_stock_icon { uint32_t icon, size, hash; };
static const struct og_stock_icon og_icons[] = {
    {0x20f, 0x640, 0x38533969u}, /* ICO_4K_HQ_OL at 0x5dbf20 */
    {0x222, 0x9bc, 0xa75ffc7bu}, /* the frame rate "23.98" (shooting screen, under the size) at 0x5a23f8 */
    {0xac5, 0xa34, 0x89e6f1cau}, /* Q tile 6.2K 3:2 at 0x992908 */
    {0xac7, 0x984, 0x4be8e89du}, /* Q tile 4K HQ 16:9 at 0x98ff98 */
    {0x20b, 0x73c, 0xf5576d08u}, /* ICO_62K_OL at 0x5dfa38 */
};

struct og_take { uint16_t icon; uint8_t from, to; int sx, sy, tx, ty; }; /* contours [from,to), x' = x*sx+tx */
#define ONE 0x10000
static const struct og_take og_shoot[] = {
    {0x20f, 3, 15, ONE, ONE, 0, 0},                                             /* plate, holes, 4, K */
    {0x222, 7, 8, Q16(0.70), Q16(1.0129651), Q16(32.3973633), Q16(16.3435764)}, /* 3 of "23.98" */
    {0x222, 0, 1, ONE, Q16(1.0129651), Q16(21.5945313), Q16(18.6935764)},       /* its ".": lower dot */
    {0x222, 0, 1, ONE, Q16(1.0129651), Q16(21.5945313), Q16(22.6037801)},       /* the same, upper dot */
    {0x222, 6, 7, Q16(0.70), Q16(1.0129651), Q16(57.0541992), Q16(16.3435764)}, /* 2 of "23.98" */
};
static const struct og_take og_q[] = {
    {0xac7, 0, 15, ONE, ONE, 0, 0},                 /* 4K plate and HQ */
    {0xac5, 0, 2, ONE, ONE, Q16(-3.0), Q16(3.0)},   /* 2, 3 (0xac5's bounds start at (3, -3)) */
    {0xac5, 16, 18, ONE, ONE, Q16(-3.0), Q16(3.0)}, /* : */
};

/* OPEN GATE 6K: ICO_62K_OL (0x20b) is "[6.2K]" -- brackets and four glyphs inside one plate, with no
 * spare block to swap the way "HQ" was on the 4K icon. So we keep the whole stock icon (contours 0..13,
 * in order, untouched) and draw "3:2" after it, the way his 4K icon draws "3:2" after "[4K]"'s plate:
 *   0x20b contours: 1 plate, 2..5 "[", 6 "6", 7 ".", 8 "2", 9 "K", 10..13 "]", 0 the hole of the 6.
 * Its glyphs are 9.2 tall (y 525.4..534.6) against 0x222's 11.6, so the appended "3" and "2" are scaled
 * 9.2/11.6 = 0.7931 and land in that same band, starting just past the plate's right edge (291.5) with the
 * same 0.9 gap his 4K label uses. The colon is 0x222's "." dot (contour 0) drawn twice. */
#define S6 Q16(0.79310345)
static const struct og_take og_q6k[] = {
    {0x20b, 0, 14, ONE, ONE, 0, 0},                              /* the stock [6.2K], in order */
    {0x222, 7, 8, S6, S6, Q16(276.9000), Q16(551.0172)},         /* 3 */
    {0x222, 0, 1, S6, S6, Q16(276.5328), Q16(552.8572)},         /* its ".": lower dot of the colon */
    {0x222, 0, 1, S6, S6, Q16(276.5328), Q16(555.9192)},         /* the same, upper dot */
    {0x222, 6, 7, S6, S6, Q16(303.4463), Q16(551.0172)},         /* 2 */
};

#define OG_SHOOT_BYTES 0x8d0u   /* built: 2252 B */
#define OG_Q_BYTES 0x8c0u       /* built: 2236 B */
#define OG_62K_BYTES 0xc30u     /* built: 3112 B ([6.2K] 1432 B of contours + the appended 3:2) */
static unsigned char og_icon_shoot[OG_SHOOT_BYTES] __attribute__((aligned(16)));
static unsigned char og_icon_q[OG_Q_BYTES] __attribute__((aligned(16)));
static unsigned char og_icon_62k[OG_62K_BYTES] __attribute__((aligned(16)));

static const unsigned char *gvff_of(uint32_t icon)
{
    return (const unsigned char *)*(const volatile uint64_t *)(uintptr_t)(ICON_TABLE + icon * 16u + 8u);
}

static uint32_t fnv(const unsigned char *p, uint32_t n)
{
    uint32_t h = 0x811c9dc5u;
    while (n--)
        h = (h ^ *p++) * 0x01000193u;
    return h;
}

static long f2q(uint32_t f) /* float bits -> Q16 */
{
    uint32_t e = (f >> 23) & 0xff;
    if (!e)
        return 0;
    long m = (long)((f & 0x7fffffu) | 0x800000u);
    int sh = (int)e - 134; /* value = m * 2^(e - 150); Q16 = m * 2^(e - 134) */
    long q = sh >= 0 ? m << sh : sh > -40 ? (m + (1l << (-sh - 1))) >> -sh : 0;
    return f >> 31 ? -q : q;
}

static uint32_t q2f(long q) /* Q16 -> float bits, nearest */
{
    uint32_t sign = 0;
    if (q < 0)
        sign = 0x80000000u, q = -q;
    if (!q)
        return 0;
    int top = 63 - __builtin_clzl((unsigned long)q);
    int sh = top - 23;
    unsigned long m = sh > 0 ? ((unsigned long)q + (1ul << (sh - 1))) >> sh : (unsigned long)q << -sh;
    if (m >> 24)
        m >>= 1, ++top;
    return sign | (uint32_t)(top - 16 + 127) << 23 | ((uint32_t)m & 0x7fffffu);
}

static uint32_t coords_of(unsigned char seg)
{
    return seg == 12 ? 6u : (seg == 2 || seg == 4) ? 2u : 0u; /* CUBIC, MOVE / LINE, CLOSE */
}

/* Contours [from, to) of t's glyph path, transformed: counts the segments and coordinates and, when
 * segs is set, writes them at segs[*nseg] / coords[*ncoord]. */
static void take(const struct og_take *t, unsigned char *segs, uint32_t *coords, uint32_t *nseg, uint32_t *ncoord)
{
    const unsigned char *g = gvff_of(t->icon);
    uint32_t n = ((const uint32_t *)(g + GVFF_HEAD))[11];
    const unsigned char *s = g + GVFF_HEAD + PATH_WORDS * 4;
    const uint32_t *c = (const uint32_t *)(s + n + (4 - n % 4));
    int contour = -1;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t k = coords_of(s[i]);
        if (s[i] == 2)
            ++contour;
        if (contour >= t->from && contour < t->to) {
            if (segs) {
                segs[*nseg] = s[i];
                for (uint32_t j = 0; j < k; ++j) {
                    uint32_t v = c[j];
                    if (t->sx != ONE || t->sy != ONE || t->tx || t->ty) {
                        int y = j & 1;
                        v = q2f(((f2q(v) * (y ? t->sy : t->sx)) >> 16) + (y ? t->ty : t->tx));
                    }
                    coords[*ncoord + j] = v;
                }
            }
            ++*nseg;
            *ncoord += k;
        }
        c += k;
    }
}

/* Builds the icon into out (room bytes): the first take's head and path record, then every take's
 * contours. Returns its size, 0 if it does not fit. */
static uint32_t build_icon(unsigned char *out, uint32_t room, const struct og_take *t, uint32_t count)
{
    uint32_t nseg = 0, ncoord = 0;
    for (uint32_t n = 0; n < count; ++n)
        take(&t[n], 0, 0, &nseg, &ncoord);
    uint32_t pad = 4 - nseg % 4, size = GVFF_HEAD + PATH_WORDS * 4 + nseg + pad + ncoord * 4;
    if (size > room)
        return 0;
    const unsigned char *g = gvff_of(t[0].icon);
    for (uint32_t i = 0; i < GVFF_HEAD + PATH_WORDS * 4; ++i)
        out[i] = g[i];
    uint32_t *rec = (uint32_t *)(void *)(out + GVFF_HEAD);
    rec[11] = nseg;
    rec[12] = ncoord * 4;
    unsigned char *s = out + GVFF_HEAD + PATH_WORDS * 4;
    for (uint32_t i = 0; i < pad; ++i)
        s[nseg + i] = 0;
    uint32_t *c = (uint32_t *)(void *)(s + nseg + pad);
    nseg = ncoord = 0;
    for (uint32_t n = 0; n < count; ++n)
        take(&t[n], s, c, &nseg, &ncoord);
    return size;
}

/* 0 when every stock icon reads as 4.31's and both icons were built. */
static int build_icons(void)
{
    for (uint32_t n = 0; n < sizeof og_icons / sizeof og_icons[0]; ++n) {
        const volatile uint32_t *row = (const volatile uint32_t *)(uintptr_t)(ICON_TABLE + og_icons[n].icon * 16u);
        unsigned long at = row[2];
        if (row[3] || at < 0x580000ul || at >= 0xc80000ul ||
            fnv((const unsigned char *)at, og_icons[n].size) != og_icons[n].hash)
            return -1;
    }
    fm_og_label_icon_bytes[0] =
        build_icon(og_icon_shoot, sizeof og_icon_shoot, og_shoot, sizeof og_shoot / sizeof og_shoot[0]);
    fm_og_label_icon_bytes[1] = build_icon(og_icon_q, sizeof og_icon_q, og_q, sizeof og_q / sizeof og_q[0]);
    fm_og_label_icon_bytes[2] =
        build_icon(og_icon_62k, sizeof og_icon_62k, og_q6k, sizeof og_q6k / sizeof og_q6k[0]);
    return fm_og_label_icon_bytes[0] && fm_og_label_icon_bytes[1] && fm_og_label_icon_bytes[2] ? 0 : -1;
}

/* ---- the word table -------------------------------------------------------------------------------- */
/* Two halves with different prerequisites, applied independently:
 *   BLs   (0,1): section 6 code. Needs the stock helper words live, so it can only be built once the
 *                camera has loaded section 6 -- i.e. from a menu interaction, never at boot.
 *   ICONS (2,3): the icon table and the stock GVFF resources are all in ffboot.bin, so this half needs
 *                nothing but the card image and can be built and written at the earliest opportunity.
 * That split matters: the shooting panel resolves the 4K HQ icon when it builds its sprites, so the icon
 * words have to be in place before the panel is built. Deferring them behind a section-6 check (as the
 * first version did) meant they only landed after the user had already opened MOVIE. */
enum { OG_LBL_BL, OG_LBL_PTR, OG_LBL_PTR6K };

static const struct { uint32_t addr, stock; uint8_t kind; } og_label[OG_LABEL_COUNT] = {
    {OG_CROP_LCD, OG_CROP_LCD_W, OG_LBL_BL},
    {OG_CROP_EVF, OG_CROP_EVF_W, OG_LBL_BL},
    {OG_ICON_SHOOT, OG_ICON_SHOOT_W, OG_LBL_PTR},
    {OG_ICON_Q, OG_ICON_Q_W, OG_LBL_PTR},
    {OG_ICON_62K, OG_ICON_62K_W, OG_LBL_PTR6K},   /* only while OPEN GATE 6K is on */
};

static uint32_t og_label_want[OG_LABEL_COUNT];
static uint8_t og_label_have[OG_LABEL_COUNT];   /* 1 = want[n] computed, so it may be written */
static uint8_t og_label_have_bl;                /* the two BLs are in the table */

/* bl <dest> at <site>, 0 if out of range. */
static uint32_t bl_word(uint32_t site, uintptr_t dest)
{
    long long off = (long long)dest - (long long)site;
    if (off & 3)
        return 0;
    long long n = off >> 2;
    if (n < -(1 << 25) || n >= (1 << 25))
        return 0;
    return 0x94000000u | ((uint32_t)n & 0x03ffffffu);
}

/* The icon half: compose both icons and point their rows at them. No section-6 dependency. */
static int og_label_build_icons(void)
{
    if (og_label_have[2])
        return 1;
    if ((uintptr_t)og_icon_shoot > 0xffffffffu || (uintptr_t)og_icon_q > 0xffffffffu ||
        (uintptr_t)og_icon_62k > 0xffffffffu)
        return 0;
    if (build_icons()) {
        fm_og_label_fault_site = ICON_TABLE;   /* a stock GVFF is not 4.31's: nothing built */
        fm_og_label_fault_word = 0;
        return 0;
    }
    og_label_want[2] = (uint32_t)(uintptr_t)og_icon_shoot;
    og_label_want[3] = (uint32_t)(uintptr_t)og_icon_q;
    og_label_want[4] = (uint32_t)(uintptr_t)og_icon_62k;
    og_label_have[2] = og_label_have[3] = og_label_have[4] = 1;
    return 1;
}

/* The BL half: check the stock helpers the crop hook calls, then encode both branches. */
static int og_label_build_bl(void)
{
    if (og_label_have_bl)
        return 1;
    for (uint32_t n = 0; n < sizeof og_label_stock / sizeof og_label_stock[0]; ++n) {
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_label_stock[n].at;
        if (now != og_label_stock[n].word) {
            fm_og_label_fault_site = og_label_stock[n].at;
            fm_og_label_fault_word = now;
            return 0;
        }
    }
    uint32_t site[2] = {OG_CROP_LCD, OG_CROP_EVF};
    uint32_t want[2];
    for (unsigned n = 0; n < 2; ++n) {
        want[n] = bl_word(site[n], (uintptr_t)&open_gate_crop_index);
        if (!want[n])
            return 0;
    }
    og_label_want[0] = want[0];
    og_label_want[1] = want[1];
    og_label_have[0] = og_label_have[1] = 1;
    og_label_have_bl = 1;
    return 1;
}

/* Write every word we know the value of (on) or its stock value (off). Fail-closed like og_apply(): a
 * word may hold its stock value or its patched one, never anything else, or nothing is written. Words we
 * have not built yet are skipped and reported as not applied, so poll() retries them. */
/* Should word n hold its patched value right now? The 6.2K icon only does while OPEN GATE 6K is on: its
 * container is 3:2 only then, so labelling it 3:2 otherwise would be a lie. */
static int og_label_wanted(unsigned n)
{
    return og_label[n].kind != OG_LBL_PTR6K || fm_og6k_on;
}

static int og_label_write(int on)
{
    uint32_t target[OG_LABEL_COUNT];
    unsigned n, known = 0;

    for (n = 0; n < OG_LABEL_COUNT; ++n) {
        if (!og_label_have[n])
            continue;
        ++known;
        target[n] = on && og_label_wanted(n) ? og_label_want[n] : og_label[n].stock;
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_label[n].addr;
        if (now != og_label[n].stock && now != og_label_want[n]) {
            fm_og_label_fault_site = og_label[n].addr;
            fm_og_label_fault_word = now;
            return 0;                     /* a foreign value: refuse the whole table */
        }
    }
    fm_og_label_fault_site = 0;
    fm_og_label_fault_word = 0;

    unsigned todo = 0, patched = 0;
    for (n = 0; n < OG_LABEL_COUNT; ++n) {
        if (!og_label_have[n])
            continue;
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_label[n].addr;
        if (now != target[n])
            ++todo;
        if (now == og_label_want[n] && og_label_wanted(n))
            ++patched;
    }
    if (!todo) {
        fm_og_label_applied = on ? patched : 0;
        return 1;
    }

    /* Map every distinct page RWX before the first write. */
    uintptr_t mapped[OG_LABEL_COUNT];
    unsigned nmapped = 0;
    for (n = 0; n < OG_LABEL_COUNT; ++n) {
        if (!og_label_have[n] || *(const volatile uint32_t *)(uintptr_t)og_label[n].addr == target[n])
            continue;
        uintptr_t page = (uintptr_t)og_label[n].addr & ~(uintptr_t)(OG_PAGE - 1);
        unsigned seen = 0;
        for (unsigned j = 0; j < nmapped; ++j)
            if (mapped[j] == page) {
                seen = 1;
                break;
            }
        if (seen)
            continue;
        if (OG_MAPPER(page, OG_PAGE, OG_RWX))
            return 0;
        mapped[nmapped++] = page;
    }

    for (n = 0; n < OG_LABEL_COUNT; ++n) {
        if (!og_label_have[n])
            continue;
        volatile uint32_t *site = (volatile uint32_t *)(uintptr_t)og_label[n].addr;
        if (*site != target[n])
            *site = target[n];
    }
    OG_DCACHE();                          /* two of the words are code */
    OG_ICACHE();

    unsigned ok = 0, done = 0;
    for (n = 0; n < OG_LABEL_COUNT; ++n) {
        if (!og_label_have[n])
            continue;
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_label[n].addr;
        if (now == target[n])
            ++ok;
        if (now == og_label_want[n] && og_label_wanted(n))
            ++done;
    }
    fm_og_label_applied = done;
    return ok == known;
}

/* The label is not a setting of its own: it is part of what OPEN GATE 4K means, so it follows
 * fm_og4k_on and nothing else. Turning open gate on turns the label on, turning it off restores the
 * stock 4K plate and the CROP 1.23x text. */
int fm_og_label_set(int on)
{
    if (!on) {
        fm_og_label_on = 0;
        og_label_write(0);
        fm_og_label_applied = 0;
        return 1;
    }
    fm_og_label_on = 1;
    if (!fm_og4k_on) {                    /* not a capture patch: nothing to label */
        return 1;
    }
    og_label_build_icons();               /* no section 6 needed: do this half now */
    og_label_build_bl();
    /* og_label_write sets fm_og_label_applied itself; never derive the result from it here, or a refused
     * write would report the previous success. 1 means the whole label is in place, so a set that could
     * only do the icon half reports 0 and the poll finishes it. */
    int ok = og_label_write(1);
    return ok && og_label_have_bl;
}

void fm_og_label_poll(void)
{
    /* Follow the capture patch: it is the only thing that decides whether the label is true. */
    if (!fm_og4k_on) {
        if (fm_og_label_on || fm_og_label_applied) {
            fm_og_label_on = 0;
            og_label_write(0);
            fm_og_label_applied = 0;
        }
        return;
    }
    fm_og_label_on = 1;
    /* Finish whatever is still missing: the icons need only the card image, the BLs need section 6. */
    if (!og_label_build_icons()) {
        fm_og_label_on = 0;
        return;
    }
    og_label_build_bl();
    int done = 1;
    unsigned patched = 0;
    for (unsigned n = 0; n < OG_LABEL_COUNT; ++n) {
        if (!og_label_have[n])
            continue;
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_label[n].addr;
        if (og_label_wanted(n)) {
            if (now != og_label_want[n])
                done = 0;
            else
                ++patched;
        } else if (now != og_label[n].stock) {
            done = 0;                     /* 6K went off: its icon must go back to stock */
        }
    }
    if (!done) {
        if (og_label_write(1))
            ++fm_og_label_reinstalls; /* a section reload reverted them; put them back */
        else
            fm_og_label_applied = 0;
        return;
    }
    fm_og_label_applied = patched;
}
