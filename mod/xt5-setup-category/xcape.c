/* XMOD menu: the full-screen menu for our own features only, opened by the front-dial push. The camera's
 * factory settings stay in Fuji's own MENU; nothing here reads or writes them.
 *
 * Layout (960 x 640 OSD plane, camera-native "direction B", design/mods-menu-b.html): five tabs across the
 * top (FILM LOOK, TONE, COMPOSE, IMAGE, RECIPE), the tab's title with a one-line help for the highlighted
 * row, up to six full-width rows, a hint strip at the bottom. Every tab fits on one page. OK on a row opens
 * the list of its choices; the RECIPE tab is the recipe picker itself.
 *
 * Text is drawn by text.c in the camera's own font (captured on the first open, lower case included), sized
 * through three Michroma metrics: mich19 (title), mich17 (rows, lists), mich10 (tabs, help, hints). Michroma
 * itself is only the fallback before the capture (and in the emulator), upper case only.
 *
 * Values are stored in the mod item store (menu.c fm_item_value / fm_setup_category_apply, XT5MOD.BIN). */
#include <stdint.h>
#include "osd.h"
#include "text.h"
#include "xcape.h"
#include "items.h"
#include "xpan.h"
#include "trace.h"
#include "airdrop.h"

uint32_t fm_item_value(unsigned item);
void fm_setup_category_apply(unsigned setting, unsigned row);
unsigned fm_recipe_count(void);
const char *fm_recipe_name(unsigned i);
void recipe_assign_slot(unsigned slot, unsigned row);
void fm_ratio_save(void);   /* menu.c: RATIO.TXT */
void fm_items_all_off(void);   /* menu.c: every effect row Off, one save */
void fm_lut_names_load(int force);         /* lut.c: slot names from the LUT file headers */
const char *fm_lut_name(unsigned slot);
void fm_lutfilm_poll(void);                 /* lutfilm.c */
void fm_og4k_poll(void);                    /* og_words.c: OPEN GATE */
void fm_og_label_poll(void);                /* og_label.c: its [4K]3:2 / [6.2K]3:2 labels */
void fm_halo_reserve(void);                 /* halo.c: its heap block, the first time HALATION is on */

#define MODITEM_BASE 0xe02u

#define C_BG     FM_OSD_RGBA(0x0D, 0x0E, 0x0F, 0xFF)   /* graphite page */
#define C_STRIP  FM_OSD_RGBA(0x0A, 0x0B, 0x0C, 0xFF)   /* tab bar, hint strip */
#define C_PANEL  FM_OSD_RGBA(0x17, 0x19, 0x1A, 0xFF)   /* value list panel */
#define C_DIM    FM_OSD_RGBA(0x05, 0x05, 0x06, 0xFF)   /* page under an open list */
/* Every OSD run blends over LIVE VIEW, so tints are pre-blended against graphite and drawn opaque. */
#define C_BONE   FM_OSD_RGBA(0xED, 0xE7, 0xDC, 0xFF)   /* bright text, selection bar */
#define C_BONE86 FM_OSD_RGBA(0xCE, 0xC9, 0xBF, 0xFF)   /* row labels */
#define C_BONE56 FM_OSD_RGBA(0x8A, 0x88, 0x82, 0xFF)   /* help, hints, arrows */
#define C_BONE42 FM_OSD_RGBA(0x6B, 0x69, 0x65, 0xFF)   /* inactive tabs, OFF values */
#define C_HAIR   FM_OSD_RGBA(0x26, 0x28, 0x2A, 0xFF)   /* dividers */
#define C_INK    FM_OSD_RGBA(0x0D, 0x0E, 0x0F, 0xFF)   /* text on the bone bar */

enum {
    TAB_H = 84, TAB_W = 160,             /* six tabs x 160 = 960 px */
    TITLE_Y = 102,
    ROW_Y0 = 150, ROW_PITCH = 72, ROW_BAR = 66, ROWS_MAX = 6,
    LIST_PITCH = 54,
    RECIPE_PITCH = 55, RECIPE_VIS = 8,
    FOOT_Y = 600,
    VAL_R = 862,                   /* values end here; the < > arrows sit right of it */
};

/* ---- what the menu shows -------------------------------------------------------------------------------- */
enum { I_LEAKS, I_HALO, I_BORDERS, I_STAMP, I_GRAIN, I_NR, I_JPEG, I_FRAMING, I_ASPECT, I_SURROUND,
       I_DESQUEEZE, I_RECIPE, I_MATTE, I_VIGNETTE, I_ROLLOFF, I_SPLIT, I_DCROP, I_LUT, I_LUTFILM, I_OPENGATE };
_Static_assert(SETUP_CATEGORY_ITEMS == 20, "items.c order: update the XMOD menu tables");

enum { TAB_FILM, TAB_TONE, TAB_COMPOSE, TAB_IMAGE, TAB_RECIPE, TAB_AIRDROP, TABS };
struct tab { const char *name; uint8_t n; uint8_t item[ROWS_MAX]; };
static const struct tab tabs[TABS] = {
    {"FILM LOOK", 5, {I_LEAKS, I_HALO, I_BORDERS, I_STAMP, I_GRAIN}},
    {"TONE", 5, {I_LUT, I_LUTFILM, I_VIGNETTE, I_ROLLOFF, I_SPLIT}},
    {"COMPOSE", 6, {I_FRAMING, I_ASPECT, I_SURROUND, I_DCROP, I_MATTE, I_DESQUEEZE}},
    {"IMAGE", 3, {I_NR, I_JPEG, I_OPENGATE}},
    {"RECIPE", 0, {0}},
    {"AIRDROP", 0, {0}},
};

/* Row label and help line per item (items.c order). */
static const char *const label[SETUP_CATEGORY_ITEMS] = {
    "LIGHT LEAKS", "HALATION", "FILM BORDERS", "DATE STAMP", "GRAIN", "HIGH ISO NR BELOW -4", "JPEG ULTRAFINE",
    "FRAMING GUIDELINE", "ASPECT RATIO", "SURROUND VIEW", "DESQUEEZE", "RECIPE", "MATTE", "VIGNETTE",
    "HIGHLIGHT ROLLOFF", "SPLIT TONING", "DIGITAL CROP", "LUT", "LUT OPACITY", "OPEN GATE",
};
static const char *const help[SETUP_CATEGORY_ITEMS] = {
    "Light leaks along the frame edge", "Glow that bleeds from bright highlights",
    "Film border around the picture", "Date or time printed in the corner", "Film grain on every JPEG",
    "Noise reduction below the camera's -4", "Highest JPEG quality", "Composition guides in live view",
    "Crops the JPEG; Custom: OK to type a ratio", "How live view shows the crop", "Corrects anamorphic lens squeeze",
    "Applies a film recipe's settings", "Picture inside an even border", "Darkens the corners",
    "Eases highlights into white", "Tints shadows and highlights apart", "Centred crop, saved at its own size",
    "A .cube look from FUJIMOD/LUTS on the card",
    "Strength of the LUT film picked in FILM SIMULATION",
    "3:2 4K HQ and 6.2K video. Takes effect in STILL mode",
};

/* Values in Title Case, in each item's choice order (items.c). A count mismatch falls back to items.c. */
static const char *const v_leaks[] = {"Off", "Subtle Warm", "Subtle Red", "Subtle Rainbow", "Strong Warm",
                                      "Strong Red", "Strong Rainbow"};
static const char *const v_halo[] = {"Off", "Subtle", "Medium", "Strong", "Red", "Mist", "Mist Strong"};
static const char *const v_borders[] = {"Off", "35mm Negative", "35mm Slide", "Instant", "Thin Black", "35-to-120"};
static const char *const v_stamp[] = {"Off", "Orange Date", "White Date", "Yellow Date", "Orange Time",
                                      "White Time", "Yellow Time"};
static const char *const v_grain[] = {"Off", "Weak Small", "Weak Large", "Strong Small", "Strong Large"};
static const char *const v_nr[] = {"Off", "-5", "-6", "-7"};
static const char *const v_onoff[] = {"Off", "On"};
static const char *const v_framing[] = {"Off", "Golden Ratio", "Golden Spiral Top Left", "Golden Spiral Top Right",
                                        "Golden Spiral Bottom Left", "Golden Spiral Bottom Right", "Dynamic Symmetry"};
static const char *const v_aspect[] = {"Off", "17:6", "65:24 XPan", "2.39:1 Anamorphic", "2.35:1 CinemaScope",
                                       "1.85:1 Cinema", "7:6", "Custom"};
static const char *const v_surround[] = {"Line", "Semi-Transparent", "Black"};
static const char *const v_desq[] = {"Off", "1.25x", "1.33x", "1.50x", "1.60x", "1.80x", "2.00x"};
static const char *const v_matte[] = {"Off", "White Thin", "White Medium", "White Thick", "Black Thin",
                                      "Black Medium", "Black Thick"};
static const char *const v_vignette[] = {"Off", "Weak", "Medium", "Strong"};
static const char *const v_rolloff[] = {"Off", "Weak", "Strong"};
static const char *const v_split[] = {"Off", "Teal/Orange Weak", "Teal/Orange Strong", "Blue/Yellow Weak",
                                      "Blue/Yellow Strong", "Green/Magenta", "Purple/Orange", "Party Flash Weak",
                                      "Party Flash Strong"};
static const char *const v_dcrop[] = {"Off", "1.25x", "1.4x", "1.6x", "2.0x"};
static const char *const v_lut[] = {"Off", "LUT 1", "LUT 2", "LUT 3", "LUT 4", "LUT 5", "LUT 6", "LUT 7"};
static const char *const v_lutfilm[] = {"100%", "75%", "50%", "25%"};   /* LUT OPACITY (lutfilm.c) */
#define V(a) {a, sizeof a / sizeof a[0]}
static const struct { const char *const *v; unsigned n; } values[SETUP_CATEGORY_ITEMS] = {
    V(v_leaks), V(v_halo), V(v_borders), V(v_stamp), V(v_grain), V(v_nr), V(v_onoff), V(v_framing), V(v_aspect),
    V(v_surround), V(v_desq), {0, 0}, V(v_matte), V(v_vignette), V(v_rolloff), V(v_split), V(v_dcrop), V(v_lut),
    V(v_lutfilm), V(v_onoff),
};
#undef V

static const char *value_text(unsigned item, unsigned v)
{
    static char buf[28];
    if (item == I_LUT && v) {                                          /* "1: TEAL-ORANGE", "LUT 4 (empty)" */
        static char lb[40];
        const char *nm = fm_lut_name(v);
        unsigned k = 0;
        if (nm && nm[0]) {
            lb[k++] = (char)('0' + v), lb[k++] = ':', lb[k++] = ' ';
            for (unsigned i = 0; nm[i] && k < sizeof lb - 4; ++i) lb[k++] = nm[i];   /* room for "..." */
            lb[k] = 0;
            if (fm_text_width(&fm_font_mich17, lb, 0) > 520) {         /* fits the (wide) LUT list and the row */
                while (k > 4 && fm_text_width(&fm_font_mich17, lb, 0) > 480)
                    lb[--k] = 0;
                while (k > 4 && lb[k - 1] == ' ')
                    lb[--k] = 0;
                lb[k++] = '.', lb[k++] = '.', lb[k++] = '.', lb[k] = 0;
            }
            return lb;
        }
        static const char head[] = "LUT 0", empty[] = " (empty)";
        for (; head[k]; ++k) lb[k] = head[k];
        lb[4] = (char)('0' + v);
        if (!nm)
            for (unsigned i = 0; empty[i]; ++i) lb[k++] = empty[i];
        lb[k] = 0;
        return lb;
    }
    if (item == I_ASPECT && v == FM_ASPECT_CUSTOM) {                   /* "Custom 2.39:1" */
        static const char head[] = "Custom ";
        unsigned k = 0;
        for (; head[k]; ++k) buf[k] = head[k];
        fm_ratio_format(buf + k, fm_aspect_custom[0], fm_aspect_custom[1]);
        return buf;
    }
    if (values[item].v && values[item].n == fm_items[item].count)
        return v < values[item].n ? values[item].v[v] : "";
    if (v >= fm_items[item].count)
        return "";
    const struct fm_choice *c = &fm_items[item].choices[v];       /* fallback: items.c text */
    if (!c->text)
        return c->stock == 0xcf ? "On" : "Off";
    unsigned k = 0;
    for (; c->text[k] && k < 27; ++k)
        buf[k] = (char)c->text[k];
    buf[k] = 0;
    return buf;
}
static int is_off(unsigned item, unsigned v) { return v == 0 && item != I_SURROUND; }

/* ---- state ---------------------------------------------------------------------------------------------- */
volatile uint32_t fm_xcape_on = 0;             /* boot OFF; the front-dial push opens it */
volatile uint32_t fm_xc_tab, fm_xc_row;        /* cursor: tab, row (RECIPE: catalog index) */
volatile uint32_t fm_xc_focus = 1;             /* 0 tab bar, 1 rows */
volatile uint32_t fm_xc_edit, fm_xc_sel;       /* value list open, its cursor */
volatile uint32_t fm_xc_live = 1;              /* 1 on the camera, 0 in the emulator (no stock calls, no card) */
static int recipe_loaded = -1;                 /* catalog row applied from this menu since power-on */
/* CUSTOM ratio editor: eight digits WW.ww : HH.hh, the cursor on one of them. */
volatile uint32_t fm_xc_ratio, fm_xc_rpos;     /* editor open, cursor digit 0..7 */
static uint8_t rdig[8];
volatile uint32_t fm_xc_alloff;                /* Q: "All effects off?" confirm open */
static unsigned rdig_side(unsigned s) { return rdig[4 * s] * 1000u + rdig[4 * s + 1] * 100u + rdig[4 * s + 2] * 10u + rdig[4 * s + 3]; }
static void ratio_open(void)
{
    for (unsigned s = 0; s < 2; ++s) {
        unsigned v = fm_aspect_custom[s];
        rdig[4 * s] = (uint8_t)(v / 1000 % 10), rdig[4 * s + 1] = (uint8_t)(v / 100 % 10);
        rdig[4 * s + 2] = (uint8_t)(v / 10 % 10), rdig[4 * s + 3] = (uint8_t)(v % 10);
    }
    fm_xc_ratio = 1, fm_xc_rpos = 1;                                 /* on the width's units digit */
}

static unsigned recipes(void) { return fm_xc_live ? fm_recipe_count() : 0; }
static unsigned rows_of(unsigned t) { return t == TAB_RECIPE ? recipes() : t == TAB_AIRDROP ? 1 : tabs[t].n; }
static unsigned cur_item(void) { return tabs[fm_xc_tab].item[fm_xc_row]; }

/* ---- drawing helpers ------------------------------------------------------------------------------------ */
static void text(const struct fm_osd *o, const struct fm_font *f, int x, int y, const char *s, uint32_t c)
{
    fm_text(o, f, x, y, s, c, 0);
}
static void text_r(const struct fm_osd *o, const struct fm_font *f, int xr, int y, const char *s, uint32_t c)
{
    fm_text(o, f, xr - (int)fm_text_width(f, s, 0), y, s, c, 0);
}
static void span(const struct fm_osd *o, int y, int x0, int x1, uint32_t c)
{
    if (y >= 0 && y < (int)o->height && x1 > x0)
        fm_osd_span(o, (unsigned)y, (unsigned)(x0 < 0 ? 0 : x0), (unsigned)x1, c);
}
static void fill(const struct fm_osd *o, int x0, int y0, int x1, int y1, uint32_t c)
{
    for (int y = y0; y < y1; ++y)
        span(o, y, x0, x1, c);
}
/* Rounded bar (radius 6): the selection highlight. */
static void bar(const struct fm_osd *o, int x0, int y0, int x1, int h, uint32_t c)
{
    static const uint8_t inset[6] = {3, 2, 1, 1, 0, 0};
    for (int dy = 0; dy < h; ++dy) {
        int k = dy < 6 ? inset[dy] : h - 1 - dy < 6 ? inset[h - 1 - dy] : 0;
        span(o, y0 + dy, x0 + k, x1 - k, c);
    }
}
/* A chevron 18 px tall pointing left (dir -1) or right (+1), stroke 4 px, tip at x. */
static void chevron(const struct fm_osd *o, int x, int yc, int dir, uint32_t c)
{
    for (int dy = -9; dy <= 9; ++dy) {
        int d = dy < 0 ? -dy : dy;
        if (dir < 0)
            span(o, yc + dy, x + d, x + d + 4, c);
        else
            span(o, yc + dy, x - d - 4, x - d, c);
    }
}
/* A filled triangle s px wide (hint strip keys): up 0, down 1, left 2, right 3. */
static void tri(const struct fm_osd *o, int x, int y, int s, int dir, uint32_t c)
{
    int h = s / 2 + 1;
    if (dir < 2) {
        for (int i = 0; i < h; ++i)
            span(o, dir == 0 ? y + i : y + h - 1 - i, x + s / 2 - i, x + s / 2 + i + 1, c);
        return;
    }
    for (int dy = -(h - 1); dy <= h - 1; ++dy) {
        int d = dy < 0 ? -dy : dy;
        span(o, y + h - 1 + dy, dir == 2 ? x + d : x, dir == 2 ? x + h : x + h - d, c);
    }
}
/* A tick mark, about 24 x 18 px. */
static void tick(const struct fm_osd *o, int x, int y, uint32_t c)
{
    for (int i = 0; i < 8; ++i)
        span(o, y + 9 + i, x + i, x + i + 5, c);
    for (int i = 0; i < 17; ++i)
        span(o, y + 16 - i, x + 7 + i, x + 12 + i, c);
}
static void disc_row(const struct fm_osd *o, int cx, int cy, int r, int y, int *x0, int *x1)
{
    int dy = y - cy, w = 0;
    while ((w + 1) * (w + 1) + dy * dy <= r * r)
        ++w;
    *x0 = cx - w, *x1 = cx + w + 1;
    (void)o;
}

/* Tab icons, 36 px, drawn with spans (no bitmap memory). */
static void icon(const struct fm_osd *o, unsigned t, int x, int y, uint32_t c)
{
    switch (t) {
    case TAB_FILM:                                   /* film frame with sprocket holes */
        fill(o, x, y + 4, x + 36, y + 32, c);
        for (int k = 0; k < 4; ++k) {
            fill(o, x + 4 + k * 8, y + 7, x + 8 + k * 8, y + 10, C_STRIP);
            fill(o, x + 4 + k * 8, y + 26, x + 8 + k * 8, y + 29, C_STRIP);
        }
        fill(o, x + 6, y + 13, x + 30, y + 23, C_STRIP);
        break;
    case TAB_TONE:                                   /* ring with its right half filled */
        for (int yy = y + 2; yy < y + 34; ++yy) {
            int a0, a1, b0, b1;
            disc_row(o, x + 18, y + 18, 16, yy, &a0, &a1);
            disc_row(o, x + 18, y + 18, 12, yy, &b0, &b1);
            if (a1 <= a0)
                continue;
            span(o, yy, x + 18, a1, c);                                  /* right half solid */
            if (b1 > b0)
                span(o, yy, a0, b0, c);                                  /* left half: ring */
            else
                span(o, yy, a0, x + 18, c);
        }
        break;
    case TAB_COMPOSE:                                /* four corner brackets and a centre dot */
        fill(o, x, y, x + 12, y + 4, c), fill(o, x, y, x + 4, y + 12, c);
        fill(o, x + 24, y, x + 36, y + 4, c), fill(o, x + 32, y, x + 36, y + 12, c);
        fill(o, x, y + 32, x + 12, y + 36, c), fill(o, x, y + 24, x + 4, y + 36, c);
        fill(o, x + 24, y + 32, x + 36, y + 36, c), fill(o, x + 32, y + 24, x + 36, y + 36, c);
        fill(o, x + 15, y + 15, x + 21, y + 21, c);
        break;
    case TAB_IMAGE:                                  /* photo: frame, mountain, sun */
        fm_osd_frame(o, (unsigned)x, (unsigned)y + 3, (unsigned)x + 36, (unsigned)y + 33, 4, c);
        for (int i = 0; i < 14; ++i)
            span(o, y + 15 + i, x + 17 - i, x + 18 + i > x + 32 ? x + 32 : x + 18 + i, c);
        fill(o, x + 23, y + 9, x + 29, y + 15, c);
        break;
    case TAB_AIRDROP:                                /* share arrow leaving a tray */
        fill(o, x + 4, y + 22, x + 8, y + 34, c), fill(o, x + 28, y + 22, x + 32, y + 34, c);
        fill(o, x + 4, y + 32, x + 32, y + 36, c);
        fill(o, x + 16, y + 4, x + 20, y + 26, c);
        for (int k = 0; k < 8; ++k) {
            span(o, y + 4 + k, x + 16 - k, x + 18 - k, c);           /* left barb */
            span(o, y + 4 + k, x + 18 + k, x + 20 + k, c);           /* right barb */
        }
        break;
    default:                                         /* recipe card with three lines */
        fill(o, x + 4, y, x + 32, y + 36, c);
        for (int k = 0; k < 3; ++k)
            fill(o, x + 10, y + 9 + k * 8, x + 26, y + 12 + k * 8, C_STRIP);
        break;
    }
}

static void tab_bar(const struct fm_osd *o)
{
    fill(o, 0, 0, (int)o->width, TAB_H, C_STRIP);
    span(o, TAB_H, 0, (int)o->width, C_HAIR);
    for (unsigned t = 0; t < TABS; ++t) {
        int x0 = (int)t * TAB_W, on = t == fm_xc_tab;
        uint32_t c = on ? C_BONE : C_BONE42;
        icon(o, t, x0 + 12, 22, c);
        text(o, &fm_font_mich10, x0 + 56, 34, tabs[t].name, c);
        if (on)
            fill(o, x0 + 16, TAB_H - 6, x0 + TAB_W - 16, TAB_H, fm_xc_focus ? C_BONE86 : C_BONE);
        if (on && !fm_xc_focus)                        /* tab bar has focus: a bone frame round the tab */
            fm_osd_frame(o, (unsigned)x0 + 2, 10, (unsigned)(x0 + TAB_W - 2), TAB_H - 10, 2, C_BONE);
    }
}

/* Hint strip: groups of (keys, word). keys: 'v' up/down, 'h' left/right, else a word only. */
static void hints(const struct fm_osd *o, const char *const *h, unsigned n)
{
    fill(o, 0, FOOT_Y, (int)o->width, (int)o->height, C_STRIP);
    int x = 32;
    for (unsigned i = 0; i < n; i += 2) {
        const char *k = h[i];
        if (k[0] == 'v')
            tri(o, x, FOOT_Y + 10, 18, 0, C_BONE56), tri(o, x + 20, FOOT_Y + 20, 18, 1, C_BONE56), x += 46;
        else if (k[0] == 'h')
            tri(o, x, FOOT_Y + 11, 18, 2, C_BONE56), tri(o, x + 14, FOOT_Y + 11, 18, 3, C_BONE56), x += 32;
        else
            text(o, &fm_font_mich10, x, FOOT_Y + 13, k, C_BONE), x += (int)fm_text_width(&fm_font_mich10, k, 0) + 8;
        text(o, &fm_font_mich10, x, FOOT_Y + 13, h[i + 1], C_BONE56);
        x += (int)fm_text_width(&fm_font_mich10, h[i + 1], 0) + 34;
    }
}

static void title(const struct fm_osd *o, const char *name, const char *sub)
{
    text(o, &fm_font_mich19, 32, TITLE_Y, name, C_BONE);
    if (sub)
        text(o, &fm_font_mich10, 32 + (int)fm_text_width(&fm_font_mich19, name, 0) + 22, TITLE_Y + 9, sub, C_BONE56);
}

static void draw_rows(const struct fm_osd *o)
{
    const struct tab *t = &tabs[fm_xc_tab];
    for (unsigned i = 0; i < t->n; ++i) {
        unsigned it = t->item[i], v = fm_item_value(it);
        int y = ROW_Y0 + (int)i * ROW_PITCH, sel = fm_xc_focus && i == fm_xc_row;
        if (sel)
            bar(o, 16, y, (int)o->width - 16, ROW_BAR, C_BONE);
        else
            span(o, y + ROW_PITCH - 3, 32, (int)o->width - 32, C_HAIR);
        text(o, &fm_font_mich17, 40, y + 21, label[it], sel ? C_INK : C_BONE86);
        text_r(o, &fm_font_mich17, VAL_R, y + 21, value_text(it, v), sel ? C_INK : is_off(it, v) ? C_BONE42 : C_BONE);
        uint32_t ac = sel ? C_INK : C_BONE56;
        chevron(o, VAL_R + 24, y + 33, -1, ac);
        chevron(o, VAL_R + 58, y + 33, 1, ac);
    }
}

static void draw_list(const struct fm_osd *o)
{
    unsigned it = cur_item(), n = fm_items[it].count, cur = fm_item_value(it);
    for (unsigned y = TAB_H + 1; y < FOOT_Y; ++y)
        span(o, (int)y, 0, (int)o->width, C_DIM);
    int pitch = (FOOT_Y - TAB_H - 16 - 56) / (int)n;                 /* nine choices still fit above the hints */
    if (pitch > LIST_PITCH)
        pitch = LIST_PITCH;
    int h = (int)n * pitch + 56, y0 = (FOOT_Y + TAB_H) / 2 - h / 2;
    const int w = it == I_LUT ? 120 : 0;                            /* LUT names: a wider panel */
    fill(o, 220 - w, y0, 740 + w, y0 + h, C_PANEL);
    fm_osd_frame(o, 220 - w, (unsigned)y0, 740 + w, (unsigned)(y0 + h), 2, C_HAIR);
    text(o, &fm_font_mich10, 248 - w, y0 + 18, label[it], C_BONE56);
    for (unsigned i = 0; i < n; ++i) {
        int y = y0 + 46 + (int)i * pitch, sel = i == fm_xc_sel, ty = y + (pitch - 4 - 24) / 2;
        if (sel)
            bar(o, 236 - w, y, 724 + w, pitch - 4, C_BONE);
        text(o, &fm_font_mich17, 256 - w, ty, value_text(it, i), sel ? C_INK : C_BONE86);
        if (i == cur)
            tick(o, 684 + w, ty + 3, sel ? C_INK : C_BONE);
    }
}

/* CUSTOM ratio editor: "02.20 : 01.00", one cell per character, the cursor digit on a bone bar. */
static void draw_ratio(const struct fm_osd *o)
{
    for (unsigned y = TAB_H + 1; y < FOOT_Y; ++y)
        span(o, (int)y, 0, (int)o->width, C_DIM);
    const int x0 = 160, x1 = 800, y0 = 190, h = 300;
    fill(o, x0, y0, x1, y0 + h, C_PANEL);
    fm_osd_frame(o, x0, (unsigned)y0, x1, (unsigned)(y0 + h), 2, C_HAIR);
    text(o, &fm_font_mich10, x0 + 28, y0 + 22, "CUSTOM ASPECT RATIO", C_BONE56);
    text(o, &fm_font_mich10, x0 + 28, y0 + 56, "Width", C_BONE56);
    text_r(o, &fm_font_mich10, x1 - 28, y0 + 56, "Height", C_BONE56);
    static const char layout[] = "00.00:00.00";                       /* digit cells + '.' and ':' */
    const int cell = 46, gap = 22, yt = y0 + 110;
    int w = 0;
    for (unsigned i = 0; layout[i]; ++i)
        w += layout[i] == '0' ? cell : layout[i] == ':' ? cell + 2 * gap : 20;
    int x = (x0 + x1) / 2 - w / 2;
    for (unsigned i = 0, d = 0; layout[i]; ++i) {
        char s[2] = {layout[i], 0};
        int cw = layout[i] == '0' ? cell : layout[i] == ':' ? cell + 2 * gap : 20;
        if (layout[i] == '0') {
            int on = d == fm_xc_rpos;
            s[0] = (char)('0' + rdig[d]);
            if (on)
                bar(o, x + 2, yt - 14, x + cw - 2, 64, C_BONE);
            text(o, &fm_font_mich19, x + cw / 2 - (int)fm_text_width(&fm_font_mich19, s, 0) / 2, yt, s, on ? C_INK : C_BONE);
            ++d;
        } else {
            text(o, &fm_font_mich19, x + cw / 2 - (int)fm_text_width(&fm_font_mich19, s, 0) / 2, yt, s, C_BONE56);
        }
        x += cw;
    }
    unsigned rw = rdig_side(0), rh = rdig_side(1);
    if (!rw || !rh) {
        text(o, &fm_font_mich17, x0 + 28, y0 + 210, "Both sides must be above zero", C_BONE56);
    } else {
        char r[16], line[40];
        fm_ratio_format(r, rw, rh);
        unsigned k = 0;
        static const char head[] = "Saves as ";
        for (unsigned i = 0; head[i]; ++i) line[k++] = head[i];
        for (unsigned i = 0; r[i]; ++i) line[k++] = r[i];
        static const char wide[] = "  (wider than 3:2: crops top and bottom)", tall[] = "  (taller than 3:2: crops the sides)";
        const char *t = rw * 2 > rh * 3 ? wide : rw * 2 < rh * 3 ? tall : "  (the full 3:2 frame)";
        line[k] = 0;
        text(o, &fm_font_mich17, x0 + 28, y0 + 200, line, C_BONE);
        text(o, &fm_font_mich10, x0 + 28, y0 + 246, t + 2, C_BONE56);
    }
}

/* Q: confirm before every effect goes Off. */
static void draw_alloff(const struct fm_osd *o)
{
    for (unsigned y = TAB_H + 1; y < FOOT_Y; ++y)
        span(o, (int)y, 0, (int)o->width, C_DIM);
    const int x0 = 160, x1 = 800, y0 = 210, h = 240;
    fill(o, x0, y0, x1, y0 + h, C_PANEL);
    fm_osd_frame(o, x0, (unsigned)y0, x1, (unsigned)(y0 + h), 2, C_HAIR);
    text(o, &fm_font_mich10, x0 + 28, y0 + 22, "QUICK RESET", C_BONE56);
    text(o, &fm_font_mich19, x0 + 28, y0 + 64, "All effects off?", C_BONE);
    text(o, &fm_font_mich10, x0 + 28, y0 + 136, "Every XMOD row goes to Off.", C_BONE86);
    text(o, &fm_font_mich10, x0 + 28, y0 + 168, "Camera settings and custom ratio are kept.", C_BONE56);
}

static void draw_recipes(const struct fm_osd *o)
{
    unsigned n = recipes();
    if (!n) {
        title(o, "RECIPE", "No recipes on the card");
        return;
    }
    title(o, "RECIPE", recipe_loaded >= 0 ? fm_recipe_name((unsigned)recipe_loaded) : "OK loads the highlighted recipe");
    unsigned sel = fm_xc_row < n ? fm_xc_row : 0;
    unsigned top = sel >= RECIPE_VIS ? sel - (RECIPE_VIS - 1) : 0;
    for (unsigned i = 0; i < RECIPE_VIS && top + i < n; ++i) {
        unsigned r = top + i;
        int y = ROW_Y0 + (int)i * RECIPE_PITCH, on = fm_xc_focus && r == sel;
        if (on)
            bar(o, 16, y, 916, RECIPE_PITCH - 4, C_BONE);
        else
            span(o, y + RECIPE_PITCH - 2, 32, 900, C_HAIR);
        text(o, &fm_font_mich17, 40, y + 13, fm_recipe_name(r), on ? C_INK : C_BONE86);
        if ((int)r == recipe_loaded)
            tick(o, 868, y + 16, on ? C_INK : C_BONE);
    }
    if (n > RECIPE_VIS) {                            /* position bar */
        int track = RECIPE_VIS * RECIPE_PITCH - 4, len = track * RECIPE_VIS / (int)n;
        int pos = (track - len) * (int)top / (int)(n - RECIPE_VIS);
        fill(o, 932, ROW_Y0, 938, ROW_Y0 + track, C_HAIR);
        fill(o, 932, ROW_Y0 + pos, 938, ROW_Y0 + pos + len, C_BONE56);
    }
}

/* Open timing (trace XC_OPEN -> STOCK_MENU_UP -> XC_PAINT): measured on the camera, not guessed. */
extern volatile uint32_t fm_osd_frames;   /* osd.c */
extern const volatile unsigned char menu_cursor[];
static uint32_t xc_open_frame;
static bool xc_painted, xc_menu_seen;
void fm_xcape_watch(void)                  /* osd.c, every OSD frame */
{
    if (fm_xcape_on && !xc_menu_seen && *(const volatile uint32_t *)(menu_cursor + 0x1ab8)) {   /* stock MENU up */
        xc_menu_seen = true;
        fm_trace(FM_EV_STOCK_MENU_UP, fm_osd_frames - xc_open_frame, 0);
    }
}

static void draw_airdrop(const struct fm_osd *o)
{
    title(o, "AIRDROP", "Send photos to a Mac or iPhone");
    int y = ROW_Y0;
    if (fm_xc_focus)
        bar(o, 16, y, (int)o->width - 16, ROW_BAR, C_BONE);
    else
        span(o, y + ROW_PITCH - 3, 32, (int)o->width - 32, C_HAIR);
    text(o, &fm_font_mich17, 40, y + 21, "OPEN AIRDROP", fm_xc_focus ? C_INK : C_BONE86);
    text_r(o, &fm_font_mich17, VAL_R, y + 21, "OK", fm_xc_focus ? C_INK : C_BONE56);
    span(o, y + ROW_PITCH - 3, 32, (int)o->width - 32, C_HAIR);
}

void fm_xcape_draw(const struct fm_osd *o)
{
    if (!fm_xcape_on)
        return;
    if (!xc_painted) {
        xc_painted = true;
        fm_trace(FM_EV_XC_PAINT, fm_osd_frames - xc_open_frame, xc_menu_seen);
    }
    if (fm_xc_tab >= TABS)
        fm_xc_tab = 0;
    if (fm_xc_tab != TAB_RECIPE && fm_xc_tab != TAB_AIRDROP && fm_xc_row >= tabs[fm_xc_tab].n)
        fm_xc_row = 0;
    for (unsigned y = 0; y < o->height; ++y)
        fm_osd_base(o, y, C_BG);
    tab_bar(o);
    static const char *const h_rows[] = {"v", "Choose", "h", "Change", "OK", "List", "BACK", "Close", "Q", "All off"};
    static const char *const h_tabs[] = {"h", "Tab", "v", "Settings", "BACK", "Close"};
    static const char *const h_list[] = {"v", "Choose", "OK", "Keep", "BACK", "Cancel"};
    static const char *const h_recipe[] = {"v", "Choose", "OK", "Load recipe", "BACK", "Close"};
    static const char *const h_air[] = {"OK", "Open", "BACK", "Close"};
    static const char *const h_alloff[] = {"OK", "All off", "BACK", "Cancel"};
    if (fm_xc_alloff) {
        if (fm_xc_tab == TAB_RECIPE) draw_recipes(o);
        else if (fm_xc_tab == TAB_AIRDROP) draw_airdrop(o);
        else title(o, tabs[fm_xc_tab].name, 0), draw_rows(o);
        draw_alloff(o);
        hints(o, h_alloff, 4);
        return;
    }
    if (fm_xc_tab == TAB_RECIPE) {
        draw_recipes(o);
        if (fm_xc_focus) hints(o, h_recipe, 6); else hints(o, h_tabs, 6);
            return;
    }
    if (fm_xc_tab == TAB_AIRDROP) {
        draw_airdrop(o);
        if (fm_xc_focus) hints(o, h_air, 4); else hints(o, h_tabs, 6);
        return;
    }
    title(o, tabs[fm_xc_tab].name, fm_xc_focus ? help[cur_item()] : 0);
    draw_rows(o);
    static const char *const h_ratio[] = {"h", "Digit", "v", "Change", "OK", "Save", "BACK", "Cancel"};
    if (fm_xc_ratio) {
        draw_ratio(o);
        hints(o, h_ratio, 8);
    } else if (fm_xc_edit) {
        draw_list(o);
        hints(o, h_list, 6);
    } else if (fm_xc_focus) {
        hints(o, h_rows, 10);
    } else {
        hints(o, h_tabs, 6);
    }
}

/* ---- input ---------------------------------------------------------------------------------------------- */
static void set_value(unsigned item, unsigned v) { fm_setup_category_apply(MODITEM_BASE + item, v); }

static void step_value(int d)
{
    unsigned it = cur_item(), n = fm_items[it].count, v = fm_item_value(it);
    set_value(it, (unsigned)(((int)v + d + (int)n) % (int)n));     /* wraps, like Fuji's own rows */
}

static void switch_tab(int d)
{
    fm_xc_tab = (unsigned)(((int)fm_xc_tab + d + TABS) % TABS);
    fm_xc_row = 0, fm_xc_edit = 0, fm_xc_ratio = 0, fm_xc_alloff = 0;
}

void fm_xcape_input(unsigned key)
{
    if (fm_xc_alloff) {                                               /* "All effects off?" */
        if (key == XCK_OK)
            fm_items_all_off(), fm_xc_alloff = 0;
        else if (key == XCK_BACK)
            fm_xc_alloff = 0;
        return;                                                       /* everything else: ignored */
    }
    if (key == XCK_Q) {                                               /* Q from anywhere in the menu */
        fm_xc_edit = 0, fm_xc_ratio = 0, fm_xc_alloff = 1;
        return;
    }
    if (key == XCK_TABPREV || key == XCK_TABNEXT) {                 /* front dial: tabs, from anywhere */
        switch_tab(key == XCK_TABNEXT ? 1 : -1);
        return;
    }
    if (fm_xc_ratio) {                                                /* CUSTOM ratio editor */
        uint8_t *dg = &rdig[fm_xc_rpos < 8 ? fm_xc_rpos : 0];
        switch (key) {
        case XCK_UP: case XCK_RINC: *dg = (uint8_t)((*dg + 1) % 10); break;
        case XCK_DOWN: case XCK_RDEC: *dg = (uint8_t)((*dg + 9) % 10); break;
        case XCK_LEFT: if (fm_xc_rpos) --fm_xc_rpos; break;
        case XCK_RIGHT: if (fm_xc_rpos < 7) ++fm_xc_rpos; break;
        case XCK_OK:
            if (rdig_side(0) && rdig_side(1)) {
                fm_aspect_custom[0] = (uint16_t)rdig_side(0), fm_aspect_custom[1] = (uint16_t)rdig_side(1);
                set_value(I_ASPECT, FM_ASPECT_CUSTOM);
                if (fm_xc_live)
                    fm_ratio_save();
                fm_xc_ratio = 0;
            }
            break;
        case XCK_BACK: fm_xc_ratio = 0; break;
        default: break;
        }
        return;
    }
    if (key == XCK_RDEC) key = XCK_UP;                                /* rear dial: up/down */
    if (key == XCK_RINC) key = XCK_DOWN;

    if (fm_xc_edit) {                                                 /* value list */
        unsigned n = fm_items[cur_item()].count;
        switch (key) {
        case XCK_UP: fm_xc_sel = (fm_xc_sel + n - 1) % n; break;
        case XCK_DOWN: fm_xc_sel = (fm_xc_sel + 1) % n; break;
        case XCK_OK:
            set_value(cur_item(), fm_xc_sel), fm_xc_edit = 0;
            if (cur_item() == I_ASPECT && fm_xc_sel == FM_ASPECT_CUSTOM)
                ratio_open();                                         /* Custom: type the ratio next */
            break;
        case XCK_BACK: case XCK_LEFT: fm_xc_edit = 0; break;
        default: break;
        }
        return;
    }
    if (!fm_xc_focus) {                                               /* tab bar */
        switch (key) {
        case XCK_LEFT: switch_tab(-1); break;
        case XCK_RIGHT: switch_tab(1); break;
        case XCK_DOWN: case XCK_OK: if (rows_of(fm_xc_tab)) fm_xc_focus = 1; break;
        case XCK_BACK: fm_xcape_close(); break;
        default: break;
        }
        return;
    }
    if (fm_xc_tab == TAB_AIRDROP) {                                   /* AIRDROP tab: one action row */
        switch (key) {
        case XCK_UP: fm_xc_focus = 0; break;
        case XCK_OK: fm_airdrop_open(); break;
        case XCK_BACK: fm_xcape_close(); break;
        default: break;
        }
        return;
    }
    unsigned n = rows_of(fm_xc_tab);
    switch (key) {
    case XCK_UP:
        if (fm_xc_row)
            --fm_xc_row;
        else
            fm_xc_focus = 0;                                          /* up from the first row: the tab bar */
        break;
    case XCK_DOWN:
        if (fm_xc_row + 1 < n)
            ++fm_xc_row;
        break;
    case XCK_LEFT: case XCK_RIGHT:
        if (fm_xc_tab != TAB_RECIPE)
            step_value(key == XCK_RIGHT ? 1 : -1);
        break;
    case XCK_OK:
        if (fm_xc_tab == TAB_RECIPE) {
            if (fm_xc_row < n) {
                recipe_assign_slot(0, fm_xc_row);                     /* apply live, as LOAD RECIPE does */
                recipe_loaded = (int)fm_xc_row;
            }
        } else if (cur_item() == I_ASPECT && fm_item_value(I_ASPECT) == FM_ASPECT_CUSTOM) {
            ratio_open();                                             /* already Custom: straight to the digits */
        } else {
            if (cur_item() == I_LUT)
                fm_lut_names_load(1);                                 /* fresh names for the list */
            fm_xc_sel = fm_item_value(cur_item()), fm_xc_edit = 1;
        }
        break;
    case XCK_BACK:
        fm_xcape_close();
        break;
    default:
        break;
    }
}

void fm_xcape_open(void)
{
    fm_trace(FM_EV_XC_OPEN, 0, 0);
    xc_open_frame = fm_osd_frames, xc_painted = false, xc_menu_seen = false;
    fm_xcape_on = 1;
    fm_xc_edit = 0;
    fm_lut_names_load(0);                                             /* LUT slot names, once per power-on */
    fm_xc_focus = 1;                                                  /* open on the rows of the last tab */
}
void fm_xcape_close(void)
{
    fm_trace(FM_EV_XC_CLOSE, 0, 0);
    fm_xcape_on = 0;
    fm_xc_edit = 0, fm_xc_ratio = 0, fm_xc_alloff = 0;
}

/* ---- the input hook (menu_hooks.S fm_input_gate) -------------------------------------------------------- */
extern volatile uint32_t fm_osd_frames;   /* osd.c: plane installs seen; 0 until the OSD compositor wakes */
void fm_osd_repaint(void);   /* osd.c */
void fm_osd_repaint_owed(void);

/* Keep the screen awake while navigating. Our hook CONSUMES key events, so the stock input path never reaches
 * its "user operated" step and the camera would dim the screen. sub_2AEE794 is the stock "an operation
 * happened" notifier the input dispatch calls on every real key; it reads the event code from the global
 * ui_current_event (0x25E3760), so it runs BEFORE we zero it. The three leaf timer re-arms are a backstop:
 * auto-power-off (0x2AEDF5C), display power-save (0x2AEE1E8), no-operation-FPS (0x2AEE378). Live only. */
static void fm_keep_awake(void)
{
    if (!fm_xc_live)
        return;
    ((void (*)(uintptr_t, uintptr_t))(uintptr_t)0x2AEE794u)(0, 0);
    ((void (*)(void))(uintptr_t)0x2AEDF5Cu)();
    ((void (*)(void))(uintptr_t)0x2AEE1E8u)();
    ((void (*)(void))(uintptr_t)0x2AEE378u)();
}

void fm_camfont_capture(void);   /* menu.c */
/* Opener: input code 0x44 ("CMD2 PUSH"), the FRONT command dial push on the X-T5 (camera-tested). A raw key,
 * one clean event per press (Fn soft-functions fire in bursts and were abandoned). It can be set to "None"
 * in the stock Fn settings; we consume it. MENU (0x1) with the menu closed passes through to the STOCK menu.
 * Open/close only on phase 0 (initial press) so a repeat can never double-toggle.
 *
 * The menu paints through the GUI/menu compositor, which only runs while a menu screen is open, so opening
 * fires the stock MENU operation (id 23 at 0x3B3E896, UI action dispatch sub_29408FC(0x47)) after flagging
 * the menu on; closing fires BACK (operation 30). */
#define XC_OPEN_CODE 0x44u
/* Stock UI state (x70view research/xt5-431/ff80-f7-live-read.md: both read 3 / 0 in live REC). Camera,
 * 2026-12-05: XMOD opened ~6 s after a multi-effect still, the forced MENU/BACK ran, then MENU and playback
 * stayed locked with the card lamp orange, and `pending` read 4 (stuck) with our BACK (30) in the op slot. */
#define UI_MODE    ((const volatile uint32_t *)0x025f4f18u)
enum { UI_REC = 3 };
#define UI_PENDING ((const volatile uint32_t *)0x025f4f24u)
/* No stock screen changes (camera runs 2026-12-07, HANG.BIN and a live USB trace): XMOD used to fire the
 * stock MENU operation on open and BACK on close, so the GUI compositor would run. Both freezes came from
 * those forced changes (a BACK while MENU was settling; a second MENU while the first had not resolved),
 * and the stock menu took seconds to come up, so XMOD drew nothing for 3 s after a push. XMOD now opens
 * and closes over live view on its own: the compositor is asked for a frame with fm_osd_repaint (the
 * live-view repaint the badge and guides already use), and no stock UI request is ever made. */
void fm_input_hook(void)
{
    fm_og4k_poll();                           /* OPEN GATE: re-apply after the section 5 reload */
    fm_og_label_poll();                       /* its labels: same, for their four words */
    volatile uint32_t *ev = (volatile uint32_t *)(uintptr_t)0x25E3760u;
    unsigned code = ev[0];
    unsigned phase = *(const volatile uint16_t *)(uintptr_t)0x25E3768u;
    if (fm_xcape_on)
        fm_osd_repaint_owed();                /* a redraw skipped while a frame was in flight: ask again now */
    if (fm_airdrop_active()) {
        fm_keep_awake();                      /* long uploads have no key presses: keep timers from sleeping */
        fm_airdrop_present_owed();            /* worker rendered a new AirDrop frame: present it from here */
    }
    if (phase == 0x800)                       /* release: ignore */
        return;
    if (code < 0x8000)                        /* 0x80xx are internal events (~10 a second): counted, not logged */
        fm_trace(FM_EV_KEY, code, phase);     /* trace.h: input still arriving (key_last stops when it does) */
    fm_trace_log.key_last = fm_trace_log.now;
    ++fm_trace_log.keys;
    fm_hang_key(code, phase);                 /* hangdump.c: save the camera state if it looks frozen */
    fm_card_flush();                          /* postponed settings/LUT card work, once the still is saved */
    fm_lutfilm_poll();                        /* lutfilm.c: LUT FILMS follow FILM SIMULATION and LUT OPACITY */
    fm_halo_reserve();                        /* halo.c: HALATION's 200 KB, once, from the heap */

    if (fm_airdrop_active()) {                /* AirDrop screen owns its keys while open */
        if (code == 0x7 || code == 0x5f) {    /* half-shutter / Record: back to the XMOD AIRDROP tab */
            ev[0] = 0;
            if (phase == 0) {
                fm_airdrop_close();
                fm_keep_awake();
            }
            return;
        }
        int b = -1;
        switch (code) {
        case 0x1: case 0x43: b = 0; break;   /* MENU/OK / stick push -> A */
        case 0x9:            b = 1; break;   /* BACK -> B */
        case 0x44:           b = 2; break;   /* dial push -> SELECT (clear marks) */
        case 0x2c:           b = 3; break;   /* Q -> START (receivers / send) */
        case 0x5: case 0x3d: b = 4; break;   /* RIGHT */
        case 0x4: case 0x41: b = 5; break;   /* LEFT */
        case 0x2: case 0x3b: b = 6; break;   /* UP */
        case 0x3: case 0x3f: b = 7; break;   /* DOWN */
        default: return;                       /* other/internal events stay stock's (do not zero ev!) */
        }
        ev[0] = 0;                            /* consume repeats/releases of our own mapped keys */
        if (phase == 0) {
            fm_keep_awake();
            fm_airdrop_button(b);
            fm_osd_repaint();
        }
        return;
    }

    if (!fm_xcape_on) {
        /* Only on the plain shooting screen. Playback, the camera MENU (still REC mode underneath: a push
         * there froze the camera, 2026-12-07) and a stock screen change in progress keep the push stock's. */
        if (code == XC_OPEN_CODE && phase == 0 &&
            (*UI_MODE != UI_REC || *UI_PENDING || *(const volatile uint32_t *)(menu_cursor + 0x1ab8))) {
            fm_trace(FM_EV_XC_REFUSED, *(const volatile uint32_t *)(menu_cursor + 0x1ab8) ? 3 : *UI_PENDING ? 2 : 4,
                     *UI_PENDING);
            return;
        }
        if (code == XC_OPEN_CODE && phase == 0) {
            fm_trace(FM_EV_UI_STATE, *UI_PENDING, *UI_MODE);
            fm_xcape_open();
            fm_keep_awake();
            fm_camfont_capture();             /* menu.c: camera font, once */
            ev[0] = 0;
            fm_osd_repaint();                 /* draw XMOD on the next frame (no stock MENU) */
        }
        return;                               /* MENU and all else fall through to stock */
    }

    if (*UI_MODE != UI_REC) {                 /* left live view (playback, a stock screen): XMOD closes */
        fm_xcape_close();
        return;                               /* the key is stock's */
    }
    unsigned handled = 1;
    switch (code) {
    case XC_OPEN_CODE:                        /* dial push while open: close (no stock BACK) */
        if (phase == 0) {
            fm_xcape_close();
            fm_keep_awake();
            ev[0] = 0;
            fm_osd_repaint();                 /* live view and the badge back on the next frame */
            return;
        }
        handled = 0; break;
    case 0x1: case 0x43: fm_xcape_input(XCK_OK); break;
    case 0x2: case 0x3b: fm_xcape_input(XCK_UP); break;
    case 0x3: case 0x3f: fm_xcape_input(XCK_DOWN); break;
    case 0x4: case 0x41: fm_xcape_input(XCK_LEFT); break;
    case 0x5: case 0x3d: fm_xcape_input(XCK_RIGHT); break;
    case 0x26:           fm_xcape_input(XCK_RDEC); break;      /* rear dial L */
    case 0x27:           fm_xcape_input(XCK_RINC); break;      /* rear dial R */
    case 0x2c:           fm_xcape_input(XCK_Q); break;         /* Q: "All effects off?" (code from Xcape V1, camera-tested) */
    case 0x45:           fm_xcape_input(XCK_TABPREV); break;   /* front dial L */
    case 0x46:           fm_xcape_input(XCK_TABNEXT); break;   /* front dial R */
    case 0x9:            fm_xcape_input(XCK_BACK); break;      /* BACK: close a list/editor, or XMOD (consumed) */
    case 0x7: case 0x5f:                                       /* half-shutter / Record: back to live view */
        if (phase == 0) {
            fm_xcape_close();
            fm_keep_awake();
            ev[0] = 0;                                         /* consume: do not also start a movie etc. */
            fm_osd_repaint();
            return;
        }
        handled = 0; break;
    default: handled = 0; break;
    }
    if (handled) {
        fm_keep_awake();                      /* BEFORE consume: the notifier reads the live code */
        ev[0] = 0;
        fm_osd_repaint();                     /* draw the change now, not at the next stock frame */
    }
}
