/* Xcape UI -- the full-screen custom camera menu (graphite-and-bone, Michroma), drawn into the live-view
 * OSD plane via osd.c's RLE primitives and text.c. Design: research/xt5-431/design/ (SPEC.md, tokens.json,
 * screens/, png/). Canvas (RE-verified): rear LCD 960x640, straight per-run alpha; 1u = 6.4 px.
 *
 * This file is the engine: it draws the menu (status strip, left tab column, breadcrumb + page counter,
 * a page of <=7 rows with the five row types and the bone cut-corner selection bar, footer hints) from the
 * generated catalog (ui_catalog.generated.c) and the cursor state, and handles navigation. Live values and
 * edit/write come once navigation is proven. fm_xcape_on gates the whole takeover (framing.c fm_osd_draw). */
#include <stdint.h>
#include "osd.h"
#include "text.h"
#include "xcape.h"
#include "ui_choices.h"
#include "glyph.h"

/* Tab icons, in catalog tab order (XCAPE MY REC EXPOSE LOOK FOCUS AUDIO MONITOR SETUP). STILLS merged into LOOK. */
static const unsigned char tab_glyph[] = {
    XG_XCAPE, XG_MY, XG_REC, XG_EXPOSE, XG_LOOK, XG_FOCUS, XG_AUDIO, XG_MONITOR, XG_SETUP
};

/* The type mark drawn at a row's right edge: toggle square (on/off), list <>, submenu >, action, lock. */
static int row_glyph(const struct xc_row *r, const char *val, int locked)
{
    if (locked)
        return XG_LOCK;
    switch (r->type) {
    case XC_TOGGLE:  return (val[0] == 'O' && val[1] == 'N') ? XG_ON : XG_OFF;
    case XC_LIST:    return XG_LIST;
    case XC_SUBMENU: return XG_SUB;
    case XC_ACTION:  return XG_ACTION;
    case XC_BANK:    return XG_SUB;
    default:         return -1;
    }
}

/* Preset badges: a setting's current value -> a short code shown in a cut-corner tag before the value. */
struct xc_badge { uint16_t setting, key; const char *code; };
static const struct xc_badge badge_tab[] = {
    {1699,0,"STD"},{1699,1,"SFT"},{1699,3,"VIV"},{1699,5,"SP"},{1699,12,"NS"},{1699,13,"NH"},{1699,14,"CC"},
    {1699,15,"CN"},{1699,16,"NN"},{1699,18,"ET"},{1699,19,"BB"},
    {1485,0,"AUTO"},{1485,1,"AW"},{1485,2,"AA"},{1485,3,"C1"},{1485,4,"C2"},{1485,5,"C3"},{1485,6,"K"},
    {1485,7,"DAY"},{1485,8,"SHD"},{1485,9,"FL1"},{1485,10,"FL2"},{1485,11,"FL3"},{1485,12,"INC"},{1485,13,"UW"},
    {1728,0,"AUTO"},{1728,1,"DR100"},{1728,2,"DR200"},{1728,3,"DR400"},
    {1848,0,"WIDE"},{1848,2,"PT"},{1848,3,"ZONE"},{1848,7,"ALL"},
    {1533,0,"EYE-A"},{1533,1,"EYE-R"},{1533,2,"EYE-L"},{1533,3,"EYE-OFF"},
};
static const char *badge_for(unsigned setting, unsigned value)
{
    for (unsigned i = 0; i < sizeof badge_tab / sizeof badge_tab[0]; ++i)
        if (badge_tab[i].setting == setting && badge_tab[i].key == (value & 0xffff))
            return badge_tab[i].code;
    return 0;
}
static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return !*a && !*b;
}

/* FORMAT / RESET rows need a confirm before they run. */
static int is_destructive(const char *label)
{
    return (label[0] == 'F' && label[1] == 'O' && label[2] == 'R' && label[3] == 'M') ||
           (label[0] == 'R' && label[1] == 'E' && label[2] == 'S' && label[3] == 'E');
}

/* A badge: short code in a tag with the top-right corner cut (5px @45). Left at x, top at y; returns width. */
enum { BADGE_H = 16, BADGE_CUT = 5 };
static int badge_w(const char *code)
{
    return (int)fm_text_width(&fm_font_mich8, code, 2) + 14;   /* 6px left + 8px right padding */
}
static void fm_badge(const struct fm_osd *o, int x, int y, const char *code, uint32_t text, uint32_t bg)
{
    int w = badge_w(code);
    for (int dy = 0; dy < BADGE_H; ++dy) {
        int right = x + w;
        if (dy < BADGE_CUT) right -= (BADGE_CUT - dy);            /* top-right 45 cut */
        fm_osd_span(o, (unsigned)(y + dy), (unsigned)x, (unsigned)right, bg);
    }
    fm_text(o, &fm_font_mich8, x + 6, y + 2, code, text, 2);   /* vertically centered in the tag */
}

/* ---- tokens.json (record color = A,B,G,R LE = FM_OSD_RGBA(r,g,b,a)) ---- */
#define XC_GRAPHITE  FM_OSD_RGBA(0x0D, 0x0E, 0x0F, 0xFF)   /* menu bg: solid (design target 92%, but the plane blend eats opacity -> max it) */
#define XC_STRIP     FM_OSD_RGBA(0x0A, 0x0B, 0x0C, 0xFF)   /* status strip, solid */
/* Each OSD run blends over LIVE VIEW, not over the graphite base, so a sub-opaque bone run is a translucent
 * hole, not a faint tint on graphite. All menu tints are therefore pre-blended against graphite and drawn
 * fully opaque: tint% of bone over (100-tint)% graphite. */
#define XC_BONE      FM_OSD_RGBA(0xED, 0xE7, 0xDC, 0xFF)   /* 100% bone: primary text, selection bar */
#define XC_BONE86    FM_OSD_RGBA(0xCE, 0xC9, 0xBF, 0xFF)   /* 86% bone: row labels (bright) */
#define XC_BONE56    FM_OSD_RGBA(0x8A, 0x88, 0x82, 0xFF)   /* 56% bone: values */
#define XC_BONE42    FM_OSD_RGBA(0x6B, 0x69, 0x65, 0xFF)   /* 42% bone: small labels, inactive tabs */
#define XC_BONE28    FM_OSD_RGBA(0x4C, 0x4B, 0x48, 0xFF)   /* 28% bone: footer key-box outline */
#define XC_BADGE     FM_OSD_RGBA(0x2A, 0x2A, 0x28, 0xFF)   /* badge bg: 13% bone over graphite */
#define XC_BADGE_SEL FM_OSD_RGBA(0xCE, 0xC8, 0xBF, 0xFF)   /* badge bg on the selection bar: 14% graphite over bone */
#define XC_HAIR      FM_OSD_RGBA(0x21, 0x22, 0x22, 0xFF)   /* 9% bone: hairlines, dividers, tab-column edge */
#define XC_INK       FM_OSD_RGBA(0x0D, 0x0E, 0x0F, 0xFF)   /* graphite text on the bone bar */
#define XC_RED       FM_OSD_RGBA(0xE0, 0x47, 0x3A, 0xFF)   /* REC dot/TC/tally only */
#define XC_AMBER     FM_OSD_RGBA(0xE3, 0xA5, 0x48, 0xFF)   /* warnings, one-line messages */
/* Axis chips (editor grids only): the only hues besides rec-red/amber, used beside grid axis labels. */
#define XC_H_RED     FM_OSD_RGBA(0xD9, 0x56, 0x4A, 0xFF)
#define XC_H_CYAN    FM_OSD_RGBA(0x4F, 0xB3, 0xC9, 0xFF)
#define XC_H_BLUE    FM_OSD_RGBA(0x4F, 0x7B, 0xD9, 0xFF)
#define XC_H_AMBER   FM_OSD_RGBA(0xE0, 0xA0, 0x48, 0xFF)
#define XC_H_WARM    FM_OSD_RGBA(0xD3, 0x9A, 0x5A, 0xFF)
#define XC_H_COOL    FM_OSD_RGBA(0x6F, 0x93, 0xC4, 0xFF)
#define XC_H_GREEN   FM_OSD_RGBA(0x6F, 0xAE, 0x7A, 0xFF)
#define XC_H_MAG     FM_OSD_RGBA(0xB8, 0x68, 0xA8, 0xFF)

/* ---- layout (px on 960x640; 1u = 6.4) ---- */
enum {
    W = 960, H = 640,
    STRIP_H = 34,
    COL_W = 204, COL_TX = 34, TAB_Y0 = 80, TAB_PITCH = 44,   /* tab column: 192 + 12 so MONITOR fits in the camera font */
    CX = 236, CR = 920,
    CRUMB_Y = 64, PSTRIP_Y = 100,  /* breadcrumb, then the named page strip under it */
    ROW_Y0 = 150, ROW_PITCH = 51, ROW_H = 44, ROWS_VIS = 7,
    CUT = 15,                      /* cut-corner depth (2.3u) */
    FOOT_Y = 614,
    TRACK = 2                      /* Michroma letter tracking, px */
};

volatile uint32_t fm_xcape_on = 0;   /* boot OFF: stock live view, no takeover. The front-dial PUSH flags it on. */
volatile uint32_t fm_xc_tab, fm_xc_page, fm_xc_row;
volatile uint32_t fm_xc_live = 1;              /* read live values from the camera (0 in the emulator) */

/* Live value cache: the current value of each visible row's setting, refreshed on page/tab change (not per
 * frame). ui_property_current_option(setting) @0x2bd5cb8 returns the current option (mod-proven read). For
 * now LIST shows the raw option index and TOGGLE shows ON/OFF; choice-label text is a later refinement. */
static uint32_t cache_tab = 0xffffffffu, cache_page = 0xffffffffu;
static char val_cache[ROWS_VIS][28];           /* row value text; 27 chars fits the longest option (e.g. SEMI-TRANSPARENT, ETERNA BLEACH BYPASS) */
static uint8_t val_locked[ROWS_VIS];           /* 1 = this row's setting is locked by the camera's current state */
static uint16_t val_key[ROWS_VIS];             /* each row's current raw value (for the badge lookup) */

volatile uint32_t fm_xc_edit, fm_xc_sel;       /* editing a LIST: picker open + selected choice */
volatile uint32_t fm_xc_confirm, fm_xc_yes;    /* destructive-action confirm open (FORMAT/RESET); yes = CONFIRM selected */
volatile uint32_t fm_xc_seg;                   /* segmented pages: 0 = first target (LCD), 1 = second (EVF) */

/* Special editors (2D shift grid / kelvin), opened from an XC_EDITOR row: they take over the content pane
 * while the menu frame stays. Values are read on open and written only on OK. */
enum { ED_NONE, ED_WBSHIFT, ED_MONO, ED_COLORADJ, ED_KELVIN, ED_AFC };
volatile uint32_t fm_xc_editor;                /* ED_* (0 = no editor open) */
static int ed_x, ed_y, ed_x0, ed_y0;           /* grid: current + entry value, signed -9..+9 */
static uint16_t ed_sx, ed_sy;                  /* x-axis / y-axis settings (0 = none) */
static const char *ed_crumb = "EDITOR";        /* breadcrumb label for the editor page */
static int ed_k, ed_k0;                        /* kelvin: current + entry value (2500..10000) */
static int ed_ksel;                            /* kelvin preset cursor: 0..2 presets, 3 = FINE-TUNE */
static int ed_half = 9;                        /* grid axis range +/-half (WB/MONO 9 stored 0..18; COLOR ADJ 5 stored 0..10) */

/* AF-C CUSTOM editor (ED_AFC): a 6-set selector (stock setting 1868, keys 0..5 = SET 1..6). SET 6 (CUSTOM)
 * then exposes three sub-parameters to fine-tune. Modeled on the kelvin editor (a list + an info/param pane).
 * The three custom-param stock setting ids are RE-pending: the AFCCUS parameter screen is a dedicated firmware
 * sub-screen (not a settings-atlas menu item), so only setting 1868 is pinned. Firmware string ids confirm the
 * three params and their ranges (research id-keys.tsv: MSG_ITEM_AFCCUS_AFSENSITIV / _ACCELDECEL / _AREASWITCH).
 * Param values are held locally (afc_pv[]) so the editor is fully usable now; each afc_params[].setting is 0
 * until an on-camera read pins it, and write_opt()/read_opt() are already wired so filling a real id in the
 * table is the only change needed. */
static int ed_afc_set, ed_afc_set0;            /* 6-set cursor (0..5) + entry value */
static int ed_afc_mode;                        /* 0 = choosing a set, 1 = fine-tuning SET 6 custom params */
static int ed_afc_prow;                        /* custom-param cursor (0..2) when ed_afc_mode == 1 */
static int afc_pv[3] = { 2, 0, 0 }, afc_pv0[3];/* custom param values (persist across opens) + entry snapshot */

/* The six AF-C tracking sets, in stock order (setting 1868 keys 0..5), with the user-specified wording. */
static const char *const afc_sets[6] = {
    "MULTI PURPOSE",
    "IGNORE OBSTACLES, KEEP TRACKING",
    "FOR ACCEL. / DECEL. SUBJECT",
    "FOR SUDDENLY APPEARING SUBJECT",
    "FOR ERRATIC + ACCEL. / DECEL.",
    "CUSTOM",
};
/* SET 6 (CUSTOM) sub-parameters. `setting` = 0 => RE-pending stock id (value held in afc_pv locally). n = step
 * count, dflt = default value, lo/hi = scale end labels (0 for the discrete ZONE selector, which uses afc_zone). */
struct afc_param { const char *name; uint16_t setting; uint8_t n, dflt; const char *lo, *hi; };
const struct afc_param afc_params[3] = {
    { "TRACKING SENSITIVITY",       0, 5, 2, "LOCKED", "RESPONSIVE" },   /* AFSENSITIV 0..4 */
    { "SPEED TRACK. SENSITIVITY",   0, 3, 0, "STEADY", "AUTO SW"    },   /* ACCELDECEL 0..2 */
    { "ZONE AREA SWITCHING",        0, 3, 0, 0,        0            },   /* AREASWITCH: AUTO/CENTER/FRONT */
};
static const char *const afc_zone[3] = { "AUTO", "CENTER", "FRONT" };   /* AREASWITCH options (firmware: AUTO/CENTER/NEAR) */

/* Recipe selector (MY tab): OK on a C-slot opens a picker of SD recipes; choosing one applies it + saves it
 * into that native C-slot (write_opt 224) and labels the slot with the recipe name. Engine = recipe.c/menu.c. */
extern unsigned fm_recipe_count(void);
extern const char *fm_recipe_name(unsigned i);
extern void recipe_assign_slot(unsigned slot, unsigned row);
extern void recipe_apply_index(unsigned row);  /* apply recipe `row` live (no slot guard; Xcape has 7 slots, menu.c RECIPE_SLOTS=1) */
extern int recipe_save_native(unsigned slot, const char *name);  /* native Save Custom Setting into C(slot+1) + name it */
extern void fm_xc_slots_save(const int *idx);  /* persist the 7-slot -> recipe map (by filename) */
extern void fm_xc_slots_load(int *idx);        /* restore it on boot */
volatile uint32_t fm_xc_recipe;                /* recipe picker open */
volatile uint32_t fm_xc_rsave;                 /* overwrite-confirm pending for a recipe save */
static int fm_xc_bsave;                         /* pending confirm: native-save the slot to its C bank */
static int fm_xc_slots_loaded;                  /* XCSLOTS.MAP restored once per boot */
static int fm_xc_rsel, fm_xc_rslot;            /* selected recipe index, target C-slot (0..6) */
static int recipe_slot_idx[7] = {-1, -1, -1, -1, -1, -1, -1};   /* recipe assigned per slot, -1 = none */

/* A row's effective setting: on a segmented page, the second-target setting when that segment is active. */
static unsigned eff_setting(const struct xc_page *page, const struct xc_row *r)
{
    if (page->flavor == XP_SEGMENT && fm_xc_seg && r->setting2)
        return r->setting2;
    return r->setting;
}

/* Which pane has focus. Xcape is a two-pane menu like the camera's own: the category column on the left and
 * the settings list on the right. Up/down moves within the focused pane; RIGHT/OK enters settings from the
 * categories; LEFT/BACK on the first settings page returns focus to the categories. */
enum { FOCUS_TABS, FOCUS_ROWS };
volatile uint32_t fm_xc_focus = FOCUS_TABS;    /* start on the category column */

/* Stock read/write of a setting's current option (mod-proven): read 0x2bd5cb8, apply 0x2bc8618. Gated by
 * fm_xc_live so the emulator never calls into stock. */
/* ---- MOD feature items (XCAPE tab: light leaks, halation, borders, grain, framing, aspect, desqueeze).
 * Their rows carry setting ids 0xe02 + item (SETUP_CATEGORY_FIRST_SETTING), which don't collide with stock
 * settings; route those through the mod item store (menu.c) and the fm_items choice table, not the stock
 * property path. The xc_choice_* wrappers do the same for the picker. ---- */
#include "items.h"
uint32_t fm_item_value(unsigned item);
void fm_setup_category_apply(unsigned setting, unsigned row);
unsigned fm_choice_count(unsigned setting);
const char *fm_choice_label(unsigned setting, unsigned value);
const char *fm_choice_at(unsigned setting, unsigned idx, unsigned *key);

#define MODITEM_BASE 0xe02u
/* feature items 0..10 and the x70 ports 12..16 (MATTE/VIGNETTE/HL ROLLOFF/SPLIT TONING/DIGITAL CROP);
 * item 11 is the recipe-picker slot, handled separately -- excluded here so it keeps its own label/picker. */
static int mod_item(unsigned s) { unsigned i = s - MODITEM_BASE; return (i < SETUP_CATEGORY_ITEMS && i != 11u) ? (int)i : -1; }

static int is_ours(unsigned s) { return mod_item(s) >= 0; }   /* mod-owned rows, never the stock property path */

/* A mod item's choice label (UTF-16 -> ASCII; OFF/ON for stock texts), into a static buffer. */
static const char *moditem_label(int item, unsigned row)
{
    static char buf[28];
    if (row >= fm_items[item].count) return "";
    const struct fm_choice *c = &fm_items[item].choices[row];
    if (!c->text) return c->stock == 0xcf ? "ON" : "OFF";    /* STOCK_ON / STOCK_OFF */
    unsigned k = 0;
    while (c->text[k] && k < 27) { buf[k] = (char)c->text[k]; ++k; }
    buf[k] = 0;
    return buf;
}
/* Tidy a stock choice label: "<word> PLUS2" -> "+2", "<word> MINUS2" -> "-2", "<word> 0" -> "0"; else unchanged. */
static const char *clean_label(const char *s)
{
    if (!s) return s;
    static char b[16];
    int n = 0; while (s[n] && n < 40) ++n;
    for (int i = 0; i + 6 <= n; ++i) {
        if (s[i] != ' ') continue;
        const char *p = s + i + 1;
        if (p[0] == 'P' && p[1] == 'L' && p[2] == 'U' && p[3] == 'S' && p[4] >= '0' && p[4] <= '9') {
            unsigned k = 0; b[k++] = '+'; for (const char *q = p + 4; *q; ++q) b[k++] = *q; b[k] = 0; return b;
        }
        if (p[0] == 'M' && p[1] == 'I' && p[2] == 'N' && p[3] == 'U' && p[4] == 'S' && p[5] >= '0' && p[5] <= '9') {
            unsigned k = 0; b[k++] = '-'; for (const char *q = p + 5; *q; ++q) b[k++] = *q; b[k] = 0; return b;
        }
    }
    if (n >= 2 && s[n - 2] == ' ' && s[n - 1] == '0') return "0";
    return s;
}
static unsigned xc_choice_count(unsigned s) { int it = mod_item(s); return it >= 0 ? fm_items[it].count : fm_choice_count(s); }
static const char *xc_choice_label(unsigned s, unsigned v) { int it = mod_item(s); return it >= 0 ? moditem_label(it, v) : clean_label(fm_choice_label(s, v)); }
static const char *xc_choice_at(unsigned s, unsigned i, unsigned *key) { int it = mod_item(s); if (it >= 0) { if (key) *key = i; return moditem_label(it, i); } return clean_label(fm_choice_at(s, i, key)); }

static unsigned read_opt(unsigned setting)
{
    int it = mod_item(setting);
    if (it >= 0)
        return fm_item_value((unsigned)it);
    if (!fm_xc_live || !setting)
        return 0;
    return ((unsigned (*)(unsigned))(uintptr_t)0x2bd5cb8u)(setting);
}
static void write_opt(unsigned setting, unsigned row)
{
    if (mod_item(setting) >= 0) {
        fm_setup_category_apply(setting, row);       /* mod item: store + persist (menu.c) */
        return;
    }
    if (fm_xc_live && setting)
        ((void (*)(unsigned, unsigned))(uintptr_t)0x2bc8618u)(setting, row);
}

/* Open a stock sub-screen (agent: sub_2B7B19C(screen_id)). Xcape closes first so the stock screen owns the
 * display; the user returns to live view when they exit it, and reopens Xcape with MENU. */
static void open_screen(unsigned screen)
{
    if (!fm_xc_live)
        return;
    fm_xcape_close();
    ((void (*)(unsigned))(uintptr_t)0x2b7b19cu)(screen);
}

/* Settings whose selection needs the camera's STOCK live-view and so can't be hosted inside Xcape: FOCUS AREA
 * (move the AF frame on the live image) and PIXEL SHIFT (the pixel-shift multi-shot live-view screen). Xcape
 * drawing over the plane glitches these, so activating such a row SUSPENDS the takeover: stock regains the
 * plane + input, the user makes the selection on the real live view, and MENU reopens Xcape. No stock screen
 * id is invoked -- the FOCUS AREA picker is the normal live-view AF-frame interaction, not a modal sub-screen,
 * and a dedicated screen id for these is unverified (on-camera RE; see fujimod-xt5-re-findings notes). */
static int is_liveview_passthrough(unsigned setting)
{
    return setting == 1865    /* FOCUS AREA  -- reposition the AF frame on the live image */
        || setting == 2252;   /* PIXEL SHIFT -- pixel-shift multi-shot live-view screen */
}

/* Hand the plane + input back to stock so its live-view selection appears (Xcape hides until MENU).
 * Opening Xcape fired the MENU operation (so the stock menu is open underneath our overlay); merely
 * hiding the overlay would leave the user stranded in the stock menu, not on live view. So we close
 * Xcape AND flag fm_input_hook to fire the stock BACK operation, which closes that menu and drops to
 * live view -- exactly the dial-close path. On live view the FOCUS AREA frame interaction / PIXEL
 * SHIFT screen are the normal stock behaviour; MENU reopens Xcape. */
static int fm_xc_wants_live;   /* set here, consumed (BACK op) by fm_input_hook */
static void liveview_passthrough(void)
{
    fm_xcape_close();
    fm_xc_wants_live = 1;
}

/* FADER rows: bounded numeric settings rendered as an in-row live slider. Value derived from the stock option
 * index by an explicit range (labels are prefixed/ambiguous, and some index orders run high->low). value10 is
 * the displayed value x10. desc = option index 0 is the MAX (COLOR/SHARPNESS). */
struct fdr { uint16_t s; int16_t min10, max10; uint8_t step10, n, dflt, desc, imin, words; };   /* imin = stored index of the min; words = discrete choice-label slider (dflt/n are choice indices) */
static const struct fdr faders[] = {
    {1750, -20, 40,  5, 13, 4, 0},       /* HIGHLIGHT  -2..+4 step .5 */
    {1753, -20, 40,  5, 13, 4, 0},       /* SHADOW     -2..+4 step .5 */
    {1742, -40, 40, 10,  9, 4, 1},       /* COLOR      -4..+4 step 1  (idx 0 = +4) */
    {1745, -40, 40, 10,  9, 4, 1},       /* SHARPNESS  -4..+4 step 1  (idx 0 = +4) */
    {1501, -40, 40, 10,  9, 4, 0},       /* HIGH ISO NR -4..+4 step 1 */
    {302,  -50, 50, 10, 11, 7, 0, 2},    /* BRIGHTNESS -5..+5, stored 2..12 (imin 2, centre idx 7) */
    {313,  -50, 50, 10, 11, 5, 0, 0},    /* LCD COLOR (vivid) -5..+5, stored 0..10 */
    {314,  -50, 50, 10, 11, 5, 0, 0},    /* EVF COLOR (vivid) -5..+5, stored 0..10 */
    /* ---- word-faders (UI backlog ②): the slider steps through the setting's choice list, the displayed value
     * is the choice label. n/dflt are choice INDICES; positions map to choice keys via xc_choice_* (handles the
     * non-contiguous DR-PRIORITY keys 0,2,3,4). ---- */
    {1728, 0, 0, 0, 4, 0, 0, 0, 1},      /* DR RANGE        AUTO/DR100/DR200/DR400,  default AUTO */
    {1739, 0, 0, 0, 4, 0, 0, 0, 1},      /* DR PRIORITY     AUTO/STRONG/WEAK/OFF,    default AUTO */
    {269,  0, 0, 0, 3, 0, 0, 0, 1},      /* COLOR CHROME FX OFF/WEAK/STRONG,         default OFF  */
    {270,  0, 0, 0, 3, 0, 0, 0, 1},      /* COLOR FX BLUE   OFF/WEAK/STRONG,         default OFF  */
    {271,  0, 0, 0, 3, 0, 0, 0, 1},      /* SMOOTH SKIN     OFF/WEAK/STRONG,         default OFF  */
    {2188, 0, 0, 0, 4, 1, 0, 0, 1},      /* BIT RATE        50/100/200/360 MBPS,     default 100  */
};
static const struct fdr *fader_of(unsigned s)
{
    for (unsigned i = 0; i < sizeof faders / sizeof faders[0]; ++i)
        if (faders[i].s == s) return &faders[i];
    return 0;
}
static int fader_val10(const struct fdr *f, int idx) { int i = idx - f->imin; return f->desc ? f->max10 - i * f->step10 : f->min10 + i * f->step10; }

/* Word-fader slider position: the index of `setting`'s current value within its choice list (the fader's dflt
 * index if the live value isn't among the choices, e.g. 0xffff in the emulator). *cnt receives the count. */
static unsigned fader_wpos(const struct fdr *f, unsigned setting, unsigned val, unsigned *cnt)
{
    unsigned n = xc_choice_count(setting); if (!n) n = f->n; if (!n) n = 1;
    if (cnt) *cnt = n;
    for (unsigned i = 0; i < n; ++i) { unsigned k; xc_choice_at(setting, i, &k); if (k == (val & 0xffff)) return i; }
    return f->dflt < n ? f->dflt : 0;
}

/* Displayed fader value into b: "0", signed integer for whole-step, signed one-decimal for half-step. */
static void fader_label(char *b, int v10, int step10)
{
    if (v10 == 0) { b[0] = '0'; b[1] = 0; return; }
    unsigned k = 0; b[k++] = v10 < 0 ? '-' : '+';
    int a = v10 < 0 ? -v10 : v10, w = a / 10, m = 0; char t[6];
    do { t[m++] = (char)('0' + w % 10); w /= 10; } while (w);
    while (m) b[k++] = t[--m];
    if (step10 == 5) { b[k++] = '.'; b[k++] = (char)('0' + a % 10); }
    b[k] = 0;
}

/* Visible row count for a page. A trailing COLOR TEMP row (the kelvin editor, setting 1488) is hidden unless
 * WHITE BALANCE (1485) is set to KELVIN (choice value 6) -- so it only appears in kelvin mode. */
static unsigned eff_rows(const struct xc_page *page)
{
    unsigned n = page->rows_n;
    if (n > 0 && page->rows[n - 1].setting == 1488 && fm_xc_live && read_opt(1485) != 6)
        --n;
    return n;
}

/* Read a signed shift axis stored as 0..2*half (centre = half). Out-of-range -> 0 (safe default). */
static int read_axis(unsigned setting, int half)
{
    if (!setting) return 0;
    int v = (int)read_opt(setting) - half;
    return (v < -half || v > half) ? 0 : v;
}

/* Open a 2D/kelvin editor from an XC_EDITOR row's setting id. Reads the live value into the editor state. */
static void open_editor(unsigned setting)
{
    ed_sx = ed_sy = 0; ed_crumb = "EDITOR"; fm_xc_editor = ED_NONE; ed_half = 9;
    if (setting == 1758)             { fm_xc_editor = ED_WBSHIFT;  ed_sx = 1758; ed_sy = 1803; ed_crumb = "WB SHIFT"; }
    else if (setting == 1722)        { fm_xc_editor = ED_MONO;     ed_sx = 1722; ed_sy = 1725; ed_crumb = "MONO COLOR"; }
    /* COLOR ADJ (agent): real axes 322/323 (LCD, from set318) or 320/321 (EVF, from set317), each 0..10 centre 5 */
    else if (setting == 318)         { fm_xc_editor = ED_COLORADJ; ed_sx = 322; ed_sy = 323; ed_half = 5; ed_crumb = "LCD COLOR ADJ."; }
    else if (setting == 317)         { fm_xc_editor = ED_COLORADJ; ed_sx = 320; ed_sy = 321; ed_half = 5; ed_crumb = "EVF COLOR ADJ."; }
    else if (setting == 1488)        { fm_xc_editor = ED_KELVIN;                                ed_crumb = "COLOR TEMP"; }
    else if (setting == 1868)        { fm_xc_editor = ED_AFC;                                   ed_crumb = "AF-C CUSTOM"; }
    if (!fm_xc_editor) return;
    if (fm_xc_editor == ED_AFC) {
        int s = (int)read_opt(1868);                   /* current set (keys 0..5 = SET 1..6) */
        ed_afc_set = ed_afc_set0 = (s < 0 || s > 5) ? 0 : s;
        ed_afc_mode = 0; ed_afc_prow = 0;
        for (int i = 0; i < 3; ++i) {                  /* real setting id (RE-pending) wins; else keep local */
            if (afc_params[i].setting) afc_pv[i] = (int)read_opt(afc_params[i].setting);
            afc_pv0[i] = afc_pv[i];
        }
        return;
    }
    if (fm_xc_editor == ED_KELVIN) {
        int k = (int)read_opt(1488);                   /* full Kelvin integer (agent: setting 1488) */
        ed_k = ed_k0 = (k < 2500 || k > 10000) ? 5600 : (k & ~1);
        static const int pr[3] = {3200, 5600, 6500};   /* highlight the matching preset, else none (-1) */
        ed_ksel = -1;
        for (int i = 0; i < 3; ++i) if (ed_k == pr[i]) ed_ksel = i;
        return;
    }
    ed_x = read_axis(ed_sx, ed_half);
    ed_y = read_axis(ed_sy, ed_half);
    ed_x0 = ed_x; ed_y0 = ed_y;
}

/* Write a Kelvin value by its four digit settings (agent: 1493=TT 1495=Th 1497=Hu 1499=Te), MSD->LSD so the
 * firmware's per-digit clamp keeps every transient in [2500,10000]. Ones digit is always 0. */
static void write_kelvin(int k)
{
    if (k < 2500) k = 2500; else if (k > 10000) k = 10000;
    k &= ~1;
    write_opt(1493, (unsigned)(k / 10000));
    write_opt(1495, (unsigned)((k / 1000) % 10));
    write_opt(1497, (unsigned)((k / 100) % 10));
    write_opt(1499, (unsigned)((k / 10) % 10));
}

/* Is option `key` of `setting` selectable right now? ui_setting_availability @0x2bdcbfc returns 0 when the
 * (setting, key) pair IS selectable (mod convention, menu.c). Everything is available in the emulator. */
static int opt_avail(unsigned setting, unsigned key)
{
    if (!fm_xc_live || !setting || is_ours(setting))         /* mod-owned: every choice always selectable */
        return 1;
    return ((int (*)(unsigned, unsigned))(uintptr_t)0x2bdcbfcu)(setting, key) == 0;
}

/* A setting is LOCKED (greyed, can't be changed in the current camera state) when at most one of its options
 * is selectable. Counts availability over the setting's choice keys (or 0..choices for an un-labelled list). */
static int setting_locked(const struct xc_row *r)
{
    if (!fm_xc_live || !r->setting)
        return 0;
    if (r->type == XC_TOGGLE)
        return !(opt_avail(r->setting, 0) && opt_avail(r->setting, 1));
    if (r->type != XC_LIST)
        return 0;
    unsigned avail = 0, cn = xc_choice_count(r->setting);
    if (cn) {
        for (unsigned i = 0; i < cn; ++i) {
            unsigned k;
            xc_choice_at(r->setting, i, &k);
            if (opt_avail(r->setting, k)) ++avail;
        }
    } else {
        unsigned n = r->choices > 32 ? 32 : r->choices;
        for (unsigned k = 0; k < n; ++k)
            if (opt_avail(r->setting, k)) ++avail;
    }
    return avail <= 1;
}

static void fmt_u(char *o, unsigned v);

static void fmt_u(char *o, unsigned v)
{
    char t[12]; unsigned n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    unsigned k = 0; while (n) o[k++] = t[--n]; o[k] = 0;
}
static void refresh_values(const struct xc_page *page)
{
    for (unsigned i = 0; i < eff_rows(page) && i < ROWS_VIS; ++i) {
        const struct xc_row *r = &page->rows[i];
        unsigned es = eff_setting(page, r);                    /* segmented pages: LCD vs EVF target */
        char *o = val_cache[i]; o[0] = 0;
        val_locked[i] = 0; val_key[i] = 0xffff;
        if (r->type == XC_BANK) {                              /* recipe slot: show its assigned recipe name */
            if (i < 7 && recipe_slot_idx[i] >= 0) {
                const char *nm = fm_recipe_name((unsigned)recipe_slot_idx[i]); unsigned k = 0;
                while (nm[k] && k < 27) { char c = nm[k]; o[k] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; ++k; }
                o[k] = 0;
            } else if (fm_xc_live && read_opt(222) == i) {
                const char *a = "ACTIVE"; unsigned k = 0;
                while (a[k]) { o[k] = a[k]; ++k; } o[k] = 0;
            }
            continue;
        }
        int ours = is_ours(es);                                /* mod-owned: read from our store, never lock */
        if (!es || (!ours && !fm_xc_live))
            continue;
        if (!ours)
            val_locked[i] = (uint8_t)setting_locked(r);        /* stock lock-detection; mod rows never lock */
        unsigned v = read_opt(es);                             /* routes mod items to fm_item_value */
        val_key[i] = (uint16_t)v;
        if (r->type == XC_TOGGLE) {
            o[0] = v ? 'O' : 'O'; o[1] = v ? 'N' : 'F'; o[2] = v ? 0 : 'F'; o[3] = 0;
        } else if (r->type == XC_LIST) {
            const char *cl = xc_choice_label(es, v);   /* real choice label, or raw index */
            if (cl) {
                unsigned k = 0;
                while (cl[k] && k < 27) { o[k] = cl[k]; ++k; }
                o[k] = 0;
            } else {
                fmt_u(o, v);
            }
        }
    }
}

static void text(const struct fm_osd *o, const struct fm_font *f, int x, int y, const char *s, uint32_t c)
{
    fm_text(o, f, x, y, s, c, TRACK);
}
static void text_r(const struct fm_osd *o, const struct fm_font *f, int xr, int y, const char *s, uint32_t c)
{
    int w = (int)fm_text_width(f, s, TRACK);
    fm_text(o, f, xr - w, y, s, c, TRACK);
}

/* The bone selection bar: a filled rect with the top-right corner cut at 45 deg (fallback = fill + step). */
static void sel_bar_h(const struct fm_osd *o, unsigned x0, unsigned x1, unsigned y0, unsigned h)
{
    for (unsigned dy = 0; dy < h; ++dy) {
        unsigned right = x1;
        if (dy < CUT)
            right = x1 - (CUT - dy);        /* top-right diagonal cut */
        fm_osd_span(o, y0 + dy, x0, right, XC_BONE);
    }
}
static void sel_bar(const struct fm_osd *o, unsigned x0, unsigned x1, unsigned y0) { sel_bar_h(o, x0, x1, y0, ROW_H); }

/* The selection bar as a 1px OUTLINE (same cut-corner shape) for a locked/disabled row: focus can land on it
 * but it is not filled, per the design. */
static void sel_outline_h(const struct fm_osd *o, unsigned x0, unsigned x1, unsigned y0, unsigned h)
{
    for (unsigned dy = 0; dy < h; ++dy) {
        unsigned right = x1;
        if (dy < CUT)
            right = x1 - (CUT - dy);
        if (dy == 0 || dy == h - 1) {
            fm_osd_span(o, y0 + dy, x0, right, XC_BONE42);
        } else {
            fm_osd_span(o, y0 + dy, x0, x0 + 1, XC_BONE42);
            fm_osd_span(o, y0 + dy, right - 1, right, XC_BONE42);
        }
    }
}
static void sel_outline(const struct fm_osd *o, unsigned x0, unsigned x1, unsigned y0) { sel_outline_h(o, x0, x1, y0, ROW_H); }

/* The ▲▼ move glyph: an up triangle and a down triangle SIDE BY SIDE (as the two characters read), ~16px wide. */
static void updown(const struct fm_osd *o, int x, int y, uint32_t c)
{
    enum { H = 13, HW = 6 };                      /* sized for the 34px footer key box (was H9 HW4) */
    for (int d = 0; d < H; ++d) {                 /* ▲ up: apex at the top, center x+4.5 */
        int w = d * HW / (H - 1);
        fm_osd_span(o, (unsigned)(y + d), (unsigned)(x + 4 - w), (unsigned)(x + 5 + w), c);
    }
    for (int d = 0; d < H; ++d) {                 /* ▼ down: apex at the bottom, center x+15.5 */
        int w = (H - 1 - d) * HW / (H - 1);
        fm_osd_span(o, (unsigned)(y + d), (unsigned)(x + 19 - w), (unsigned)(x + 20 + w), c);
    }
}

/* A 1px outlined box with ~3px rounded corners (no fill), for the footer key legends. */
static void rbox(const struct fm_osd *o, int x0, int y0, int x1, int y1, uint32_t c)
{
    fm_osd_fill(o, (unsigned)(x0 + 3), (unsigned)y0, (unsigned)(x1 - 3), (unsigned)(y0 + 1), c);        /* top */
    fm_osd_fill(o, (unsigned)(x0 + 3), (unsigned)(y1 - 1), (unsigned)(x1 - 3), (unsigned)y1, c);        /* bottom */
    fm_osd_fill(o, (unsigned)x0, (unsigned)(y0 + 3), (unsigned)(x0 + 1), (unsigned)(y1 - 3), c);        /* left */
    fm_osd_fill(o, (unsigned)(x1 - 1), (unsigned)(y0 + 3), (unsigned)x1, (unsigned)(y1 - 3), c);        /* right */
    fm_osd_fill(o, (unsigned)(x0 + 1), (unsigned)(y0 + 1), (unsigned)(x0 + 2), (unsigned)(y0 + 2), c);  /* corners */
    fm_osd_fill(o, (unsigned)(x1 - 2), (unsigned)(y0 + 1), (unsigned)(x1 - 1), (unsigned)(y0 + 2), c);
    fm_osd_fill(o, (unsigned)(x0 + 1), (unsigned)(y1 - 2), (unsigned)(x0 + 2), (unsigned)(y1 - 1), c);
    fm_osd_fill(o, (unsigned)(x1 - 2), (unsigned)(y1 - 2), (unsigned)(x1 - 1), (unsigned)(y1 - 1), c);
}

/* One footer hint: [key] label. The key sits in a rounded mono box (bone 86% on a 28% outline), the label
 * is Michroma at 42% 7px past the box. `arrows` draws the ▲▼ glyph instead of key text. Returns total width. */
/* Footer hint geometry, scaled ~1.35x (was BH18 PADX6 GAP7 ARROW24 DIAL22 SEP22; fonts mich8/mono10). */
enum { HINT_BH = 34, HINT_PADX = 10, HINT_GAP = 10, HINT_ARROW_W = 42, HINT_DIAL_W = 40, HINT_SEP = 26 };   /* camera font: ~1.4x again */
/* arrows: 0 = text key, 1 = up/down glyph, 2 = command-dial glyph (turn to change). */
static int hint_box_w(const char *key, int arrows)
{
    if (arrows == 1) return HINT_ARROW_W;
    if (arrows == 2) return HINT_DIAL_W;
    return (int)fm_text_width(&fm_font_mono13, key, TRACK) + 2 * HINT_PADX;
}
static int hint_w(const char *key, const char *label, int arrows)
{
    return hint_box_w(key, arrows) + HINT_GAP + (int)fm_text_width(&fm_font_mich11, label, TRACK);
}
static void hint_draw(const struct fm_osd *o, int x, int yt, const char *key, const char *label, int arrows)
{
    int kw = hint_box_w(key, arrows);
    rbox(o, x, yt, x + kw, yt + HINT_BH, XC_BONE28);
    if (arrows == 1)
        updown(o, x + kw / 2 - 12, yt + 10, XC_BONE86);  /* ▲▼ (25px wide, 13px tall) centered in the box */
    else if (arrows == 2)
        fm_glyph_scaled(o, XG_DIAL, x + kw / 2 - 12, yt + 5, XC_BONE86, 2, 1);  /* command-dial glyph, 12px -> 24px */
    else
        fm_text(o, &fm_font_mono13, x + HINT_PADX, yt + 8, key, XC_BONE86, TRACK);   /* camfont caps centred on mono13's */
    fm_text(o, &fm_font_mich11, x + kw + HINT_GAP, yt + 9, label, XC_BONE42, TRACK);  /* camfont caps centred on mich11's */
}

static const char *type_mark(const struct xc_row *r)
{
    switch (r->type) {
    case XC_TOGGLE:  return "OFF";
    case XC_LIST:    return "SELECT";
    case XC_SUBMENU: return ">";
    case XC_ACTION:  return "RUN";
    case XC_BANK:    return "EMPTY";
    default:         return "";
    }
}

/* Destructive-action confirm, drawn over two rows at the focused row: "LABEL ?" + warning, and a CANCEL /
 * CONFIRM button pair in an amber outline. ←→ moves, OK commits the highlighted one. */
static void draw_confirm(const struct fm_osd *o, unsigned ry, const char *label)
{
    /* Compact centered modal: the question and the warning stacked and centered, two short buttons
     * centered as a pair below -- not the old full-width buttons that ran into the frame borders. */
    enum { BTN_H = 34, BTN_W = 176, BTN_GAP = 24, PAD = 14 };
    unsigned by = ry + ROW_PITCH;                                 /* buttons row (below the question) */
    unsigned bot = by + BTN_H + PAD;                              /* frame bottom, with padding under the buttons */
    for (unsigned y = ry; y < bot && y < o->height; ++y)          /* clear the area to graphite */
        fm_osd_span(o, y, COL_W + 8, CR + 12, XC_GRAPHITE);
    fm_osd_frame(o, COL_W + 8, ry, CR + 12, bot, 1, XC_AMBER);

    int cx = (COL_W + 8 + CR + 12) / 2;                           /* dialog center x */
    char q[22]; unsigned k = 0; while (label[k] && k < 18) { q[k] = label[k]; ++k; } q[k++] = '?'; q[k] = 0;
    int qw = (int)fm_text_width(&fm_font_mich12, q, TRACK);
    text(o, &fm_font_mich12, cx - qw / 2, (int)ry + 12, q, XC_BONE);        /* question, centered */
    int ww = (int)fm_text_width(&fm_font_mich10, "CANNOT BE UNDONE", TRACK);
    text(o, &fm_font_mich10, cx - ww / 2, (int)ry + 32, "CANNOT BE UNDONE", XC_AMBER);   /* warning, centered line */

    int lsel = !fm_xc_yes;
    int ax0 = cx - BTN_GAP / 2 - BTN_W, ax1 = cx - BTN_GAP / 2;   /* CANCEL  */
    int cx0 = cx + BTN_GAP / 2, cx1 = cx + BTN_GAP / 2 + BTN_W;   /* CONFIRM */
    if (lsel) sel_bar_h(o, ax0, ax1, by, BTN_H); else sel_outline_h(o, ax0, ax1, by, BTN_H);
    if (!lsel) sel_bar_h(o, cx0, cx1, by, BTN_H); else sel_outline_h(o, cx0, cx1, by, BTN_H);
    int caw = (int)fm_text_width(&fm_font_mich12, "CANCEL", TRACK), cow = (int)fm_text_width(&fm_font_mich12, "CONFIRM", TRACK);
    text(o, &fm_font_mich12, (ax0 + ax1) / 2 - caw / 2, (int)by + 11, "CANCEL", lsel ? XC_INK : XC_BONE56);
    text(o, &fm_font_mich12, (cx0 + cx1) / 2 - cow / 2, (int)by + 11, "CONFIRM", !lsel ? XC_INK : XC_BONE56);
}

/* Draw one row's content in the horizontal span [x0 (selection-bar left) .. xr (content right)] at ry.
 * `compact` (two-column cells) drops the badge for room. Shared by normal, two-column and segmented pages. */
static void draw_cell(const struct fm_osd *o, int x0, int xr, unsigned ry, const struct xc_row *r,
                      unsigned i, int sel, int compact)
{
    const char *val = val_cache[i];
    int lk = val_locked[i];
    uint32_t lc, vc;
    if (sel && !lk) { sel_bar(o, x0, xr + 10, ry); lc = vc = XC_INK; }
    else if (sel)   { sel_outline(o, x0, xr + 10, ry); lc = vc = XC_BONE42; }
    else {
        lc = lk ? XC_BONE42 : XC_BONE; vc = lk ? XC_BONE42 : XC_BONE56;
        fm_osd_fill(o, x0 + 16, ry + ROW_PITCH - 1, xr, ry + ROW_PITCH, XC_HAIR);   /* divider */
    }
    text(o, &fm_font_mich12, x0 + 16, (int)ry + 14, r->label, lc);
    int gx = xr - 12, g = row_glyph(r, val, lk);
    if (g >= 0)
        fm_glyph(o, (enum xc_glyph)g, gx, (int)ry + 17, vc);
    int vr = gx - 10;
    const char *bc = (!lk && !compact && r->type == XC_LIST) ? badge_for(r->setting, val_key[i]) : 0;
    if (val[0] && !(bc && streq(bc, val))) {
        text_r(o, &fm_font_mich12, vr, (int)ry + 14, val, vc);
        vr -= (int)fm_text_width(&fm_font_mich12, val, TRACK) + 8;
    }
    if (bc)
        fm_badge(o, vr - badge_w(bc), (int)ry + 15, bc, sel ? XC_INK : XC_BONE, sel ? XC_BADGE_SEL : XC_BADGE);
}

/* THE Xcape slider widget -- one look for every slider on every page. Horizontal track at line `ty` across
 * [tx0, tx1], `nt` evenly spaced step ticks, the value knob at pixel `vx` (6px wide, cut top-right corner),
 * and -- when `dx >= 0` -- a taller default/origin tick at `dx` with a fill bar between `dx` and `vx`. Callers
 * compute vx/dx (value- or index-based) and pass colours; the geometry here is fixed so faders (tone/NR/etc.)
 * and the AE/ISO/WB BKT sliders render identically. */
static void slider_draw(const struct fm_osd *o, int tx0, int tx1, int ty, int nt, int vx, int dx,
                        uint32_t kc, uint32_t tc, uint32_t dc, uint32_t fc)
{
    int tw = tx1 - tx0, nn = nt > 1 ? nt - 1 : 1;
    fm_osd_fill(o, (unsigned)tx0, (unsigned)ty, (unsigned)tx1, (unsigned)(ty + 1), tc);              /* track */
    for (int s = 0; s < nt; ++s) {                                                                  /* step ticks */
        int tx = tx0 + s * tw / nn;
        fm_osd_fill(o, (unsigned)tx, (unsigned)(ty - 4), (unsigned)(tx + 1), (unsigned)ty, tc);
    }
    if (dx >= 0) {                                                                                  /* default/origin tick */
        fm_osd_fill(o, (unsigned)dx, (unsigned)(ty - 8), (unsigned)(dx + 1), (unsigned)ty, dc);
        if (dx != vx) {                                                                             /* fill default->value */
            int a = dx < vx ? dx : vx, b = dx < vx ? vx : dx;
            fm_osd_fill(o, (unsigned)a, (unsigned)(ty - 1), (unsigned)b, (unsigned)(ty + 2), fc);
        }
    }
    for (int dy = 0; dy < 12; ++dy) {                                                               /* knob: 6px, cut top-right */
        int rx = vx + 3; if (dy < 2) rx -= (2 - dy);
        fm_osd_span(o, (unsigned)(ty - 9 + dy), (unsigned)(vx - 3), (unsigned)rx, kc);
    }
}

/* Draw a FADER row: label (+ changed dot) on the left, the standard in-row slider, then the value box on the
 * right. idx = the stock option index (val_key[i]). */
static void draw_fader_row(const struct fm_osd *o, unsigned ry, const struct xc_row *r, unsigned es, unsigned i, int sel)
{
    const struct fdr *f = fader_of(es);                  /* es = effective setting (segment-aware) */
    if (!f) return;
    if (f->words) {                                      /* discrete choice-label slider (DR PRIORITY etc.) */
        unsigned cn; unsigned pos = fader_wpos(f, es, (unsigned)val_key[i], &cn);
        unsigned vk; const char *vl = xc_choice_at(es, pos, &vk); if (!vl) vl = "";
        int changed = pos != f->dflt;
        int x0 = COL_W + 16;
        uint32_t lc, vc, kc, tc, dc, fc;
        if (sel) { sel_bar(o, (unsigned)x0, CR + 10, ry); lc = vc = kc = fc = tc = dc = XC_INK; }
        else {
            lc = XC_BONE86; vc = kc = changed ? XC_BONE : XC_BONE42; fc = XC_BONE; tc = XC_BONE28; dc = XC_BONE56;
            fm_osd_fill(o, x0 + 16, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR);   /* divider */
        }
        text(o, &fm_font_mich12, CX, (int)ry + 14, r->label, lc);
        enum { WVW = 150, WFW = 150 };                   /* value zone / slider width */
        int fx0 = CR - WVW - 16 - WFW, tx0 = fx0 + 6, tx1 = fx0 + WFW - 6, ty = (int)ry + 25;
        int nn = cn > 1 ? (int)cn - 1 : 1;
        int dx = tx0 + (int)(f->dflt < cn ? f->dflt : 0) * (tx1 - tx0) / nn;   /* default tick index */
        int vx = tx0 + (int)pos * (tx1 - tx0) / nn;                            /* value position */
        slider_draw(o, tx0, tx1, ty, (int)cn, vx, dx, kc, tc, dc, fc);
        text_r(o, &fm_font_mich12, CR, (int)ry + 14, vl, vc);                                        /* value word */
        return;
    }
    int idx = (int)val_key[i];
    if (idx < f->imin || idx >= f->imin + f->n) idx = f->dflt;
    int v10 = fader_val10(f, idx), changed = v10 != 0;
    int x0 = COL_W + 16;
    uint32_t lc, vc, kc, tc, dc, fc;
    if (sel) { sel_bar(o, (unsigned)x0, CR + 10, ry); lc = vc = kc = fc = tc = dc = XC_INK; }
    else {
        lc = XC_BONE86; vc = kc = changed ? XC_BONE : XC_BONE42; fc = XC_BONE; tc = XC_BONE28; dc = XC_BONE56;
        fm_osd_fill(o, x0 + 16, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR);   /* divider */
    }
    text(o, &fm_font_mich12, CX, (int)ry + 14, r->label, lc);
    if (changed && !sel) {                                           /* changed dot after the label */
        int lw = (int)fm_text_width(&fm_font_mich12, r->label, TRACK);
        fm_osd_fill(o, (unsigned)(CX + lw + 8), ry + 15, (unsigned)(CX + lw + 13), ry + 20, XC_BONE);
    }
    enum { FW = 200, VBW = 58 };
    int fx0 = CR - VBW - 16 - FW, tx0 = fx0 + 6, tx1 = fx0 + FW - 6, ty = (int)ry + 25;
    int span = f->max10 - f->min10, tw = tx1 - tx0;
    int dx = tx0 + (0 - f->min10) * tw / span;                     /* default tick (at value 0) */
    int vx = tx0 + (v10 - f->min10) * tw / span;                   /* value position */
    slider_draw(o, tx0, tx1, ty, f->n, vx, dx, kc, tc, dc, fc);
    char vb[8]; fader_label(vb, v10, f->step10);                   /* value box, right-aligned at CR */
    text_r(o, &fm_font_mich12, CR, (int)ry + 14, vb, vc);
}

/* The LCD | EVF segmented control at the top of a segmented page; the active segment on a bone bar. */
/* A recipe C-slot row: the label becomes "C7: FUJI C200" when a recipe is assigned, else just "C7". A filled
 * dot marks the currently-loaded bank; the > glyph shows it opens the picker. */
static void draw_slot_row(const struct fm_osd *o, unsigned ry, const struct xc_row *r, unsigned i, int sel)
{
    char lab[34]; unsigned k = 0;
    for (const char *c = r->label; *c && k < 4; ++c) lab[k++] = *c;        /* "C7" */
    if (i < 7 && recipe_slot_idx[i] >= 0) {
        lab[k++] = ':'; lab[k++] = ' ';
        for (const char *nm = fm_recipe_name((unsigned)recipe_slot_idx[i]); *nm && k < 32; ++nm)
            lab[k++] = (*nm >= 'a' && *nm <= 'z') ? (char)(*nm - 32) : *nm;
    }
    lab[k] = 0;
    int x0 = COL_W + 16;
    uint32_t lc, gc;
    if (sel) { sel_bar(o, (unsigned)x0, CR + 10, ry); lc = gc = XC_INK; }
    else { lc = XC_BONE; gc = XC_BONE56; fm_osd_fill(o, x0 + 16, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR); }
    text(o, &fm_font_mich12, CX, (int)ry + 14, lab, lc);
    int gx = CR - 12;
    if (fm_xc_live && read_opt(222) == i)                                 /* currently-loaded bank: filled dot */
        fm_osd_fill(o, (unsigned)(gx - 24), ry + 18, (unsigned)(gx - 18), ry + 24, sel ? XC_INK : XC_BONE);
    fm_glyph(o, XG_SUB, gx, (int)ry + 17, gc);                            /* opens the picker */
}

/* A LIST setting as the standard slider (origin tick at the left/index 0, fill to the current index). Returns
 * idx. w is the slider width; the widget renders identically to the faders via slider_draw. */
static int mini_slider(const struct fm_osd *o, int x, int y, int w, unsigned setting, unsigned n,
                       uint32_t kc, uint32_t tc, uint32_t dc, uint32_t fc)
{
    int idx = (int)read_opt(setting);
    if (idx < 0 || idx >= (int)n) idx = 0;
    int nn = (int)n > 1 ? (int)n - 1 : 1;
    slider_draw(o, x, x + w, y + 4, (int)n, x + idx * w / nn, x, kc, tc, dc, fc);   /* origin tick at index 0 */
    return idx;
}

/* AE BKT row: FRAMES (setting) and STEP (setting2) as two mini-sliders on one line. Front dial moves FRAMES,
 * rear dial moves STEP (both live). */
static void draw_aebkt_row(const struct fm_osd *o, unsigned ry, const struct xc_row *r, int sel)
{
    int x0 = COL_W + 16;
    uint32_t lc, kc, tc, dc, fc;
    if (sel) { sel_bar(o, (unsigned)x0, CR + 10, ry); lc = kc = tc = dc = fc = XC_INK; }
    else { lc = kc = XC_BONE; tc = XC_BONE28; dc = XC_BONE56; fc = XC_BONE; fm_osd_fill(o, x0 + 16, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR); }
    text(o, &fm_font_mich12, CX, (int)ry + 14, r->label, lc);
    uint32_t sub = sel ? XC_INK : XC_BONE42;
    if (r->setting2) {                                           /* AE BKT: dual FRAMES + STEP sliders */
        int fx = CR - 440, sx = CR - 200;
        text(o, &fm_font_mich8, fx, (int)ry + 3, "FRAMES", sub);
        int fi = mini_slider(o, fx, (int)ry + 22, 86, r->setting, 8, kc, tc, dc, fc);
        text(o, &fm_font_mich12, fx + 98, (int)ry + 14, xc_choice_label(r->setting, (unsigned)fi), lc);
        text(o, &fm_font_mich8, sx, (int)ry + 3, "STEP", sub);
        int si = mini_slider(o, sx, (int)ry + 22, 86, r->setting2, 9, kc, tc, dc, fc);
        text(o, &fm_font_mich12, sx + 98, (int)ry + 14, xc_choice_label(r->setting2, (unsigned)si), lc);
    } else {                                                     /* ISO/WB BKT: one labeled slider (non-linear amounts) */
        int sx = CR - 200, n = (int)xc_choice_count(r->setting);
        int si = mini_slider(o, sx, (int)ry + 22, 86, r->setting, n > 0 ? n : 3, kc, tc, dc, fc);
        text(o, &fm_font_mich12, sx + 98, (int)ry + 14, xc_choice_label(r->setting, (unsigned)si), lc);
    }
}

static void seg_control(const struct fm_osd *o, unsigned y)
{
    static const char *const seg[] = { "LCD", "EVF" };
    enum { SEG_GAP = 10 };
    int x0 = COL_W + 16, bw = (CR - x0 - SEG_GAP) / 2;   /* two equal boxes, SEG_GAP between, flush to both edges */
    for (int s = 0; s < 2; ++s) {
        int sx = x0 + s * (bw + SEG_GAP), cx = sx + bw / 2;   /* text centered in the actual box */
        if ((int)fm_xc_seg == s) {
            fm_osd_fill(o, (unsigned)sx, y, (unsigned)(sx + bw), y + 26, XC_BONE);
            text(o, &fm_font_mich12, cx - (int)fm_text_width(&fm_font_mich12, seg[s], TRACK) / 2, (int)y + 7, seg[s], XC_INK);
        } else {
            fm_osd_frame(o, (unsigned)sx, y, (unsigned)(sx + bw), y + 26, 1, XC_BONE28);
            text(o, &fm_font_mich12, cx - (int)fm_text_width(&fm_font_mich12, seg[s], TRACK) / 2, (int)y + 7, seg[s], XC_BONE56);
        }
    }
}

/* Signed shift value as text: "+2" / "-3" / "0". */
static void sfmt(char *b, int v)
{
    unsigned k = 0;
    if (v > 0) b[k++] = '+'; else if (v < 0) b[k++] = '-';
    int a = v < 0 ? -v : v;
    if (a >= 10) b[k++] = (char)('0' + a / 10);
    b[k++] = (char)('0' + a % 10); b[k] = 0;
}

/* A 6x6 axis chip + its word (Michroma 8), used only by the editor grids. */
static void chip(const struct fm_osd *o, int x, int y, uint32_t c, const char *w)
{
    if (c) fm_osd_fill(o, (unsigned)x, (unsigned)y, (unsigned)(x + 6), (unsigned)(y + 6), c);
    text(o, &fm_font_mich8, x + (c ? 11 : 0), y - 1, w, XC_BONE56);
}
static int chip_w(uint32_t c, const char *w)
{
    return (c ? 11 : 0) + (int)fm_text_width(&fm_font_mich8, w, TRACK);
}

/* 2D shift-grid editor (WB SHIFT / MONO COLOR / COLOR ADJ.): a crosshair plane on the left, a readout column
 * on the right. Drawn into the content pane; the menu frame around it stays. Per research/.../EDITORS-SPEC. */
static void draw_grid_editor(const struct fm_osd *o)
{
    enum { GX = 236, GY = 196, C = 260, CENTER = 130, DX = 540 };
    int cx = GX + CENTER, cy = GY + CENTER;              /* screen pos of value (0,0) */
    int PITCH = 232 / (2 * ed_half);                     /* fill the 232px frame for the editor's +/-half range */
    /* axis label sets per editor: {xneg, xpos, ytop, ybot} = {chip,word} */
    uint32_t xnc, xpc, ytc, ybc; const char *xnw, *xpw, *ytw, *ybw;
    const char *rlab, *blab;                             /* readout group labels */
    if (fm_xc_editor == ED_MONO) {
        xnc = XC_H_COOL; xnw = "COOL"; xpc = XC_H_WARM; xpw = "WARM";
        ytc = XC_H_GREEN; ytw = "GREEN"; ybc = XC_H_MAG; ybw = "MAGENTA";
        rlab = "WC"; blab = "MG";
    } else if (fm_xc_editor == ED_COLORADJ) {
        xnc = 0; xnw = "-R"; xpc = 0; xpw = "+R"; ytc = 0; ytw = "+B"; ybc = 0; ybw = "-B";
        rlab = "R"; blab = "B";
    } else {                                             /* WB SHIFT */
        xnc = XC_H_CYAN; xnw = "CYAN"; xpc = XC_H_RED; xpw = "RED";
        ytc = XC_H_BLUE; ytw = "BLUE"; ybc = XC_H_AMBER; ybw = "AMBER";
        rlab = "R . RED"; blab = "B . BLUE";
    }
    char alr[2] = { rlab[0], 0 }, alb[2] = { blab[0], 0 };   /* axis letters for the WAS/info lines */

    fm_osd_frame(o, GX + 14, GY + 14, GX + 246, GY + 246, 1, XC_HAIR);          /* grid frame */
    fm_osd_fill(o, GX + 14, (unsigned)cy, GX + 246, (unsigned)cy + 1, XC_BONE28);  /* zero axes */
    fm_osd_fill(o, (unsigned)cx, GY + 14, (unsigned)cx + 1, GY + 246, XC_BONE28);
    for (int iy = -ed_half; iy <= ed_half; ++iy)                                /* dot matrix */
        for (int ix = -ed_half; ix <= ed_half; ++ix) {
            int px = cx + PITCH * ix, py = cy - PITCH * iy;
            uint32_t dc = (ix % 3 == 0 && iy % 3 == 0) ? XC_BONE28 : XC_HAIR;
            fm_osd_fill(o, (unsigned)(px - 1), (unsigned)(py - 1), (unsigned)(px + 1), (unsigned)(py + 1), dc);
        }
    int vx = cx + PITCH * ed_x, vy = cy - PITCH * ed_y;
    fm_osd_fill(o, GX + 14, (unsigned)vy, GX + 246, (unsigned)vy + 1, XC_BONE56);   /* crosshair */
    fm_osd_fill(o, (unsigned)vx, GY + 14, (unsigned)vx + 1, GY + 246, XC_BONE56);
    if (ed_x != ed_x0 || ed_y != ed_y0) {                                      /* entry marker (hollow) */
        int ex = cx + PITCH * ed_x0, ey = cy - PITCH * ed_y0;
        fm_osd_frame(o, (unsigned)(ex - 4), (unsigned)(ey - 4), (unsigned)(ex + 5), (unsigned)(ey + 5), 1, XC_BONE56);
    }
    for (int dy = 0; dy < 12; ++dy) {                                           /* cursor: cut-corner square */
        int rx = vx + 6; if (dy < 3) rx -= (3 - dy);
        fm_osd_span(o, (unsigned)(vy - 6 + dy), (unsigned)(vx - 6), (unsigned)rx, XC_BONE);
    }
    int ytop_y = GY + 2;                                                        /* +y chip baseline above the grid */
    if (fm_xc_editor == ED_WBSHIFT) ytop_y -= 14;                               /* WB SHIFT "BLUE" sat too low (camera review) -- raise it */
    chip(o, cx - chip_w(ytc, ytw) / 2, ytop_y, ytc, ytw);                       /* +y above grid */
    chip(o, GX + 14, GY + C, xnc, xnw);                                         /* -x bottom-left */
    chip(o, cx - chip_w(ybc, ybw) / 2, GY + C, ybc, ybw);                       /* -y bottom-middle */
    chip(o, GX + 246 - chip_w(xpc, xpw), GY + C, xpc, xpw);                     /* +x bottom-right */

    /* right readout column */
    char bx[8], by[8]; sfmt(bx, ed_x); sfmt(by, ed_y);
    int ry = GY + 22;
    text(o, &fm_font_mich8, DX, ry, rlab, XC_BONE42);
    text(o, &fm_font_mich8, DX + 130, ry, blab, XC_BONE42);
    text(o, &fm_font_mich30, DX, ry + 14, bx, XC_BONE);
    text(o, &fm_font_mich30, DX + 130, ry + 14, by, XC_BONE);
    char was[24]; unsigned k = 0;
    const char *w0 = "WAS "; while (*w0) was[k++] = *w0++;
    was[k++] = alr[0]; was[k++] = ' '; sfmt(was + k, ed_x0); while (was[k]) ++k;
    was[k++] = ' '; was[k++] = '.'; was[k++] = ' '; was[k++] = alb[0]; was[k++] = ' ';
    sfmt(was + k, ed_y0);
    text(o, &fm_font_mono10, DX, ry + 68, was, XC_BONE42);
    static const char *const il[] = { "REAR DIAL", "FRONT DIAL", "RANGE" };
    char rng[14]; { unsigned n = 0; rng[n++] = '-'; rng[n++] = (char)('0' + ed_half);
        const char *d = " ... +"; while (*d) rng[n++] = *d++; rng[n++] = (char)('0' + ed_half); rng[n] = 0; }
    const char *iv[3]; iv[0] = alr; iv[1] = alb; iv[2] = rng;
    for (int i = 0; i < 3; ++i) {
        int iyy = ry + 98 + i * 32;
        text(o, &fm_font_mich8, DX, iyy, il[i], XC_BONE42);
        text_r(o, &fm_font_mich10, CR, iyy, iv[i], XC_BONE86);
        fm_osd_fill(o, (unsigned)DX, (unsigned)(iyy + 22), CR, (unsigned)(iyy + 23), XC_HAIR);
    }
}

/* Small filled up-triangle marker (kelvin scale current value). */
static void tri_up(const struct fm_osd *o, int cx, int ytop, int h, uint32_t c)
{
    for (int i = 0; i < h; ++i) {
        int half = i * 5 / h;
        fm_osd_span(o, (unsigned)(ytop + i), (unsigned)(cx - half), (unsigned)(cx + half + 1), c);
    }
}

/* Kelvin colour-temperature editor: big value + 2500..10000 scale on the left, preset list + FINE-TUNE
 * (-> WB SHIFT) on the right. Value = full integer (agent: setting 1488). Per EDITORS-SPEC section 5. */
static void draw_kelvin_editor(const struct fm_osd *o)
{
    enum { LCX = 398, RX = 606, SCX = 254, SCW = 300, SCY = 392 };
    static const struct { int k; const char *n; } pre[3] = {{3200, "TUNGSTEN"}, {5600, "DAYLIGHT"}, {6500, "OVERCAST"}};
    char b[24];

    fmt_u(b, (unsigned)ed_k);                                           /* big value + K */
    int kw = (int)fm_text_width(&fm_font_mich46, b, TRACK);
    int kx = LCX - (kw + 10 + 16) / 2;
    text(o, &fm_font_mich46, kx, 214, b, XC_BONE);
    text(o, &fm_font_mich17, kx + kw + 10, 244, "K", XC_BONE56);

    char was[28]; unsigned k = 0; const char *p = "WAS ";               /* was + signed diff */
    while (*p) was[k++] = *p++;
    fmt_u(was + k, (unsigned)ed_k0); while (was[k]) ++k;
    was[k++] = 'K'; was[k++] = ' '; was[k++] = '.'; was[k++] = ' ';
    int diff = ed_k - ed_k0; was[k++] = diff < 0 ? '-' : '+';
    fmt_u(was + k, (unsigned)(diff < 0 ? -diff : diff)); while (was[k]) ++k;
    was[k++] = 'K'; was[k] = 0;
    text(o, &fm_font_mono10, LCX - (int)fm_text_width(&fm_font_mono10, was, TRACK) / 2, 290, was, XC_BONE42);

    fm_osd_fill(o, SCX, SCY, SCX + SCW, SCY + 1, XC_BONE42);             /* scale baseline + ticks */
    for (int kv = 2500; kv <= 10000; kv += 250) {
        int x = SCX + (kv - 2500) * SCW / 7500, th = (kv % 1000 == 0) ? 10 : 7;
        fm_osd_fill(o, (unsigned)x, (unsigned)(SCY - th), (unsigned)(x + 1), (unsigned)SCY, (kv % 1000 == 0) ? XC_BONE56 : XC_BONE28);
    }
    static const struct { int k; const char *l; } lab[5] = {{2500, "2.5K"}, {4000, "4K"}, {6000, "6K"}, {8000, "8K"}, {10000, "10K"}};
    for (int i = 0; i < 5; ++i) {
        int x = SCX + (lab[i].k - 2500) * SCW / 7500;
        text(o, &fm_font_mono9, x - (int)fm_text_width(&fm_font_mono9, lab[i].l, TRACK) / 2, SCY + 6, lab[i].l, XC_BONE42);
    }
    static const struct { int k; const char *l; } ref[2] = {{3200, "TUNGSTEN"}, {5600, "DAYLIGHT"}};
    for (int i = 0; i < 2; ++i) {
        int x = SCX + (ref[i].k - 2500) * SCW / 7500;
        int w = (int)fm_text_width(&fm_font_mich8, ref[i].l, TRACK);   /* TUNGSTEN centred (kept in the panel), DAYLIGHT starts at its tick */
        int lx = i == 0 ? x - w / 2 : x - 4;
        if (lx < COL_W + 16) lx = COL_W + 16;
        text(o, &fm_font_mich8, lx, SCY - 30, ref[i].l, XC_BONE42);
        for (int y = SCY - 20; y < SCY - 10; y += 4) fm_osd_fill(o, (unsigned)x, (unsigned)y, (unsigned)(x + 1), (unsigned)(y + 2), XC_BONE28);
    }
    int ex = SCX + (ed_k0 - 2500) * SCW / 7500;                         /* entry tick (dim) */
    fm_osd_fill(o, (unsigned)ex, (unsigned)(SCY + 1), (unsigned)(ex + 1), (unsigned)(SCY + 4), XC_BONE42);
    int cxp = SCX + (ed_k - 2500) * SCW / 7500;                         /* current marker (bright) */
    fm_osd_fill(o, (unsigned)cxp, (unsigned)(SCY - 16), (unsigned)(cxp + 1), (unsigned)SCY, XC_BONE);
    tri_up(o, cxp, SCY - 22, 7, XC_BONE);

    text(o, &fm_font_mich8, RX, 176, "PRESETS", XC_BONE42);             /* preset list + FINE-TUNE */
    for (int i = 0; i < 4; ++i) {
        int ry = 200 + i * 34, sel = (ed_ksel == i);
        uint32_t lc = sel ? XC_INK : XC_BONE86, vc = sel ? XC_INK : XC_BONE56;
        if (sel) sel_bar_h(o, RX - 12, CR + 10, (unsigned)(ry - 2), 30);   /* 30px: fits the 34px preset pitch */
        if (i < 3) {
            unsigned n = 0; fmt_u(b, (unsigned)pre[i].k); while (b[n]) ++n;
            b[n++] = 'K'; b[n++] = ' '; b[n++] = '.'; b[n++] = ' ';
            const char *q = pre[i].n; while (*q) b[n++] = *q++; b[n] = 0;
            text(o, &fm_font_mich10, RX, ry + 6, b, lc);
        } else {
            text(o, &fm_font_mich10, RX, ry + 6, "FINE-TUNE", lc);
            unsigned n = 0; int sx = read_axis(1758, 9), sy = read_axis(1803, 9);
            b[n++] = 'R'; b[n++] = ' '; b[n++] = sx < 0 ? '-' : '+'; b[n++] = (char)('0' + (sx < 0 ? -sx : sx));
            b[n++] = ' '; b[n++] = '.'; b[n++] = ' ';
            b[n++] = 'B'; b[n++] = ' '; b[n++] = sy < 0 ? '-' : '+'; b[n++] = (char)('0' + (sy < 0 ? -sy : sy)); b[n] = 0;
            int sw = (int)fm_text_width(&fm_font_mich10, b, TRACK);
            text(o, &fm_font_mich10, CR - 20 - sw, ry + 6, b, vc);
            fm_glyph(o, XG_SUB, CR - 14, ry + 9, vc);
        }
        if (i < 3) fm_osd_fill(o, (unsigned)RX, (unsigned)(ry + 28), CR, (unsigned)(ry + 29), XC_HAIR);
    }
    static const char *const il[3] = {"REAR DIAL", "FRONT DIAL", "RANGE"}, *const iv[3] = {"10K", "100K", "2500 - 10000K"};
    for (int i = 0; i < 3; ++i) {
        int iyy = 356 + i * 32;
        text(o, &fm_font_mich8, RX, iyy, il[i], XC_BONE42);
        text_r(o, &fm_font_mich10, CR, iyy, iv[i], XC_BONE86);
        fm_osd_fill(o, (unsigned)RX, (unsigned)(iyy + 22), CR, (unsigned)(iyy + 23), XC_HAIR);
    }
}

/* One SET 6 custom-param row: label on the left, an n-step slider with the value's knob, and the value text
 * (a number, or the ZONE word) on the right. sel puts it on the bone bar. Values come from afc_pv (local). */
static void draw_afc_param(const struct fm_osd *o, unsigned ry, int i, int sel)
{
    const struct afc_param *p = &afc_params[i];
    int v = afc_pv[i]; if (v < 0) v = 0; if (v >= p->n) v = p->n - 1;
    int x0 = COL_W + 16, changed = v != p->dflt;
    uint32_t lc, kc, tc;
    if (sel) { sel_bar(o, (unsigned)x0, CR + 10, ry); lc = kc = tc = XC_INK; }
    else {
        lc = XC_BONE86; kc = changed ? XC_BONE : XC_BONE42; tc = XC_BONE28;
        fm_osd_fill(o, x0 + 16, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR);   /* divider */
    }
    text(o, &fm_font_mich12, CX, (int)ry + 12, p->name, lc);
    enum { VBW = 80 };
    int SW = 200, lw = 0;                          /* slider starts after the widest label (camera font is wider) */
    for (int k = 0; k < 3; ++k) { int w = (int)fm_text_width(&fm_font_mich12, afc_params[k].name, 0); if (w > lw) lw = w; }
    if (CX + lw + 24 > CR - VBW - 16 - SW) SW = CR - VBW - 16 - (CX + lw + 24);
    if (SW < 80) SW = 80;
    int sx0 = CR - VBW - 16 - SW, sy = (int)ry + 16;
    fm_osd_fill(o, (unsigned)sx0, (unsigned)(sy + 4), (unsigned)(sx0 + SW), (unsigned)(sy + 5), tc);   /* track */
    for (int t = 0; t < p->n; ++t) {                                                /* step ticks */
        int tx = sx0 + t * SW / (p->n - 1);
        fm_osd_fill(o, (unsigned)tx, (unsigned)(sy + 1), (unsigned)(tx + 1), (unsigned)(sy + 4), tc);
    }
    int kx = sx0 + v * SW / (p->n - 1);                                             /* cut-corner knob */
    for (int dy = 0; dy < 10; ++dy) { int rr = kx + 3; if (dy < 2) rr -= (2 - dy);
        fm_osd_span(o, (unsigned)(sy - 1 + dy), (unsigned)(kx - 3), (unsigned)rr, kc); }
    if (p->lo && !sel &&                                                            /* scale-end labels, if they fit */
        (int)(fm_text_width(&fm_font_mich8, p->lo, 0) + fm_text_width(&fm_font_mich8, p->hi, 0)) + 12 <= SW) {
        text(o, &fm_font_mich8, sx0, sy + 9, p->lo, XC_BONE42);
        text_r(o, &fm_font_mich8, sx0 + SW, sy + 9, p->hi, XC_BONE42);
    }
    char vb[12];
    if (i == 2) { const char *z = afc_zone[v]; unsigned k = 0; while (z[k]) { vb[k] = z[k]; ++k; } vb[k] = 0; }
    else { vb[0] = (char)('0' + v); vb[1] = 0; }
    text_r(o, &fm_font_mich12, CR, (int)ry + 12, vb, sel ? XC_INK : (changed ? XC_BONE : XC_BONE56));
}

/* AF-C CUSTOM editor: mode 0 is the 6-set selector (setting 1868); mode 1 fine-tunes SET 6's three params.
 * Per the AF-C tracking design; see the afc_sets / afc_params tables above. */
static void draw_afc_editor(const struct fm_osd *o)
{
    if (ed_afc_mode) {                                  /* SET 6: three custom params as slider rows */
        text(o, &fm_font_mich10, CX, ROW_Y0 - 26, "SET 6 . CUSTOM PARAMETERS", XC_BONE42);
        for (int i = 0; i < 3; ++i)
            draw_afc_param(o, ROW_Y0 + (unsigned)i * ROW_PITCH, i, i == ed_afc_prow);
        return;
    }
    for (int i = 0; i < 6; ++i) {                       /* set selector: current cursor on the bone bar */
        unsigned ry = ROW_Y0 + (unsigned)i * ROW_PITCH;
        int sel = i == ed_afc_set;
        int active = fm_xc_live ? ((int)read_opt(1868) == i) : (i == ed_afc_set0);   /* camera's live set */
        uint32_t lc, nc, gc;
        if (sel) { sel_bar(o, COL_W + 16, CR + 10, ry); lc = nc = gc = XC_INK; }
        else {
            lc = XC_BONE; nc = XC_BONE56; gc = XC_BONE42;
            fm_osd_fill(o, COL_W + 32, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR);
        }
        char tag[8]; tag[0] = 'S'; tag[1] = 'E'; tag[2] = 'T'; tag[3] = ' '; tag[4] = (char)('1' + i); tag[5] = 0;
        text(o, &fm_font_mich12, CX, (int)ry + 14, tag, lc);
        int dx = (int)fm_text_width(&fm_font_mich12, "SET 6", 0) + 20;   /* after the tag in whichever font draws it */
        text(o, &fm_font_mich10, CX + (dx > 84 ? dx : 84), (int)ry + 15, afc_sets[i], nc);
        if (active)
            fm_osd_fill(o, (unsigned)(CR - 40), ry + 18, (unsigned)(CR - 34), ry + 24, sel ? XC_INK : XC_BONE);
        if (i == 5)
            fm_glyph(o, XG_SUB, CR - 12, (int)ry + 17, gc);   /* CUSTOM drills into the param sub-page */
    }
}

/* Recipe picker: a scrolling list of the SD-card recipes, the selected one on the bone bar. Opened from a
 * C-slot row in the MY tab; choosing one assigns + saves it to that slot. */
static void draw_recipe_picker(const struct fm_osd *o)
{
    unsigned n = fm_recipe_count();
    if (!n) {
        text(o, &fm_font_mich12, CX, ROW_Y0 + 14, "NO RECIPES ON CARD", XC_BONE56);
        return;
    }
    unsigned sel = (unsigned)fm_xc_rsel;
    unsigned top = sel >= ROWS_VIS ? sel - (ROWS_VIS - 1) : 0;
    for (unsigned i = 0; i < ROWS_VIS && top + i < n; ++i) {
        unsigned ci = top + i, ry = ROW_Y0 + i * ROW_PITCH;
        if (ci == sel) {
            sel_bar(o, COL_W + 16, CR + 10, ry);
            text(o, &fm_font_mich12, CX, (int)ry + 14, fm_recipe_name(ci), XC_INK);
        } else {
            text(o, &fm_font_mich12, CX, (int)ry + 14, fm_recipe_name(ci), XC_BONE);
            fm_osd_fill(o, CX, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR);
        }
    }
}

void fm_xcape_draw(const struct fm_osd *o)
{
    if (!fm_xcape_on || fm_xc_tab >= xc_tabs_n)
        return;
    const struct xc_tab *tab = &xc_tabs[fm_xc_tab];
    unsigned pg = fm_xc_page < tab->pages_n ? fm_xc_page : 0;
    const struct xc_page *page = &tab->pages[pg];

    /* graphite base over the whole plane */
    for (unsigned y = 0; y < o->height; ++y)
        fm_osd_base(o, y, XC_GRAPHITE);

    /* status strip */
    for (unsigned y = 0; y < STRIP_H && y < o->height; ++y)
        fm_osd_span(o, y, 0, o->width, XC_STRIP);
    /* status strip: a single centered XCAPE wordmark. The old STBY / fps / timecode / A42M / battery / BT
     * were decorative placeholders not wired to real state, so they're replaced with the brand mark. */
    {
        enum { WM_TRACK = 5 };                               /* letter-spaced so it reads as a wordmark */
        int ww = (int)fm_text_width(&fm_font_mich12, "MODS", WM_TRACK);
        fm_text(o, &fm_font_mich12, (int)o->width / 2 - ww / 2, 8, "MODS", XC_BONE86, WM_TRACK);
    }

    /* tab column + divider. Active category: a thin 2px bone bar on the left edge + bone text (bone, never
     * amber -- amber is for warnings only). Focus on the settings pane is shown by the row selection bar. */
    fm_osd_fill(o, COL_W, STRIP_H, COL_W + 1, o->height, XC_HAIR);
    for (unsigned i = 0; i < xc_tabs_n; ++i) {
        int ty = TAB_Y0 + (int)i * TAB_PITCH;
        uint32_t tc = (i == fm_xc_tab) ? XC_BONE : XC_BONE42;
        if (i == fm_xc_tab)
            fm_osd_fill(o, 0, (unsigned)ty - 2, 2, (unsigned)ty + 15, XC_BONE);
        if (i < sizeof tab_glyph)
            fm_glyph(o, tab_glyph[i], 16, ty + 3, tc);                 /* tab icon, centered on the text */
        text(o, &fm_font_mich12, COL_TX, ty, xc_tabs[i].name, tc);
    }

    /* breadcrumb: TAB (dim, small) / PAGE (bright, large) [ / SETTING while editing ] */
    const struct xc_row *crow = fm_xc_row < eff_rows(page) ? &page->rows[fm_xc_row] : 0;
    int editing = (fm_xc_edit && crow) || fm_xc_editor || fm_xc_recipe;
    const char *leaf = fm_xc_recipe ? (fm_xc_rslot < (int)page->rows_n ? page->rows[fm_xc_rslot].label : "RECIPE")
                     : fm_xc_editor ? ed_crumb : (crow ? crow->label : "");
    int bx = CX;
    text(o, &fm_font_mich12, bx, CRUMB_Y + 5, tab->name, XC_BONE42);
    bx += (int)fm_text_width(&fm_font_mich12, tab->name, TRACK) + 12;
    text(o, &fm_font_mich12, bx, CRUMB_Y + 5, "/", XC_BONE42);
    bx += 16;
    text(o, &fm_font_mich17, bx, CRUMB_Y, editing ? leaf : page->name, XC_BONE);
    /* page counter, top-right */
    char cnt[12];
    unsigned a = pg + 1, b = tab->pages_n, k = 0;
    cnt[k++] = (char)('0' + (a / 10 % 10)); if (cnt[0] == '0') k = 0;
    cnt[k++] = (char)('0' + a % 10); cnt[k++] = ' '; cnt[k++] = '/'; cnt[k++] = ' ';
    if (b >= 10) cnt[k++] = (char)('0' + b / 10 % 10);
    cnt[k++] = (char)('0' + b % 10); cnt[k] = 0;
    text_r(o, &fm_font_mich12, CR, CRUMB_Y + 5, cnt, XC_BONE56);
    /* named page strip: the category's pages, current one bright + bone underline (hidden while editing).
     * Scrolls so the current page is always visible even when the tab has more pages than fit (e.g. SETUP). */
    if (b > 1) {
        unsigned start = 0;                          /* advance the window start until the current page fits */
        for (;;) {
            int w = CX;
            for (unsigned p = start; p <= pg; ++p)
                w += (int)fm_text_width(&fm_font_mich10, tab->pages[p].name, TRACK) + 26;
            if (w <= CR - 10 || start >= pg)
                break;
            ++start;
        }
        int sx = CX;
        for (unsigned p = start; p < b; ++p) {
            const char *pn = tab->pages[p].name;
            int pw = (int)fm_text_width(&fm_font_mich10, pn, TRACK);
            if (p > pg && sx + pw > CR - 10)         /* keep drawing up to the current page, then stop at the edge */
                break;
            text(o, &fm_font_mich10, sx, PSTRIP_Y, pn, p == pg ? XC_BONE : XC_BONE42);
            if (p == pg)
                fm_osd_fill(o, (unsigned)sx, PSTRIP_Y + 16, (unsigned)(sx + pw), PSTRIP_Y + 18, XC_BONE);
            sx += pw + 26;
        }
    }

    /* rows (refresh live values once per page/tab change, not per frame) */
    if (cache_tab != fm_xc_tab || cache_page != pg) {
        refresh_values(page);
        cache_tab = fm_xc_tab;
        cache_page = pg;
    }
    if (fm_xc_recipe) {
        draw_recipe_picker(o);
    } else if (fm_xc_editor == ED_KELVIN) {
        draw_kelvin_editor(o);
    } else if (fm_xc_editor == ED_AFC) {
        draw_afc_editor(o);
    } else if (fm_xc_editor) {
        draw_grid_editor(o);
    } else if (fm_xc_edit && fm_xc_row < eff_rows(page)) {
        /* list picker (value pane): the current row's choices, 7 at a time, selected one on the bone bar */
        const struct xc_row *er = &page->rows[fm_xc_row];
        unsigned cn = xc_choice_count(er->setting);
        unsigned n = cn ? cn : (er->choices ? er->choices : 1);
        unsigned top = fm_xc_sel >= ROWS_VIS ? fm_xc_sel - (ROWS_VIS - 1) : 0;
        for (unsigned i = 0; i < ROWS_VIS && top + i < n; ++i) {
            unsigned ci = top + i, ry = ROW_Y0 + i * ROW_PITCH, vkey = ci;
            char buf[16]; const char *lbl;
            if (cn) {
                lbl = xc_choice_at(er->setting, ci, &vkey);
                if (!lbl) lbl = "?";
            } else {
                unsigned k = 0; buf[k++]='O'; buf[k++]='P'; buf[k++]='T'; buf[k++]=' ';
                char t[8]; unsigned m = 0, v = ci; do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v);
                while (m) buf[k++] = t[--m]; buf[k] = 0; lbl = buf;
            }
            int av = opt_avail(er->setting, vkey);               /* grey options the camera can't select now */
            if (ci == fm_xc_sel) {
                if (av) {
                    sel_bar(o, COL_W + 16, CR + 10, ry);
                    text(o, &fm_font_mich12, CX, (int)ry + 14, lbl, XC_INK);
                } else {
                    sel_outline(o, COL_W + 16, CR + 10, ry);
                    text(o, &fm_font_mich12, CX, (int)ry + 14, lbl, XC_BONE42);
                }
            } else {
                text(o, &fm_font_mich12, CX, (int)ry + 14, lbl, av ? XC_BONE : XC_BONE42);
                fm_osd_fill(o, CX, ry + ROW_PITCH - 1, CR, ry + ROW_PITCH, XC_HAIR);  /* divider hairline */
            }
        }
    } else if (page->flavor == XP_TWOCOL) {
        /* two settings per grid-row: row i -> column (i&1), grid-row (i>>1). Badges dropped for room. */
        int mid = (COL_W + 16 + CR) / 2;
        for (unsigned i = 0; i < eff_rows(page) && i < ROWS_VIS; ++i) {
            unsigned ry = ROW_Y0 + (i >> 1) * ROW_PITCH;
            int col = i & 1, x0 = col ? mid + 8 : COL_W + 16, xr = col ? CR : mid - 8;
            int sel = fm_xc_focus == FOCUS_ROWS && i == (int)fm_xc_row;
            draw_cell(o, x0, xr, ry, &page->rows[i], i, sel, 1);
        }
    } else {
        unsigned base = ROW_Y0;
        if (page->flavor == XP_SEGMENT) { seg_control(o, ROW_Y0 - 4); base = ROW_Y0 + 44; }  /* LCD|EVF selector */
        for (unsigned i = 0; i < eff_rows(page) && i < ROWS_VIS; ++i) {
            const struct xc_row *rr = &page->rows[i];
            int sel = fm_xc_focus == FOCUS_ROWS && i == (int)fm_xc_row;
            if (rr->type == XC_FADER)
                draw_fader_row(o, base + i * ROW_PITCH, rr, eff_setting(page, rr), i, sel);
            else if (rr->type == XC_AEBKT)
                draw_aebkt_row(o, base + i * ROW_PITCH, rr, sel);
            else if (rr->type == XC_BANK)
                draw_slot_row(o, base + i * ROW_PITCH, rr, i, sel);
            else
                draw_cell(o, COL_W + 16, CR, base + i * ROW_PITCH, rr, i, sel, 0);
        }
    }

    if (fm_xc_confirm && (fm_xc_rsave || fm_xc_bsave)) {                         /* recipe overwrite / bank-save confirm */
        char ov[20]; unsigned k = 0; const char *p = fm_xc_bsave ? "SAVE TO " : "OVERWRITE ";
        while (*p) ov[k++] = *p++;
        const char *sl = fm_xc_rslot < (int)page->rows_n ? page->rows[fm_xc_rslot].label : "SLOT";
        while (*sl && k < 18) ov[k++] = *sl++; ov[k] = 0;
        draw_confirm(o, ROW_Y0 + (fm_xc_bsave ? fm_xc_rslot : 2) * ROW_PITCH, ov);
    } else if (fm_xc_confirm && fm_xc_row < eff_rows(page) && fm_xc_row < ROWS_VIS) {   /* destructive confirm overlay */
        draw_confirm(o, ROW_Y0 + fm_xc_row * ROW_PITCH, page->rows[fm_xc_row].label);
    }

    /* footer hints, right-aligned (ends at CR), 22px between hints. Editor pages use their own key set. */
    int fy = (int)o->height - HINT_BH - 14;             /* row sits ~14px above the bottom */
    if (fm_xc_editor == ED_AFC) {                       /* AF-C: set list vs. custom-param editing */
        struct fhint { const char *k, *l; int a; };
        const struct fhint set_h[3] = { { 0, "MOVE", 1 }, { "OK", "SELECT", 0 }, { "BACK", "CLOSE", 0 } };
        const struct fhint par_h[4] = { { 0, "MOVE", 1 }, { 0, "ADJUST", 2 }, { "Q", "RESET", 0 }, { "BACK", "BACK", 0 } };
        const struct fhint *h = ed_afc_mode ? par_h : set_h;
        int n = ed_afc_mode ? 4 : 3, tot = 0;
        for (int i = 0; i < n; ++i) tot += hint_w(h[i].k, h[i].l, h[i].a) + (i ? HINT_SEP : 0);
        int fx = CR - tot;
        for (int i = 0; i < n; ++i) { hint_draw(o, fx, fy, h[i].k, h[i].l, h[i].a); fx += hint_w(h[i].k, h[i].l, h[i].a) + HINT_SEP; }
    } else if (fm_xc_editor) {
        struct fhint { const char *k, *l; int a; };
        static const struct fhint grid[4] = {
            { 0, "MOVE", 1 }, { "Q", "RESET", 0 }, { "OK", "SET", 0 }, { "BACK", "CANCEL", 0 }
        }, kel[4] = {
            { 0, "ADJUST", 2 }, { 0, "PRESET", 1 }, { "OK", "SET", 0 }, { "BACK", "CANCEL", 0 }
        };
        const struct fhint *h = (fm_xc_editor == ED_KELVIN) ? kel : grid;
        int tot = 0;
        for (int i = 0; i < 4; ++i) tot += hint_w(h[i].k, h[i].l, h[i].a) + (i ? HINT_SEP : 0);
        int fx = CR - tot;
        for (int i = 0; i < 4; ++i) {
            hint_draw(o, fx, fy, h[i].k, h[i].l, h[i].a);
            fx += hint_w(h[i].k, h[i].l, h[i].a) + HINT_SEP;
        }
    } else if (fm_xc_focus == FOCUS_ROWS && crow && (crow->type == XC_FADER || crow->type == XC_AEBKT)) {
        struct fhint { const char *k, *l; int a; };
        const struct fhint h[4] = { {0, "MOVE", 1}, {0, "ADJUST", 2}, {"Q", "DEFAULT", 0}, {"BACK", "CLOSE", 0} };
        int tot = 0;
        for (int i = 0; i < 4; ++i) tot += hint_w(h[i].k, h[i].l, h[i].a) + (i ? HINT_SEP : 0);
        int fx = CR - tot;
        for (int i = 0; i < 4; ++i) { hint_draw(o, fx, fy, h[i].k, h[i].l, h[i].a); fx += hint_w(h[i].k, h[i].l, h[i].a) + HINT_SEP; }
    } else if (fm_xc_focus == FOCUS_ROWS && crow && crow->type == XC_BANK) {   /* C-slot: OK changes recipe, Q saves to the bank */
        struct fhint { const char *k, *l; int a; };
        int has = fm_xc_row < 7 && recipe_slot_idx[fm_xc_row] >= 0;
        struct fhint h[4]; int n = 0;
        h[n++] = (struct fhint){ 0, "MOVE", 1 };
        h[n++] = (struct fhint){ "OK", has ? "CHANGE" : "SET RECIPE", 0 };
        if (has) h[n++] = (struct fhint){ "Q", "SAVE", 0 };
        h[n++] = (struct fhint){ "BACK", "CLOSE", 0 };
        int tot = 0;
        for (int i = 0; i < n; ++i) tot += hint_w(h[i].k, h[i].l, h[i].a) + (i ? HINT_SEP : 0);
        int fx = CR - tot;
        for (int i = 0; i < n; ++i) { hint_draw(o, fx, fy, h[i].k, h[i].l, h[i].a); fx += hint_w(h[i].k, h[i].l, h[i].a) + HINT_SEP; }
    } else {
        int mw = hint_w(0, "MOVE", 1), ow = hint_w("OK", "SELECT", 0), bw = hint_w("BACK", "CLOSE", 0);
        int fx = CR - (mw + HINT_SEP + ow + HINT_SEP + bw);
        hint_draw(o, fx, fy, 0, "MOVE", 1);      fx += mw + HINT_SEP;
        hint_draw(o, fx, fy, "OK", "SELECT", 0); fx += ow + HINT_SEP;
        hint_draw(o, fx, fy, "BACK", "CLOSE", 0);
    }
}

/* ---- navigation + edit (design sections 4 & 5) ---- */
void fm_xcape_input(unsigned key)
{
    if (fm_xc_tab >= xc_tabs_n)
        return;
    const struct xc_tab *tab = &xc_tabs[fm_xc_tab];
    unsigned pg = fm_xc_page < tab->pages_n ? fm_xc_page : 0;
    const struct xc_page *page = &tab->pages[pg];
    const struct xc_row *r = fm_xc_row < eff_rows(page) ? &page->rows[fm_xc_row] : 0;

    /* rear dial adjusts in the kelvin editor and on a focused FADER row (handled below); everywhere else it is
     * plain up/down. */
    int dialrow = r && (r->type == XC_FADER || r->type == XC_AEBKT) && fm_xc_focus == FOCUS_ROWS &&
                  !fm_xc_edit && !fm_xc_editor && !fm_xc_confirm && !fm_xc_recipe;
    int on_fader = dialrow && r->type == XC_FADER;
    int on_aebkt = dialrow && r->type == XC_AEBKT;
    if (fm_xc_editor != ED_KELVIN && !dialrow) {
        if (key == XCK_RDEC) key = XCK_UP;
        else if (key == XCK_RINC) key = XCK_DOWN;
    }

    if (fm_xc_confirm) {                    /* destructive confirm: ←→ pick CANCEL/CONFIRM, OK commits, BACK aborts */
        switch (key) {
        case XCK_LEFT: case XCK_RIGHT: fm_xc_yes = !fm_xc_yes; break;
        case XCK_OK:
            if (fm_xc_yes && fm_xc_rsave) {                  /* recipe: apply LIVE + label the Xcape slot */
                /* The native C1-C7 flash save can't be driven from here: the stock save routes by an
                 * internal active-slot context (ignores the slot arg) and property 222 flips the active
                 * slot asynchronously, so an inline recall+save reverts the live apply (RE 2026-12-01).
                 * So we apply the recipe live (confirmed working) and remember it on the Xcape slot; the
                 * user bakes it into the real bank with the camera's own Edit/Save Custom Setting. */
                /* Live-apply only (known good). The raw-flash native save (recipe_commit_slot) faulted the
                 * firmware, so it is disabled; native persistence goes through the stock Edit/Save screen. */
                recipe_apply_index((unsigned)fm_xc_rsel);
                recipe_slot_idx[fm_xc_rslot] = fm_xc_rsel;     /* label the Xcape C-slot */
                fm_xc_recipe = 0; fm_xc_rsave = 0; cache_tab = 0xffffffffu;
            } else if (fm_xc_yes && fm_xc_bsave) {           /* bank save: write current settings into C(slot+1) + name it */
                if (fm_xc_rslot >= 0 && fm_xc_rslot < 7 && recipe_slot_idx[fm_xc_rslot] >= 0) {
                    recipe_save_native((unsigned)fm_xc_rslot, fm_recipe_name((unsigned)recipe_slot_idx[fm_xc_rslot]));
                    fm_xc_slots_save(recipe_slot_idx);        /* persist the map now the bank is written */
                }
            } else if (fm_xc_yes && r && r->setting == 325) {
                open_screen(0x42d);                          /* FORMAT: hand to the stock confirm (its OK erases) */
            }
            fm_xc_rsave = 0; fm_xc_bsave = 0; fm_xc_confirm = 0; break;
        case XCK_BACK: fm_xc_confirm = 0; fm_xc_rsave = 0; fm_xc_bsave = 0; break;   /* recipe: back to the picker */
        default: break;
        }
        return;
    }

    if (fm_xc_recipe) {                     /* recipe picker: up/down choose, OK -> overwrite confirm, BACK closes */
        unsigned n = fm_recipe_count(); if (!n) n = 1;
        switch (key) {
        case XCK_UP:   fm_xc_rsel = (fm_xc_rsel + (int)n - 1) % (int)n; break;
        case XCK_DOWN: fm_xc_rsel = (fm_xc_rsel + 1) % (int)n; break;
        case XCK_OK:   if (fm_recipe_count()) { fm_xc_confirm = 1; fm_xc_yes = 1; fm_xc_rsave = 1; } break;  /* confirm (pre-set to APPLY) */
        case XCK_BACK: fm_xc_recipe = 0; break;
        default: break;
        }
        return;
    }

    if (fm_xc_editor == ED_KELVIN) {        /* kelvin: <-> +/-10, front dial +/-100, up/down presets, OK writes */
        static const int preset[3] = {3200, 5600, 6500};
        switch (key) {
        case XCK_LEFT: case XCK_RDEC:  ed_k -= 10; break;   /* joystick <- / rear dial L: -10K */
        case XCK_RIGHT: case XCK_RINC: ed_k += 10; break;   /* joystick -> / rear dial R: +10K */
        case XCK_TABPREV: ed_k -= 100; break;               /* front dial: -100K */
        case XCK_TABNEXT: ed_k += 100; break;
        case XCK_UP:   if (ed_ksel < 0) ed_ksel = 3; else if (ed_ksel > 0) --ed_ksel;
                       if (ed_ksel >= 0 && ed_ksel < 3) ed_k = preset[ed_ksel]; break;
        case XCK_DOWN: if (ed_ksel < 3) ++ed_ksel; if (ed_ksel >= 0 && ed_ksel < 3) ed_k = preset[ed_ksel]; break;
        case XCK_OK:
            write_kelvin(ed_k);                             /* always commit the Kelvin value first */
            cache_tab = 0xffffffffu;
            if (ed_ksel == 3) open_editor(1758);            /* FINE-TUNE: then open the WB SHIFT (R/B) grid */
            else fm_xc_editor = ED_NONE;
            break;
        case XCK_BACK: fm_xc_editor = ED_NONE; break;        /* discard */
        default: break;
        }
        if (ed_k < 2500) ed_k = 2500; else if (ed_k > 10000) ed_k = 10000;
        ed_k &= ~1;
        if (key == XCK_LEFT || key == XCK_RIGHT || key == XCK_RDEC || key == XCK_RINC ||
            key == XCK_TABPREV || key == XCK_TABNEXT) {
            ed_ksel = -1;                                    /* dialed a custom value: drop the preset highlight */
            for (int i = 0; i < 3; ++i) if (ed_k == preset[i]) ed_ksel = i;
        }
        return;
    }

    if (fm_xc_editor == ED_AFC) {           /* AF-C CUSTOM: 6-set selector, SET 6 drills into 3 custom params */
        if (!ed_afc_mode) {                 /* choosing a set: up/down pick, OK/RIGHT apply (SET 6 drills in) */
            switch (key) {
            case XCK_UP:   ed_afc_set = (ed_afc_set + 5) % 6; break;
            case XCK_DOWN: ed_afc_set = (ed_afc_set + 1) % 6; break;
            case XCK_OK: case XCK_RIGHT:
                write_opt(1868, (unsigned)ed_afc_set);       /* apply chosen set (stock keys 0..5) */
                cache_tab = 0xffffffffu;
                if (ed_afc_set == 5) { ed_afc_mode = 1; ed_afc_prow = 0; }   /* CUSTOM: open the param page */
                else fm_xc_editor = ED_NONE;
                break;
            case XCK_BACK: fm_xc_editor = ED_NONE; break;    /* discard -> close */
            default: break;
            }
            return;
        }
        {                                   /* SET 6 params: up/down pick, left/right+front dial adjust, Q reset */
            const struct afc_param *p = &afc_params[ed_afc_prow];
            switch (key) {
            case XCK_UP:   ed_afc_prow = (ed_afc_prow + 2) % 3; break;
            case XCK_DOWN: ed_afc_prow = (ed_afc_prow + 1) % 3; break;
            case XCK_LEFT: case XCK_TABPREV:
                if (afc_pv[ed_afc_prow] > 0) {
                    --afc_pv[ed_afc_prow];
                    if (p->setting) write_opt(p->setting, (unsigned)afc_pv[ed_afc_prow]);   /* 0 id -> local only (RE-pending) */
                }
                break;
            case XCK_RIGHT: case XCK_TABNEXT:
                if (afc_pv[ed_afc_prow] < p->n - 1) {
                    ++afc_pv[ed_afc_prow];
                    if (p->setting) write_opt(p->setting, (unsigned)afc_pv[ed_afc_prow]);
                }
                break;
            case XCK_Q:
                for (int i = 0; i < 3; ++i) {
                    afc_pv[i] = afc_params[i].dflt;
                    if (afc_params[i].setting) write_opt(afc_params[i].setting, (unsigned)afc_pv[i]);
                }
                break;
            case XCK_OK:
                for (int i = 0; i < 3; ++i)
                    if (afc_params[i].setting) write_opt(afc_params[i].setting, (unsigned)afc_pv[i]);
                cache_tab = 0xffffffffu; fm_xc_editor = ED_NONE;
                break;
            case XCK_BACK: ed_afc_mode = 0; break;            /* back to the set list */
            default: break;
            }
            return;
        }
    }

    if (fm_xc_editor) {                     /* 2D grid editor: joystick/front-dial move, OK writes both axes, BACK discards */
        switch (key) {
        case XCK_LEFT:    if (ed_x > -ed_half) --ed_x; break;
        case XCK_RIGHT:   if (ed_x <  ed_half) ++ed_x; break;
        case XCK_UP:      if (ed_y <  ed_half) ++ed_y; break;
        case XCK_DOWN:    if (ed_y > -ed_half) --ed_y; break;
        case XCK_TABPREV: if (ed_x > -ed_half) --ed_x; break;   /* front dial -> x */
        case XCK_TABNEXT: if (ed_x <  ed_half) ++ed_x; break;
        case XCK_Q:       ed_x = ed_y = 0; break;         /* reset both axes to centre */
        case XCK_OK:
            if (ed_sx) write_opt(ed_sx, (unsigned)(ed_x + ed_half));   /* -half..+half -> 0..2*half (centre half) */
            if (ed_sy) write_opt(ed_sy, (unsigned)(ed_y + ed_half));
            if (fm_xc_editor == ED_COLORADJ && fm_xc_live) {           /* push to the panel for live effect (agent) */
                unsigned push[3] = { ed_sx == 322 ? 214u : 215u,       /* cmd: 214 LCD / 215 EVF */
                                     (unsigned)(ed_y + ed_half), (unsigned)(ed_x + ed_half) };
                ((void (*)(void *))(uintptr_t)0x2AF1138u)(push);
            }
            cache_tab = 0xffffffffu; fm_xc_editor = ED_NONE;
            break;
        case XCK_BACK: fm_xc_editor = ED_NONE; break;     /* discard, nothing written */
        default: break;
        }
        return;
    }

    if (fm_xc_edit) {                       /* in the list picker: dial/joystick change, OK write, BACK cancel */
        unsigned cn = r ? xc_choice_count(r->setting) : 0;
        unsigned n = cn ? cn : ((r && r->choices) ? r->choices : 1);
        switch (key) {
        case XCK_UP:   case XCK_LEFT:  fm_xc_sel = (fm_xc_sel + n - 1) % n; break;
        case XCK_DOWN: case XCK_RIGHT: fm_xc_sel = (fm_xc_sel + 1) % n; break;
        case XCK_OK: {
            unsigned vkey = fm_xc_sel;                  /* no choices: value key == index */
            if (r && cn) xc_choice_at(r->setting, fm_xc_sel, &vkey);
            if (r && opt_avail(r->setting, vkey)) {     /* unavailable option: ignore, keep the picker open */
                write_opt(r->setting, vkey);
                cache_tab = 0xffffffffu; fm_xc_edit = 0;
                if (r->setting == 1485 && vkey == 6)    /* WHITE BALANCE -> KELVIN (value 6): open the kelvin editor */
                    open_editor(1488);
            }
            break;
        }
        case XCK_BACK: fm_xc_edit = 0; break;    /* cancel, restore */
        default: break;
        }
        return;
    }

    /* LEFT PANE: scrolling the category column. Up/down pick a category; the right pane previews its first
     * page. RIGHT/OK step into the settings; BACK closes Xcape. The command dials also switch categories. */
    if (fm_xc_focus == FOCUS_TABS) {
        switch (key) {
        case XCK_UP:   case XCK_TABPREV: fm_xc_tab = (fm_xc_tab + xc_tabs_n - 1) % xc_tabs_n; fm_xc_page = fm_xc_row = 0; cache_tab = 0xffffffffu; break;
        case XCK_DOWN: case XCK_TABNEXT: fm_xc_tab = (fm_xc_tab + 1) % xc_tabs_n;             fm_xc_page = fm_xc_row = 0; cache_tab = 0xffffffffu; break;
        case XCK_RIGHT: case XCK_OK: fm_xc_focus = FOCUS_ROWS; fm_xc_row = 0; break;   /* into the settings */
        case XCK_BACK: fm_xcape_close(); break;                                        /* top level: close Xcape -> live view */
        default: break;
        }
        return;
    }

    /* RIGHT PANE: the settings list of the focused category. On a two-column page up/down step a grid row
     * (+/-2) and left/right cross columns; on a segmented page left/right switch the LCD|EVF target. */
    /* FADER row: rear/front dial = +/-1 step applied LIVE, Q = reset to default. Up/down/left/right fall through
     * to normal row/page nav. */
    if (on_fader) {
        unsigned es = eff_setting(page, r);                             /* segment-aware (LCD/EVF COLOR) */
        const struct fdr *f = fader_of(es);
        if (f && f->words) {                                            /* word-fader: step through the choice list */
            if (key == XCK_RDEC || key == XCK_RINC || key == XCK_TABPREV || key == XCK_TABNEXT) {
                unsigned cn; unsigned pos = fader_wpos(f, es, read_opt(es), &cn);
                int np = (int)pos + ((key == XCK_RINC || key == XCK_TABNEXT) ? 1 : -1);
                if (np < 0) np = 0; if (np >= (int)cn) np = (int)cn - 1;
                unsigned k; xc_choice_at(es, (unsigned)np, &k);
                write_opt(es, k); cache_tab = 0xffffffffu;
                return;
            }
            if (key == XCK_Q) { unsigned k; xc_choice_at(es, f->dflt, &k); write_opt(es, k); cache_tab = 0xffffffffu; return; }
        }
        if (f && !f->words && (key == XCK_RDEC || key == XCK_RINC || key == XCK_TABPREV || key == XCK_TABNEXT)) {
            int idx = (int)read_opt(es);
            if (idx < f->imin || idx >= f->imin + f->n) idx = f->dflt;
            int d = (key == XCK_RINC || key == XCK_TABNEXT) ? 1 : -1;    /* increase displayed value */
            if (f->desc) d = -d;                                         /* descending index order */
            idx += d;
            if (idx < f->imin) idx = f->imin; if (idx >= f->imin + f->n) idx = f->imin + f->n - 1;
            write_opt(es, (unsigned)idx);                               /* live, like a physical dial */
            cache_tab = 0xffffffffu;
            return;
        }
        if (f && !f->words && key == XCK_Q) { write_opt(es, f->dflt); cache_tab = 0xffffffffu; return; }
    }

    if (on_aebkt) {                                                    /* front dial -> FRAMES, rear dial -> STEP */
        unsigned which = 0, dir = 0;
        unsigned step = r->setting2 ? r->setting2 : r->setting;   /* single-setting BKT: rear dial adjusts the value too */
        if (key == XCK_TABNEXT) { which = r->setting;  dir = 1; }
        else if (key == XCK_TABPREV) { which = r->setting;  dir = 0; }
        else if (key == XCK_RINC) { which = step; dir = 1; }
        else if (key == XCK_RDEC) { which = step; dir = 0; }
        if (which) {
            int n = (int)xc_choice_count(which), idx = (int)read_opt(which);
            if (n < 1) n = 1;
            if (idx < 0 || idx >= n) idx = 0;
            idx += dir ? 1 : -1;
            if (idx < 0) idx = 0; if (idx >= n) idx = n - 1;
            write_opt(which, (unsigned)idx);
            cache_tab = 0xffffffffu;
            return;
        }
    }

    unsigned rn = eff_rows(page) ? eff_rows(page) : 1;
    int twocol = page->flavor == XP_TWOCOL, seg = page->flavor == XP_SEGMENT;
    switch (key) {
    case XCK_UP:
        if (twocol) { if (fm_xc_row >= 2) fm_xc_row -= 2; }
        else fm_xc_row = (fm_xc_row + rn - 1) % rn;
        break;
    case XCK_DOWN:
        if (twocol) { if (fm_xc_row + 2 < rn) fm_xc_row += 2; }
        else fm_xc_row = (fm_xc_row + 1) % rn;
        break;
    case XCK_RIGHT:
        if (seg) {                                                                    /* LCD->EVF, then overflow to next page */
            if (fm_xc_seg == 0) { fm_xc_seg = 1; cache_tab = 0xffffffffu; }
            else if (pg + 1 < tab->pages_n) { fm_xc_page = pg + 1; fm_xc_row = 0; fm_xc_seg = 0; cache_tab = 0xffffffffu; }
        }
        else if (twocol && !(fm_xc_row & 1) && fm_xc_row + 1 < rn) fm_xc_row += 1;    /* left -> right cell */
        else if (pg + 1 < tab->pages_n) { fm_xc_page = pg + 1; fm_xc_row = 0; cache_tab = 0xffffffffu; }
        break;
    case XCK_LEFT:
        if (seg) {                                                                    /* EVF->LCD, then overflow to prev page / tabs */
            if (fm_xc_seg == 1) { fm_xc_seg = 0; cache_tab = 0xffffffffu; }
            else if (pg > 0) { fm_xc_page = pg - 1; fm_xc_row = 0; fm_xc_seg = 0; cache_tab = 0xffffffffu; }
            else fm_xc_focus = FOCUS_TABS;
        }
        else if (twocol && (fm_xc_row & 1)) fm_xc_row -= 1;                           /* right -> left cell */
        else if (pg > 0) { fm_xc_page = pg - 1; fm_xc_row = 0; cache_tab = 0xffffffffu; }
        else fm_xc_focus = FOCUS_TABS;
        break;
    case XCK_BACK:                                       /* prev page; on the first page, back to the categories */
        if (pg > 0) { fm_xc_page = pg - 1; fm_xc_row = 0; cache_tab = 0xffffffffu; }
        else fm_xc_focus = FOCUS_TABS;
        break;
    case XCK_TABPREV: fm_xc_tab = (fm_xc_tab + xc_tabs_n - 1) % xc_tabs_n; fm_xc_page = fm_xc_row = 0; cache_tab = 0xffffffffu; break;
    case XCK_TABNEXT: fm_xc_tab = (fm_xc_tab + 1) % xc_tabs_n;             fm_xc_page = fm_xc_row = 0; cache_tab = 0xffffffffu; break;
    case XCK_Q:                                  /* Q on a C-slot that has a recipe: save it to the real C bank */
        if (r && r->type == XC_BANK && fm_xc_row < 7 && recipe_slot_idx[fm_xc_row] >= 0) {
            fm_xc_rslot = (int)fm_xc_row;
            fm_xc_bsave = 1; fm_xc_confirm = 1; fm_xc_yes = 1;   /* amber "SAVE TO Cn" confirm, pre-set to SAVE */
        }
        break;
    case XCK_OK:
        if (!r || (fm_xc_row < ROWS_VIS && val_locked[fm_xc_row]))
            break;                               /* locked by the camera: OK does nothing */
        if (is_liveview_passthrough(eff_setting(page, r))) {   /* FOCUS AREA / PIXEL SHIFT: let stock own live view */
            liveview_passthrough();
            break;
        }
        if (is_destructive(r->label)) {          /* FORMAT / RESET: open the inline confirm first */
            fm_xc_confirm = 1; fm_xc_yes = 0;
            break;
        }
        if (r->type == XC_EDITOR) {              /* WB SHIFT etc.: open the 2D/kelvin editor */
            open_editor(eff_setting(page, r));    /* segmented COLOR ADJ: LCD (318) vs EVF (317) */
            break;
        }
        if (r->type == XC_BANK) {                /* C-slot: open the recipe picker to assign a recipe to it */
            fm_xc_recipe = 1;
            fm_xc_rslot = (int)fm_xc_row;
            fm_xc_rsel = recipe_slot_idx[fm_xc_row] >= 0 ? recipe_slot_idx[fm_xc_row] : 0;
            break;
        }
        /* Stock sub-screen rows: open the stock screen (Xcape closes). Verified screen ids (agent, sub_116D4F0
         * resolver). FORMAT/SENSOR/PIXEL open CONFIRM screens; DATE/ZONE open their editors directly. */
        if (r->setting == 1104) { open_screen(0x45c); break; }  /* SENSOR CLEAN -> dust-reduction confirm */
        if (r->setting == 272)  { open_screen(0x147); break; }  /* PIXEL MAPPING -> pixel-mapping confirm */
        if (r->type == XC_TOGGLE) {              /* flip immediately (design 3), write the real setting */
            write_opt(r->setting, read_opt(r->setting) ? 0 : 1);
            cache_tab = 0xffffffffu;             /* force value refresh */
        } else if (r->type == XC_LIST && (r->choices || xc_choice_count(r->setting))) {
            unsigned cn = xc_choice_count(r->setting), cur = read_opt(r->setting);
            fm_xc_sel = 0;                               /* open the picker at the current choice */
            if (cn) {
                for (unsigned i = 0; i < cn; ++i) {
                    unsigned kk;
                    xc_choice_at(r->setting, i, &kk);
                    if (kk == (cur & 0xffff)) { fm_xc_sel = i; break; }
                }
            } else if (r->choices) {
                fm_xc_sel = cur % r->choices;
            }
            fm_xc_edit = 1;
        }
        break;                                   /* SUBMENU/ACTION/BANK: wired after choices/drill land */
    default: break;
    }
}

/* While the menu is open we hold Performance (POWER_HIPF, setting 1426) at BOOST (value 2). In ECONOMY/NORMAL
 * the monitor power-save dims the live-view plane (and drops its frame rate) after an idle period -- and that
 * dim is in a display subsystem our idle/timer pokes could not reach. BOOST keeps the monitor fully powered,
 * so it never dims while the menu is up. We save the user's value on open and restore it on close, via the
 * same stock apply path every other setting uses (fault-safe). The trade-off is a brief live-view reinit when
 * the mode changes on open/close. -1 = we did not change it (already BOOST, or not live). */
#define XC_PERF_SETTING 1426u
#define XC_PERF_BOOST   2u
static int fm_xc_perf_saved = -1;

/* ---- takeover layer: the input hook calls these (Phase 2 wiring). open remembers the last tab/page. ---- */
void fm_xcape_open(void)
{
    fm_xcape_on = 1;
    fm_xc_edit = 0;
    fm_xc_focus = FOCUS_TABS;                     /* open on the category column */
    cache_tab = 0xffffffffu;                     /* refresh values on open */
    if (!fm_xc_slots_loaded && fm_recipe_count()) {   /* restore the C-slot -> recipe map once the catalog is up */
        fm_xc_slots_load(recipe_slot_idx);
        fm_xc_slots_loaded = 1;
    }
    /* No Performance BOOST here: changing it shows the camera's BOOST notice and restarts live view, which
     * swallowed the MENU open fired right after (the menu then took several dial presses to appear).
     * fm_keep_awake keeps the monitor up instead. */
}
void fm_xcape_close(void)
{
    fm_xcape_on = 0;
    fm_xc_edit = 0;
    if (fm_xc_live && fm_xc_perf_saved >= 0) {    /* restore Performance if an older build left it changed */
        write_opt(XC_PERF_SETTING, (unsigned)fm_xc_perf_saved);
        fm_xc_perf_saved = -1;
    }
}

/* Physical input hook (menu_hooks.S fm_input_gate). Reads ui_current_event (code @0x25E3760, phase @+8) and
 * drives the menu, consuming handled events by zeroing the code (the stock dispatch then no-ops). Xcape rides
 * on the stock menu being open (CURSOR_ACTIVE @0x23AC1D0): the first MENU press opens the stock menu, we draw
 * over it and intercept nav; a browse-level BACK (and shutter/Record, via their own dispatchers) is passed
 * through so the stock menu closes and Xcape hides with it. Button map per design section 5. */
extern volatile uint32_t fm_osd_frames;   /* osd.c: plane installs seen; 0 until the OSD compositor wakes */

void fm_osd_repaint(void);   /* osd.c */
void fm_osd_repaint_owed(void);

/* Keep the screen awake while navigating Xcape. The stock auto-power-save dims (and eventually powers
 * off) the display after an idle period; any real key normally resets that idle. But because our input
 * hook CONSUMES the key event (ev[0]=0 below), the stock input path never reaches its "user operated"
 * step, so the camera treats active Xcape navigation as idle and dims the screen.
 *
 * sub_2AEE794 is the stock master "an operation happened" notifier -- the single function the input
 * dispatch calls on every real key (20+ call sites, e.g. sub_2977FA0/sub_2978754). It reads the event
 * code from the GLOBAL ui_current_event word at 0x25E3760 (NOT from its arguments: the body never uses
 * a1, and a2 only feeds a tolerant check -- stock callers invoke it with an uninitialised x1), runs the
 * full stock activity bookkeeping and re-arms the idle / display power-save timers for an operation.
 * We reproduce it faithfully by calling it while the REAL key code is still present (hence fm_keep_awake
 * runs BEFORE we zero ev[0]). This is "poke it as if a normal operation happened", using the exact
 * stock function in its natural input-dispatch frame -- fault-safe, no raw stores, no event posting.
 *
 * The first fix (leaf timer re-arms only, run after the event was already zeroed) did NOT stop the dim
 * on-camera, so the three leaves are kept only as a mode-independent backstop after the notifier.
 * Each leaf is no-arg, self-gates on the current mode/settings, and stop-then-starts its UI timer via
 * the stock framework (ui_timer_start 0x2AEC6D0 / ui_timer_stop 0x2AEC7B0):
 *   0x2AEDF5C  auto-power-off timer     (UI timer id 3)
 *   0x2AEE1E8  display power-save timer (UI timer id 6, 15/30/60/120/300 s)
 *   0x2AEE378  no-operation-FPS timer   (UI timer id 0x24)
 *
 * Live only: fm_xc_live is 0 in the emulator (no firmware timer pipeline), so this is skipped there. */
static void fm_keep_awake(void)
{
    if (!fm_xc_live)
        return;
    ((void (*)(uintptr_t, uintptr_t))(uintptr_t)0x2AEE794u)(0, 0);  /* full stock operation notifier (reads live 0x25E3760) */
    ((void (*)(void))(uintptr_t)0x2AEDF5Cu)();   /* backstop: auto-power-off     (id 3)    */
    ((void (*)(void))(uintptr_t)0x2AEE1E8u)();   /* backstop: display power-save (id 6)    */
    ((void (*)(void))(uintptr_t)0x2AEE378u)();   /* backstop: no-operation-FPS   (id 0x24) */
}

void fm_camfont_capture(void);   /* menu.c */
/* Dedicated Xcape access button: input code 0x44 ("CMD2 PUSH"), which on the X-T5 is the FRONT command
 * dial push (camera-tested; the rear push is a different code).
 *   - RAW physical key code, NOT a 0x80xx soft-function. Fn2 (0x804D) was tried as the opener but the Fn
 *     framework re-emits/spuriously fires a soft-function as a BURST, which flipped Xcape on by itself and
 *     left it stuck open (MENU then showed Xcape, no exit) -- the exact reason Fn2 was abandoned. The dial
 *     push is a single clean event per press: no burst, no stuck toggle.
 *   - Distinct from the same dial's ROTATIONS 0x45/0x46 that Xcape uses for tab nav -> no collision.
 *   - Can be set to "None" in the stock FUNCTION (Fn) SETTING. We consume it (ev[0]=0) so no stock action fires.
 * MENU (0x1) is NOT an Xcape opener: when Xcape is closed it passes through and opens the STOCK menu, so the
 * stock menu stays independently reachable. (Inside Xcape, 0x1/0x43 still act as OK.)
 * Open/close is gated on phase 0 (initial press) so a stray repeat can never double-toggle. */
#define XC_OPEN_CODE 0x44u
void fm_input_hook(void)
{
    volatile uint32_t *ev = (volatile uint32_t *)(uintptr_t)0x25E3760u;
    unsigned code = ev[0];
    unsigned phase = *(const volatile uint16_t *)(uintptr_t)0x25E3768u;
    if (fm_xcape_on)
        fm_osd_repaint_owed();                /* a redraw skipped while a frame was in flight: ask again now */
    if (phase == 0x800)                       /* release: ignore */
        return;

    if (!fm_xcape_on) {
        /* OPEN: the dedicated front-dial PUSH (initial press only). Xcape has no live-view surface of its own --
         * it paints through the GUI/menu compositor, which only runs while a menu screen is open. The stock key
         * mapper (fuji_native_menu_dispatch 0x29549a4) turns a key into an OPERATION id written to 0x3B3E896 and
         * then calls the UI action dispatcher sub_29408FC(0x47); MENU/OK is operation 23. That mapper has already
         * consumed the raw key before this hook runs, so rewriting the event word cannot open the menu from a
         * cold boot -- but firing operation 23 ourselves reproduces a physical MENU press exactly, cold. We flag
         * Xcape on first so the registry + fm_osd_draw own that screen. MENU (0x1) with Xcape off is untouched. */
        if (code == XC_OPEN_CODE && phase == 0) {
            fm_xcape_open();
            fm_keep_awake();
            fm_camfont_capture();                 /* menu.c: camera font, once */
            if (fm_xc_live) {                     /* live only: the emulator has no stock UI action tables */
                ev[0] = 0x1;                      /* present MENU to any handler that reads the event word */
                *(volatile uint16_t *)(uintptr_t)0x3B3E896u = 23u;       /* MENU/OK operation id */
                ((void (*)(unsigned))(uintptr_t)0x029408FCu)(0x47u);     /* stock UI action dispatch -> open menu */
            }
            ev[0] = 0;                            /* consume the dial event: stock must not re-process it */
        }
        return;                                   /* MENU and all else fall through to stock */
    }

    unsigned handled = 1;
    switch (code) {
    case XC_OPEN_CODE:                            /* front-dial PUSH while open: close Xcape AND the menu screen */
        if (phase == 0) {
            fm_xcape_close();
            fm_keep_awake();
            if (fm_xc_live) {                     /* fire the real BACK operation (30) so the stock menu closes */
                ev[0] = 0x9;
                *(volatile uint16_t *)(uintptr_t)0x3B3E896u = 30u;       /* BACK operation id */
                ((void (*)(unsigned))(uintptr_t)0x029408FCu)(0x47u);     /* stock UI action dispatch -> close menu */
            }
            ev[0] = 0;
            return;
        }
        handled = 0; break;
    case 0x1: case 0x43: fm_xcape_input(XCK_OK); break;
    case 0x2: case 0x3b: fm_xcape_input(XCK_UP); break;
    case 0x3: case 0x3f: fm_xcape_input(XCK_DOWN); break;
    case 0x4: case 0x41: fm_xcape_input(XCK_LEFT); break;
    case 0x5: case 0x3d: fm_xcape_input(XCK_RIGHT); break;
    case 0x26:           fm_xcape_input(XCK_RDEC); break;      /* CMDL dial L (KEY_CMDL_LEFT) */
    case 0x27:           fm_xcape_input(XCK_RINC); break;      /* CMDL dial R (KEY_CMDL_RIGHT) */
    case 0x45:           fm_xcape_input(XCK_TABPREV); break;   /* CMD2 dial L (KEY_CMD2_LEFT) -- 0x44 is CMD2 PUSH, not a rotation */
    case 0x46:           fm_xcape_input(XCK_TABNEXT); break;   /* CMD2 dial R (KEY_CMD2_RIGHT) */
    case 0x9:            fm_xcape_input(XCK_BACK);              /* DISP/BACK: cancel edit, page/pane back, or close */
                         if (!fm_xcape_on) handled = 0;        /* top-level BACK closed Xcape -> pass BACK so the stock menu closes too */
                         break;
    case 0x2c:           fm_xcape_input(XCK_Q); break;         /* Q: editor reset (favorites/bank-save later) */
    case 0x7: case 0x5f: fm_xcape_close(); handled = 0; break; /* half-shutter / Record: drop to live view (pass through) */
    default: handled = 0; break;
    }
    if (fm_xc_wants_live) {                                    /* FOCUS AREA / PIXEL SHIFT: close the stock menu -> stock live view */
        fm_xc_wants_live = 0;
        fm_keep_awake();
        if (fm_xc_live) {                                     /* fire the real BACK operation (30), as the dial-close path does */
            ev[0] = 0x9;
            *(volatile uint16_t *)(uintptr_t)0x3B3E896u = 30u;       /* BACK operation id */
            ((void (*)(unsigned))(uintptr_t)0x029408FCu)(0x47u);     /* stock UI action dispatch -> close menu */
        }
        ev[0] = 0;
        return;
    }
    if (handled) {
        fm_keep_awake();                                       /* BEFORE consume: the stock notifier reads the live code at 0x25E3760 */
        ev[0] = 0;                                             /* consume */
        fm_osd_repaint();                                      /* draw the change now, not at the next stock frame */
    }
}
