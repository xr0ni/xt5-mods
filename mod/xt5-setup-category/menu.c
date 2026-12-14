/* MOD MENU on X-T5 4.31 (SD card): a SET UP category with the rows of items.c.
 *
 * The SD card image carries the static menu tables: SET UP's moved rows with a "MOD MENU" row ->
 * MOD MENU page (POWER MANAGEMENT header, id 191) -> one sub-category page per fm_categories entry
 * (section 192's header, id 192) -> one leaf per item in that category (index 192, setting
 * FIRST_SETTING + i). A node is a page only when parent->index != index, so the categories use a
 * second section id (192), distinct from MOD MENU's 191. This mod:
 *   - replaces menu_registry_lookup: id 191 answers the SD card page while the cursor is on the page
 *     or one of its leaves (stock resolves pages by id; an id of its own made rows draw once, then
 *     blank);
 *   - text: X-T5's 13 runtime text slots 0x141d..0x1429 (inline UTF-16 RAM entries, "?MSG_..."
 *     placeholders for features X-T5 lacks) are shared by context. 0x1425 always holds "MOD MENU";
 *     item i's label owns one slot; the rest are handed out on every lookup for the texts the
 *     cursor's context shows: each row's current value on the page, or every choice of the leaf
 *     the cursor is in. A choice's record names its slot, so records live in RAM here and are
 *     rewritten with the slots. Any number of texts in all, at most 12 on one screen (the builder
 *     checks the table);
 *   - answers the virtual settings through the gates in menu_hooks.S and keeps the values in
 *     A:\FUJIMOD\XT5MOD.BIN. */
#include <stdbool.h>
#include <stdint.h>
#include "x70mod.h"
#include "items.h"
#include "still_probe.h"
#include "xpan.h"
#include "osd.h"                /* overlay ui_mode log */
#include "recipe.h"
#include "leaks.h"               /* FM_ITEM_GRAIN: recipes drive our grain drawer, not stock grain */
#include "recipe_cat.h"          /* RECIPES catalog (C1-C7 build, step 1): enumerate card recipes */
#include "fm_menu_shadow.h"      /* vendored edit-shadow: runtime SET UP injection (the shadow way) */
#include "trace.h"               /* hang trace + card guard: file I/O is traced, menu card work waits for quiet */

struct menu_registry_row {
    int id;
    int reserved;
    void *node;
};
_Static_assert(sizeof(struct menu_registry_row) == 16, "registry row");

struct menu_node {                    /* XP5 LP64 node, 0x38 bytes */
    int index, kind, setting, rows_per_page;
    uint32_t flags, pad;
    const struct menu_node *parent;
    const void *children, *records;
    uint16_t ordinal;
};

struct menu_record {                  /* XP5 LP64 record, 0x60 bytes */
    uint64_t title;
    uint64_t labels[3];
    uint64_t unused[8];
};
_Static_assert(sizeof(struct menu_record) == 0x60, "record");

extern const struct menu_registry_row menu_registry[];
extern const volatile unsigned char menu_cursor[];

enum { PAGE_ID = MOD_MENU_PAGE_ID, CATEGORY_ID = MOD_MENU_CATEGORY_ID, CURSOR_ACTIVE = 0x1ab8,
       LABEL_CHARS = 27, SETTING_TITLE = 0x35a };

/* SD card image data: the image builder places the page here and checks fm_page against its layout. */
__attribute__((used, retain)) const uintptr_t fm_page = 0x0199d480u;
#define MOD_PAGE ((const struct menu_node *)fm_page)
/* End of the SD card image's menu tables (its runtime word table starts here; the builder checks). */
#define OUR_NODES_END 0x0199df00u

/* Runtime text slots: RAM table 0xbc35f8, 0x42-byte entries, UTF-16 text at +0. */
enum { FIRST_SLOT = 0x141d, SLOTS = 13, MOD_MENU_SLOT = 0x1425 };
#define SLOT_TEXT(id) ((volatile uint16_t *)(0x00bc35f8ul + ((id) - FIRST_SLOT) * 0x42ul))

/* Item i's leaf records (the SD card image's leaves point here): its choices, then the 0xff sentinel. */
struct menu_record leaf_records[SETUP_CATEGORY_ITEMS][FM_MAX_CHOICES + 1];
/* The sub-category pages' records (their nodes point into here): one SETTING record per item naming
 * the item's label slot, then a 0xff sentinel per category. The builder points category c's node at
 * &cat_records[cat_offset(c)]. Static slot refs, filled once. */
struct menu_record cat_records[SETUP_CATEGORY_ITEMS + SETUP_CATEGORY_CATEGORIES];

/* RECIPES picker: each C1..C7 slot has its own leaf node (distinct setting/ordinal so the engine draws
 * the 7 category-page rows by distinct child nodes; a shared node collapses them cursor-dependently).
 * All 7 leaves point at ONE picker_rows/picker_records arena (only one is open at a time). The leaves
 * live in the arena too (the card tables are full) and are baked by the builder (build_card_v8). The mod
 * fills picker_rows (one key per catalog recipe, then the end key) and picker_records at runtime. */
struct menu_row { int32_t key; uint32_t pad; uint64_t child; };
_Static_assert(sizeof(struct menu_row) == 16, "row");
__attribute__((used, retain)) struct menu_row picker_rows[RECIPE_SLOT_FILES + 1];
__attribute__((used, retain)) struct menu_record picker_records[RECIPE_SLOT_FILES + 1];
__attribute__((used, retain)) struct menu_node picker_leaves[RECIPE_SLOTS];   /* filled at runtime */
/* Slot leaf node ordinals (build_card_v8 ORDINALS[RECIPE_SLOT_FIRST..]); BFS-dead, resume never lands. */
static const uint16_t slot_ordinals[RECIPE_SLOTS] = {824};
enum { LEAF_TEMPLATE_ADDR = 0x0187be50u };   /* stock leaf (POWER OFF TEMPERATURE): kind/rpp/flags donor */

static uint32_t values[SETUP_CATEGORY_ITEMS];
static uint32_t settings_read;

static void write_label(unsigned id, const uint16_t *text)
{
    volatile uint16_t *slot = SLOT_TEXT(id);
    unsigned n = 0;
    while (n < LABEL_CHARS && text[n] && slot[n] == text[n])
        ++n;
    if (n == LABEL_CHARS || (!text[n] && !slot[n]))
        return;
    for (unsigned i = 0; i < LABEL_CHARS; ++i) {
        slot[i] = text[i];
        if (!text[i])
            break;
    }
    slot[LABEL_CHARS] = 0;
}

/* Slots in hand-out order: the labels take the first SETUP_CATEGORY_ITEMS. */
static unsigned pool_slot(unsigned k)
{
    unsigned id = FIRST_SLOT + k;
    return id >= MOD_MENU_SLOT ? id + 1 : id;
}

static void set_record(struct menu_record *r, uint64_t text)
{
    r->labels[0] = text;
    r->labels[1] = text;
}

/* The sentinel ends a record table (all 0xff). */
static void seal(struct menu_record *r)
{
    uint64_t *w = (uint64_t *)r;
    if (r->title != ~0ull)
        for (unsigned k = 0; k < sizeof *r / 8; ++k)
            w[k] = ~0ull;
}

/* Category holding global item i, and the item's position within it. */
static unsigned category_of_item(unsigned i, unsigned *position)
{
    for (unsigned c = 0; c < SETUP_CATEGORY_CATEGORIES; ++c)
        if (i - fm_categories[c].first < fm_categories[c].count) {
            if (position)
                *position = i - fm_categories[c].first;
            return c;
        }
    if (position)
        *position = 0;
    return 0;
}

/* First index of cat_records for category c (sum of earlier categories' count + 1 sentinel each). */
static unsigned cat_record_offset(unsigned c)
{
    unsigned off = 0;
    for (unsigned k = 0; k < c; ++k)
        off += fm_categories[k].count + 1;
    return off;
}

static void settings_load(void);
static void settings_save(void);

/* The category pages' records are static (each item row names its label slot); fill them once. */
static bool cat_records_ready;
static void cat_records_fill(void)
{
    if (cat_records_ready)
        return;
    for (unsigned c = 0; c < SETUP_CATEGORY_CATEGORIES; ++c) {
        unsigned off = cat_record_offset(c);
        for (unsigned p = 0; p < fm_categories[c].count; ++p) {
            struct menu_record *r = &cat_records[off + p];
            r->title = SETTING_TITLE;          /* a setting row: label + current value */
            r->labels[0] = 0;
            /* Item label slots start after the category-name slots (0..ncats-1), which the category
             * column shows at the same time as this category's items (two columns, shared slots). */
            r->labels[1] = pool_slot(SETUP_CATEGORY_CATEGORIES + p);
            r->labels[2] = 0;
        }
        seal(&cat_records[off + fm_categories[c].count]);
    }
    cat_records_ready = true;
}

/* Fill the runtime text slots for the cursor's screen: cat < 0 the MOD MENU page (category names);
 * else sub-category `cat`, showing each item's label and its current value (leaf < 0) or, when the
 * cursor is in a leaf, that leaf's choices. A custom text the context does not show names the item's
 * label slot, so no record ever names an empty slot. */
/* ---- RECIPES picker (C1-C7) ---- the catalog is loaded lazily (only when the cursor enters RECIPES,
 * never on a normal menu open) and laid out into the shared picker leaf's arena rows/records. */
/* Stock value-popup layout for the recipe picker: cat nav (slots 0..NCATS-1), then the RECIPES slot
 * labels on the LEFT (RECIPE_LABEL_COLS of them, a window around the open slot) and the recipe picker as
 * a popup on the RIGHT (RECIPE_VIS rows) -- DISJOINT slots, so the list stays drawn and the picker slides
 * in instead of taking the whole screen (black left bar). NCATS + RECIPE_LABEL_COLS + RECIPE_VIS <= 12. */
enum { PICKER_END_KEY = 0x7ffffffe, PICKER_SLOTS = 12, PICKER_VIS = 8,
       RECIPE_LABEL_COLS = 4, RECIPE_VIS = 4, CURSOR_POS = 0xc, CURSOR_TOP = 0x14 };
static struct recipe_catalog recipe_cat_cache;
static bool recipe_cat_ready;
static char slot_file[RECIPE_SLOTS][RECIPE_FNAME_MAX];   /* assigned recipe filename per C-slot ("" = empty) */
unsigned recipe_active_slot;                             /* the C-slot the cursor is on (set by refresh) */
static int picker_open_slot = -1;                        /* slot whose picker the cursor is in, else -1 */
static unsigned picker_hover_row;                        /* the recipe row the cursor is on in that picker */
unsigned fm_commit_n, fm_commit_slot, fm_commit_row, fm_slots_seen;  /* DIAG: commit-on-exit tracing */
void recipe_assign_slot(unsigned slot, unsigned row);    /* defined below; called by commit-on-exit */

unsigned read_file(const char *name, void *buf, unsigned cap);   /* defined below; used by the map load */

static void write_ascii(unsigned id, const char *s)   /* recipe names are ASCII; slots are UTF-16 */
{
    uint16_t u[LABEL_CHARS + 1];
    unsigned n = 0;
    for (; s[n] && n < LABEL_CHARS; ++n) u[n] = (uint8_t)s[n];
    u[n] = 0;
    write_label(id, u);
}

/* The catalog index of a recipe file, or 0 if unassigned / not found. */
static unsigned recipe_index_of(const char *file)
{
    if (file[0])
        for (unsigned i = 0; i < recipe_cat_cache.count && i < RECIPE_SLOT_FILES; ++i) {
            const char *b = recipe_cat_cache.files[i].file;
            unsigned k = 0;
            while (file[k] && file[k] == b[k]) ++k;
            if (!file[k] && !b[k]) return i;
        }
    return 0;
}

/* The display name of an assigned recipe file, looked up in the catalog; NULL if not found. */
static const char *recipe_display_of(const char *file)
{
    for (unsigned i = 0; i < recipe_cat_cache.count && i < RECIPE_SLOT_FILES; ++i) {
        const char *b = recipe_cat_cache.files[i].file;
        unsigned k = 0;
        while (file[k] && file[k] == b[k]) ++k;
        if (!file[k] && !b[k]) return recipe_cat_cache.files[i].display;
    }
    return 0;
}

/* Slot row label: the loaded recipe's name once one is assigned, else the item's own label (LOAD RECIPE). */
static void recipe_slot_label(unsigned id, unsigned slot_idx)
{
    const char *name = slot_file[slot_idx][0] ? recipe_display_of(slot_file[slot_idx]) : 0;
    if (name)
        write_ascii(id, name);
    else
        write_label(id, fm_items[RECIPE_SLOT_FIRST + slot_idx].label);
}

/* Fill the seven arena-resident slot leaf nodes: each gets its own setting (C1..C7) and ordinal so the
 * engine draws the category-page rows as distinct children, all sharing the one picker rows/records. The
 * kind/rows-per-page/flags come from a stock leaf; the parent is the RECIPES category node (MOD_PAGE's
 * last child). Done once before any slot leaf can be reached. */
static bool picker_leaves_ready;
static void picker_leaves_fill(void)
{
    if (picker_leaves_ready)
        return;
    const struct menu_row *page_rows = (const struct menu_row *)MOD_PAGE->children;
    const struct menu_node *cat =
        (const struct menu_node *)(uintptr_t)page_rows[SETUP_CATEGORY_CATEGORIES - 1].child;
    const struct menu_node *tmpl = (const struct menu_node *)(uintptr_t)LEAF_TEMPLATE_ADDR;
    for (unsigned s = 0; s < RECIPE_SLOTS; ++s) {
        struct menu_node *ln = &picker_leaves[s];
        *ln = *tmpl;                          /* kind, rows_per_page, flags from the stock leaf */
        ln->index = CATEGORY_ID;              /* a leaf carries its section's id (192) */
        ln->setting = SETUP_CATEGORY_FIRST_SETTING + RECIPE_SLOT_FIRST + s;
        ln->parent = cat;
        ln->children = picker_rows;
        ln->records = picker_records;
        ln->ordinal = slot_ordinals[s];
    }
    picker_leaves_ready = true;
}

/* Load the catalog once and lay out one picker row per recipe + the end key. Safe on failure: an empty
 * catalog leaves a zero-recipe picker (end key at row 0), never garbage rows. */
static void recipe_slots_prepare(void)
{
    if (recipe_cat_ready)
        return;
    picker_leaves_fill();
    recipe_catalog(&recipe_cat_cache);
    recipe_cat_ready = true;
    /* restore the persisted slot->file map (absent on first use -> all slots empty). */
    static char map[RECIPE_SLOTS * (RECIPE_FNAME_MAX + 1)];
    unsigned mn = read_file("RECIPES.MAP", map, sizeof map), mp = 0;
    for (unsigned s = 0; s < RECIPE_SLOTS; ++s) {
        unsigned fl = 0;
        while (mp < mn && map[mp] != '\n' && map[mp] != '\r') {
            if (fl + 1 < RECIPE_FNAME_MAX) slot_file[s][fl++] = map[mp];
            ++mp;
        }
        slot_file[s][fl] = 0;
        while (mp < mn && (map[mp] == '\n' || map[mp] == '\r')) ++mp;
    }
    unsigned n = recipe_cat_cache.count;
    if (n > RECIPE_SLOT_FILES) n = RECIPE_SLOT_FILES;
    for (unsigned i = 0; i < n; ++i) {
        picker_rows[i].key = (int32_t)i;
        picker_rows[i].pad = 0;
        picker_rows[i].child = 0;
        set_record(&picker_records[i], pool_slot(SETUP_CATEGORY_CATEGORIES + i % PICKER_VIS));
    }
    picker_rows[n].key = PICKER_END_KEY;
    picker_rows[n].pad = 0;
    picker_rows[n].child = 0;
    seal(&picker_records[n]);
}

/* Fill the exactly-visible picker rows with recipe names. The engine shows PICKER_VIS rows starting at
 * the scroll top it persists in menu_cursor+0x14; each visible row gets its own text slot (4..11, past
 * the 4 category-name slots), so the category column is never touched and no two visible rows alias.
 * The clamp keeps the selected row covered even if the read top is ever stale or wrong. */
static void recipe_picker_names(unsigned pos)
{
    unsigned n = recipe_cat_cache.count;
    if (n > RECIPE_SLOT_FILES) n = RECIPE_SLOT_FILES;
    if (!n) return;
    if (pos >= n) pos = n - 1;
    unsigned top = *(const volatile uint32_t *)(menu_cursor + CURSOR_TOP);
    if (top > pos || pos >= top + PICKER_VIS)
        top = pos - pos % PICKER_VIS;
    for (unsigned j = 0; j < PICKER_VIS && top + j < n; ++j) {
        unsigned i = top + j, slot = pool_slot(SETUP_CATEGORY_CATEGORIES + j);
        set_record(&picker_records[i], slot);
        write_ascii(slot, recipe_cat_cache.files[i].display);
    }
}

static void refresh(int cat, int leaf)
{
    settings_load();
    write_label(MOD_MENU_SLOT, u"MOD MENU");
    cat_records_fill();
    enum { NCATS = SETUP_CATEGORY_CATEGORIES };
    /* Commit-on-exit for the recipe picker. The engine never calls APPLY for the arena slot leaves (a
     * selection is shown but not treated as a value commit, so our apply gate never fires). Instead apply
     * the recipe ourselves the moment the cursor leaves a slot's picker, using the row the cursor was on
     * (menu_cursor+CURSOR_POS, the same selected catalog index recipe_picker_names reads). Runs at the top
     * of refresh, so the very call that redraws the category page also updates this slot's label. */
    {
        unsigned here = (cat >= 0 && fm_categories[cat].shared_leaf && leaf >= 0)
                            ? (unsigned)leaf - RECIPE_SLOT_FIRST : RECIPE_SLOTS;
        if (picker_open_slot >= 0 && (unsigned)picker_open_slot != here) {
            int s = picker_open_slot;
            unsigned r = picker_hover_row;
            picker_open_slot = -1;
            fm_commit_slot = (unsigned)s; fm_commit_row = r; ++fm_commit_n;   /* DIAG */
            if (r < recipe_cat_cache.count && r != recipe_index_of(slot_file[s]))
                recipe_assign_slot((unsigned)s, r);     /* apply live IQ + persist the slot->file map */
        }
    }
    if (cat < 0) {                             /* MOD MENU page: just the category names */
        for (unsigned c = 0; c < NCATS; ++c)
            write_label(pool_slot(c), fm_categories[c].name);
        return;
    }
    if (fm_categories[cat].shared_leaf) {      /* RECIPES: slot labels + the shared picker */
        recipe_slots_prepare();                /* lazy, cached: no file I/O on other menus */
        for (unsigned c = 0; c < NCATS; ++c)
            write_label(pool_slot(c), fm_categories[c].name);
        if (leaf >= 0) {                       /* in slot (leaf - C1)'s picker: draw the picker popup in the
            * RIGHT slots only (recipe_picker_names -> slots 8..11). The LEFT slots (C1..C4 labels, 4..7)
            * are never touched, so they stay drawn from the closed render -- the list stays on the left and
            * the picker slides in on the right (stock look). We do NOT repoint any parent records here (that
            * aliased higher slots onto lower ones: changing C7 also changed C3). */
            recipe_active_slot = (unsigned)leaf - RECIPE_SLOT_FIRST;   /* the slot this leaf selects into */
            fm_slots_seen |= 1u << recipe_active_slot;                 /* DIAG: which slot leaves resolve */
            /* On the open transition, seed the shared picker's cursor + scroll to THIS slot's current
             * recipe, so each slot opens on its own value instead of carrying over the last slot's. Only
             * on open (picker_open_slot changed): re-seeding every refresh would freeze the cursor. */
            if (picker_open_slot != (int)recipe_active_slot) {
                unsigned cur = recipe_index_of(slot_file[recipe_active_slot]);
                if (cur < recipe_cat_cache.count) {
                    *(volatile uint32_t *)(uintptr_t)(menu_cursor + CURSOR_POS) = cur;
                    *(volatile uint32_t *)(uintptr_t)(menu_cursor + CURSOR_TOP) = cur - cur % PICKER_VIS;
                }
            }
            picker_open_slot = (int)recipe_active_slot;                /* remember for commit-on-exit */
            unsigned pos = *(const volatile uint32_t *)(menu_cursor + CURSOR_POS);
            if (pos < recipe_cat_cache.count)
                picker_hover_row = pos;                                /* the recipe the cursor is on */
            recipe_picker_names(pos);
        } else {
            /* Category page (no picker): plenty of room, so draw ALL the slot labels at their own slots
             * (row p -> slot NCATS+p) and RESET each row's record there (the open-picker window may have
             * repointed some to the left half). Blank every picker record so no stale catalog value shows. */
            unsigned off = cat_record_offset(cat);
            for (unsigned p = 0; p < fm_categories[cat].count; ++p) {
                unsigned slot = pool_slot(NCATS + p);
                recipe_slot_label(slot, p);
                struct menu_record *r = &cat_records[off + p];
                r->title = SETTING_TITLE; r->labels[0] = 0; r->labels[1] = slot; r->labels[2] = 0;
            }
            for (unsigned i = 0; i <= RECIPE_SLOT_FILES && i < recipe_cat_cache.count; ++i)
                set_record(&picker_records[i], 0);
        }
        return;
    }
    unsigned base = NCATS, first = fm_categories[cat].first, cnt = fm_categories[cat].count;
    bool page = leaf < 0;                       /* category page (cats column shown) vs a value list */

    /* The free slots for value/choice texts, in order. The category page shows the category column
     * (pool_slot 0..NCATS-1) beside the item labels (base + p), so values go after the labels. A value
     * list is two columns (items | choices), with no category column, so its choices may also reuse the
     * category slots. Either way the item-label slots (base..base+cnt-1) are never reused. */
    unsigned slots[SLOTS], nslots = 0;
    unsigned top = SLOTS - 1;                   /* the MOD MENU slot (0x1425) is skipped by pool_slot */
    for (unsigned s = base + cnt; s < top; ++s)
        slots[nslots++] = s;
    if (page)
        for (unsigned c = 0; c < NCATS; ++c)
            write_label(pool_slot(c), fm_categories[c].name);
    else
        for (unsigned s = 0; s < NCATS; ++s)
            slots[nslots++] = s;

    unsigned used = 0;
    for (unsigned p = 0; p < cnt; ++p) {
        unsigned i = first + p;
        const struct fm_item *item = &fm_items[i];
        write_label(pool_slot(base + p), item->label);
        for (unsigned k = 0; k < item->count; ++k) {
            const struct fm_choice *c = &item->choices[k];
            struct menu_record *r = &leaf_records[i][k];
            bool shown = leaf == (int)i || (page && k == values[i]);
            if (c->stock) {
                set_record(r, c->stock);
            } else if (shown && used < nslots) {
                unsigned id = pool_slot(slots[used++]);
                write_label(id, c->text);
                set_record(r, id);
            } else {
                set_record(r, pool_slot(base + p));
            }
        }
        seal(&leaf_records[i][item->count]);
    }
}

static bool menu_open(void)
{
    return *(const volatile uint32_t *)(menu_cursor + CURSOR_ACTIVE) != 0;
}

static void diag_menu(bool open, unsigned flags, int id, const void *caller);
void fm_clock_sync(void);
extern uint32_t fm_clock_rtc_result, fm_clock_syncs;
extern uint64_t fm_clock_hz, fm_clock_ticks;
extern uint32_t fm_halo_status, fm_halo_cells, fm_halo_lit, fm_halo_ticks;
extern volatile uint32_t fm_rehooks, fm_rehook_refused;   /* osd.c: section 5 reload reinstalls */
extern volatile uint32_t fm_grain_ticks[3], fm_grain_rows, fm_grain_runs;
extern volatile uint32_t fm_tone_runs, fm_tone_ticks, fm_merge_runs, fm_merge_ticks;  /* tone.c: split-tone + merged grain+tone (raw cntvct ticks) */
extern volatile uint32_t fm_xpan_dsq, fm_xpan_dsq_ticks;                               /* xpan.c: desqueeze runs + last run ticks */
extern volatile uint32_t fm_lut_status, fm_lut_ready, fm_lut_runs, fm_lut_ticks;
/* og_words.c: OPEN GATE movie capture-window patch (4K now, 6K after). */
int fm_og4k_set(int on);
void fm_og4k_poll(void);
extern volatile uint32_t fm_og4k_on, fm_og4k_applied, fm_og4k_reinstalls;
extern volatile uint32_t fm_og4k_fault_site, fm_og4k_fault_word;
/* og_label.c: the "[4K]3:2" shooting-screen label, part of OPEN GATE 4K (no row of its own). */
int fm_og_label_set(int on);
void fm_og_label_poll(void);
unsigned fm_lut_report(char *buf, unsigned cap);

/* flags: from the SD card loader (diag_menu); 0 with MENU closed. */
/* The cursor's screen: cat < 0 on the MOD MENU page, else the sub-category index; leaf is the item
 * index when the cursor is in a value list, -1 otherwise. A category page is identified by its first
 * child leaf's setting (no node address is hard-coded). Only called with `at` in our node range. */
static int cursor_screen(const struct menu_node *at, int *leaf)
{
    *leaf = -1;
    if (at == MOD_PAGE)
        return -1;
    unsigned i = (unsigned)(at->setting - SETUP_CATEGORY_FIRST_SETTING);
    if (i < SETUP_CATEGORY_ITEMS) {                  /* a leaf */
        *leaf = (int)i;
        return (int)category_of_item(i, 0);
    }
    const struct menu_node *first_leaf =            /* a category page: its first row's leaf */
        *(const struct menu_node *const *)((const unsigned char *)at->children + 8);
    unsigned fi = (unsigned)(first_leaf->setting - SETUP_CATEGORY_FIRST_SETTING);
    return fi < SETUP_CATEGORY_ITEMS ? (int)category_of_item(fi, 0) : -1;
}

/* The category node the cursor is in (its parent when on a leaf), for the id-192 lookup. */
static const struct menu_node *cursor_category(const struct menu_node *at)
{
    if (at == MOD_PAGE)                               /* breadcrumb: the first category */
        return *(const struct menu_node *const *)((const unsigned char *)MOD_PAGE->children + 8);
    unsigned i = (unsigned)(at->setting - SETUP_CATEGORY_FIRST_SETTING);
    return i < SETUP_CATEGORY_ITEMS ? at->parent : at;
}

/* THE SHADOW WAY (lib/menu/edit-shadow): inject the MOD MENU row into SET UP at RUNTIME instead of
 * baking it into the card image. fm_menu_shadow_append copies SET UP's rows + our row into mod RAM;
 * we then point the live SET UP node at the copy (mirrors build_card_v8's build-time SETUP_NODE+0x20/0x28
 * patch, but reversible RAM-only). Idempotent and safe to run while the build-time injection is still
 * active: append returns -1 because row key 2600 already exists, and we skip. When the build-time patch
 * is removed, this takes over. The MOD MENU page (fm_page) and its sub-tree stay as they are for now. */
enum { SETUP_NODE_ADDR = 0x01bc7340u, MOD_MENU_ROW_KEY = 2600, SECTION_RECORD = 0x353 };
static struct fm_menu_shadow setup_shadow;
static unsigned char setup_shadow_arena[2048];   /* SET UP copy: 8 rows*16 + 8 records*0x60 + node < 2KB */
static bool setup_injected;

/* SET UP's original stock child/record tables, saved before the MOD MENU shadow redirect so the settings
 * atlas walks SET UP's stock settings (not our mod-RAM copy). NULL when the redirect did not happen. */
static struct fm_menu_row *atlas_setup_children;
static unsigned char *atlas_setup_records;

static void shadow_inject_setup(void)
{
    if (setup_injected)
        return;
    setup_injected = true;
    struct fm_menu_node *setup = (struct fm_menu_node *)(uintptr_t)SETUP_NODE_ADDR;
    struct fm_menu_row extra = { .key = MOD_MENU_ROW_KEY, .reserved = 0,
                                 .child = (struct fm_menu_node *)(uintptr_t)fm_page };
    unsigned char rec[FM_MENU_RECORD_BYTES] = {0};
    uint64_t *w = (uint64_t *)rec;
    w[0] = SECTION_RECORD;        /* a page-header (SECTION) row */
    w[1] = MOD_MENU_SLOT;         /* names the "MOD MENU" text slot (refresh writes it) */
    setup_shadow.arena = setup_shadow_arena;
    setup_shadow.capacity = sizeof setup_shadow_arena;
    if (fm_menu_shadow_append(&setup_shadow, setup, &extra, rec, 1) == 0) {
        atlas_setup_children = setup->children;   /* stock tables, saved for the atlas before the redirect */
        atlas_setup_records = setup->records;
        struct fm_menu_node *copy = setup_shadow.copy[0];
        setup->children = copy->children;   /* runtime pointer redirect to the mod-RAM copy */
        setup->records = copy->records;
    }
}

void *menu_registry_lookup(int id, unsigned flags)
{
    /* OPEN GATE: re-apply after a section-5 reload. One read when the feature is off. */
    fm_og4k_poll();
    fm_og_label_poll();
    if (!fm_xcape_on) {
        /* Xcape OFF (boot default, and after a close): MENU must open the PURE stock menu -- no MOD MENU
         * category. If a prior Xcape session redirected SET UP to our mod-RAM copy, undo it so SET UP shows
         * its own stock rows again, then answer exactly like the stock registry. The full-screen Xcape
         * overlay (osd.c) is independent of this and stays hidden while fm_xcape_on is 0. */
        if (setup_injected && atlas_setup_children) {
            struct fm_menu_node *setup = (struct fm_menu_node *)(uintptr_t)SETUP_NODE_ADDR;
            setup->children = atlas_setup_children;   /* restore the stock child/record tables */
            setup->records  = atlas_setup_records;
        }
        for (const struct menu_registry_row *row = menu_registry; row->node; ++row)
            if (row->id == id)
                return row->node;
        return 0;
    }
    if (setup_injected && atlas_setup_children) {     /* Xcape on: (re)apply the SET UP redirect undone above */
        struct fm_menu_node *setup = (struct fm_menu_node *)(uintptr_t)SETUP_NODE_ADDR;
        setup->children = setup_shadow.copy[0]->children;
        setup->records  = setup_shadow.copy[0]->records;
    }
    shadow_inject_setup();   /* once: runtime SET UP injection (no-ops while build-time injection active) */
    /* Never read through the cursor before it holds a valid node: stock calls this while MENU reopens
     * (v7..framing_v1d followed at->parent here and MENU went black on every reopen). fm_menu_park
     * walks the cursor out of our nodes on close, so on reopen `at` is on SET UP, not ours. Our card-table
     * nodes lie in [fm_page, OUR_NODES_END); the seven RECIPES slot leaves live in the arena (picker_leaves),
     * so they are ours too. */
    picker_leaves_fill();   /* once: the slot leaves must carry their settings before cursor_screen reads them */
    const struct menu_node *at = *(const struct menu_node *const volatile *)menu_cursor;
    bool ours = ((uintptr_t)at >= fm_page && (uintptr_t)at < OUR_NODES_END) ||
                (at >= picker_leaves && at < picker_leaves + RECIPE_SLOTS);
    bool open = menu_open();
    diag_menu(open, flags, id, __builtin_return_address(0));   /* loader tail-calls: the stock caller */
    if (open) {
        /* Refresh on every lookup with MENU open, as the flat page did: stock draws the MOD MENU page
         * (its category-name rows) while the cursor is still on SET UP, before it is one of ours, so
         * the names must be written then too. The cursor is read only when it is ours (a valid node). */
        int cat = -1, leaf = -1;
        if (ours)
            cat = cursor_screen(at, &leaf);
        refresh(cat, leaf);
    }
    if (ours) {
        if (id == PAGE_ID)
            return (void *)MOD_PAGE;                  /* the top of our tree */
        if (id == CATEGORY_ID)
            return (void *)cursor_category(at);       /* the sub-category the cursor is in */
    }
    for (const struct menu_registry_row *row = menu_registry; row->node; ++row)
        if (row->id == id)
            return row->node;
    return 0;
}
X70_OVERRIDE(menu_registry_lookup);

/* Stock functions by name, generated from firmware/xt5-431/symbols.tsv (type-checked here,
   address defsym'd and byte-hash verified at link by build_mod.py). Includes the fs_* file
   wrappers used below (drive-letter paths, 0 = success). */
#include "api.h"

enum { MODE_READ = 0, MODE_CREATE = 1, SAVED_MAGIC = 0x35584d46 /* "FMX5" */, SAVED_VERSION = 12 };   /* 8: HALATION gains MIST presets; 9: COMPOSE gains ASPECT RATIO (8) + SURROUND VIEW (9), one RECIPE picker (10); 11: HALATION RED/MIST tiers (version 10 files load, remapped); 12: item 18 LUT FILM -> LUT OPACITY (10 and 11 load, item 18 reset) */
struct saved {
    uint32_t magic, version, count;
    uint32_t values[FM_MAX_ITEMS];
};
enum { SAVED_HEADER = 12 };

/* "?:\FUJIMOD\<name>" with drive letter d; the folder alone for a null name. */
static void file_path(char *out, char d, const char *name)
{
    static const char folder[] = ":\\FUJIMOD";
    unsigned n = 0;
    out[n++] = d;
    for (const char *c = folder; *c; ++c)
        out[n++] = *c;
    if (name) {
        out[n++] = '\\';
        for (const char *c = name; *c && n < 46; ++c)   /* fits X:\FUJIMOD\RECIPES\XXXXXXXX.JSN (31) + margin */
            out[n++] = *c;
    }
    out[n] = 0;
}

/* The mods' files live only on the card they boot from, slot 1 = A:. They used to fall back to B: (slot 2),
 * so every missing file (empty LUT slots, RATIO.TXT, ...) was also opened on the second card, the one
 * the camera may be saving photos to (camera runs 6-8 froze with an exFAT card in slot 2). */
#define BOOT_DRIVE 'A'

/* Replace FUJIMOD\<name> on the boot card.
 * Mode 1 (libfuji flags 0x32) adds a directory entry even when the name exists (camera: seven
 * XT5MOD.BIN entries; reads open the first), so every copy is removed first.
 * shortcut: power lost between unlink and write loses the file; write a temp file and rename
 * (fs_path_rename) if that matters. */
void write_file(const char *name, const void *data, unsigned size)   /* non-static: xcape.c INP probe writes too */
{
    for (char d = BOOT_DRIVE; d <= BOOT_DRIVE; ++d) {
        char path[48];
        int fd;
        file_path(path, d, 0);
        fm_fs_mkdir(path);                  /* fails harmlessly when the folder exists */
        file_path(path, d, name);
        for (unsigned n = 0; n < 32 && !fm_fs_unlink(path); ++n)
            ;
        if (fm_fs_open(path, MODE_CREATE, &fd))
            continue;
        unsigned done = 0;
        int failed = fm_fs_write(fd, size, data, &done);
        if (!fm_fs_close(fd) && !failed && done == size)
            return;
    }
}

/* Read FUJIMOD\<name> from the boot card into buf[cap]; returns bytes read, 0 on miss. */
unsigned read_file(const char *name, void *buf, unsigned cap)   /* non-static: recipe_cat.c reads files too */
{
    for (char d = BOOT_DRIVE; d <= BOOT_DRIVE; ++d) {
        char path[48];
        int fd;
        file_path(path, d, name);
        if (fm_fs_open(path, MODE_READ, &fd))
            continue;
        unsigned done = 0;
        int failed = fm_fs_read(fd, cap, buf, &done);
        fm_fs_close(fd);
        if (!failed && done)
            return done;
    }
    return 0;
}

/* RECIPE DRY-RUN (temporary): read FUJIMOD\RECIPE.JSN, set the live image-quality properties from it,
 * NO SAVE (nothing written to any C-slot). Reversible: it changes the current settings like turning the
 * dials. Lets the user verify the field->id->value map on camera before the real slot-write is built.
 * fuji_native_property_write(id, value, flags=0) is the stock property setter (symbols.tsv, 0x11335E4). */
int fuji_native_property_write(unsigned id, int value, int flags);
/* ui_apply_property_option(setting, row): the menu's own "apply the option at this row" (0x2bc8618,
 * not a named symbol so called by absolute address). Tests whether enums can be set by menu row. */
typedef void (*fm_apply_option_fn)(unsigned setting, unsigned row);
uint32_t fm_recipe_status, fm_recipe_writes;    /* for DIAG: 0 idle, 1 applied, 2 file miss, 3 empty */
extern volatile uint32_t fm_xc_live;            /* xcape.c: 1 on camera, 0 in the emulator (no firmware pipeline) */
uint32_t fm_apply_calls, fm_last_apply_set, fm_last_apply_slot, fm_last_apply_row;  /* DIAG: last APPLY seen */

static void fm_recipe_do(const struct prop_write *w)
{
    if (w->kind == 2) {                             /* our grain drawer (0..4); not a camera property */
        if ((unsigned)w->value <= 4)
            values[FM_ITEM_GRAIN] = (unsigned)w->value;
    } else if (w->kind == 1)
        ((fm_apply_option_fn)0x02bc8618ul)(w->id, (unsigned)w->value);
    else
        fuji_native_property_write(w->id, w->value, 0);
}

static void fm_recipe_apply(const struct recipe *r)
{
    /* Film simulation (1699) and WB preset (1485) reset dependent fields when selected, so write them
     * first; the detailed values follow and win. */
    static const unsigned lead[] = { 1699, 1485 };
    for (unsigned p = 0; p < sizeof lead / sizeof lead[0]; ++p)
        for (unsigned i = 0; i < r->count; ++i)
            if (r->writes[i].id == lead[p])
                fm_recipe_do(&r->writes[i]);
    for (unsigned i = 0; i < r->count; ++i)
        if (r->writes[i].id != 1699 && r->writes[i].id != 1485)
            fm_recipe_do(&r->writes[i]);

    /* Reconfigure the live-view preview from the new IQ. The property writes above only update the setting
     * store; the preview pipeline re-reads it on a commit (what the kelvin editor does: sub_132D678(0) ->
     * sub_1329DC4, the "apply current IQ to preview" routine). Without this the look only appears after a
     * power/mode cycle. Camera-only: guarded off in the emulator (no firmware pipeline). */
    if (fm_xc_live)
        ((void (*)(unsigned))(uintptr_t)0x132D678u)(0);
}

/* Apply catalog recipe `row` (a picker selection): read RECIPES\<file> and set the live settings.
 * Bounds-checked; a bad index or unreadable file is a safe no-op. */
void recipe_apply_index(unsigned row)
{
    if (row >= recipe_cat_cache.count || row >= RECIPE_SLOT_FILES)
        return;
    static char buf[RECIPE_FILE_MAX];
    const char *f = recipe_cat_cache.files[row].file;

    if (!f[0]) {                                 /* NONE (row 0): clear the recipe's Exif comment; live IQ kept */
        fm_recipe_exif_set(0, 0);
        fm_recipe_status = 1;
        return;
    }

    /* Read the recipe file. Try the FUJIMOD root first (every other file on the card is there and reads
     * fine), then the RECIPES\ subdir. Subdir reads are used nowhere else and are the suspected failure. */
    unsigned nroot = read_file(f, buf, sizeof buf);
    unsigned n = nroot;
    if (!n) {
        char path[80]; unsigned k = 0;
        const char *pre = RECIPE_SUBDIR;
        for (; pre[k] && k + 1 < sizeof path; ++k) path[k] = pre[k];
        for (unsigned j = 0; f[j] && k + 1 < sizeof path; ++j, ++k) path[k] = f[j];
        path[k] = 0;
        n = read_file(path, buf, sizeof buf);
    }

    struct recipe r;
    int parsed = n ? recipe_parse(buf, n, &r) : -1;
    fm_recipe_status = !n ? 2 : parsed <= 0 ? 3 : 1;
    if (parsed > 0) {
        fm_trace(FM_EV_RECIPE_APPLY, r.count, row);
        fm_recipe_apply(&r);
        fm_trace(FM_EV_RECIPE_APPLY_DONE, r.count, 0);
        fm_recipe_writes = r.count;
        fm_recipe_exif_set(buf, n);              /* recipe_exif.c: this recipe's text in the next shots' Exif UserComment */
    }
}

/* Persist the slot->file map: one filename per line, C1..C7 in order ("" = empty slot). */
static void slot_map_save(void)
{
    return;   /* TEST MODE (user request 2026-11-30): never persist slot selections -- slots start empty
               * each boot and test picks are not saved. Remove this line to restore RECIPES.MAP saving. */
    static char map[RECIPE_SLOTS * (RECIPE_FNAME_MAX + 1)];
    unsigned len = 0;
    for (unsigned s = 0; s < RECIPE_SLOTS; ++s) {
        const char *f = slot_file[s];
        for (unsigned j = 0; f[j] && j < RECIPE_FNAME_MAX && len + 1 < sizeof map; ++j)
            map[len++] = f[j];
        if (len < sizeof map)
            map[len++] = '\n';
    }
    write_file("RECIPES.MAP", map, len);
}

/* A picker selection: assign catalog recipe `row` to C-slot `slot`, apply it live, and persist the map. */
void recipe_assign_slot(unsigned slot, unsigned row)
{
    if (slot >= RECIPE_SLOTS || row >= recipe_cat_cache.count || row >= RECIPE_SLOT_FILES)
        return;
    recipe_apply_index(row);                      /* set the live IQ settings from the recipe */
    const char *f = recipe_cat_cache.files[row].file;
    unsigned j = 0;
    for (; f[j] && j + 1 < RECIPE_FNAME_MAX; ++j)
        slot_file[slot][j] = f[j];
    slot_file[slot][j] = 0;
    slot_map_save();                              /* survives a reboot / card-out+in */
}

/* ---- Xcape recipe selector access (xcape.c): ensure the SD catalog is loaded, then count + display name. ---- */
unsigned fm_recipe_count(void)
{
    if (!recipe_cat_cache.count)
        recipe_catalog(&recipe_cat_cache);
    return recipe_cat_cache.count;
}
const char *fm_recipe_name(unsigned i)
{
    return i < recipe_cat_cache.count ? recipe_cat_cache.files[i].display : "";
}
const char *fm_recipe_file(unsigned i)
{
    return i < recipe_cat_cache.count ? recipe_cat_cache.files[i].file : "";
}

/* Persist the Xcape C1-C7 -> recipe map (by filename) across reboots. idx is int[7], -1 = empty slot. */
void fm_xc_slots_save(const int *idx)
{
    static char buf[7 * (RECIPE_FNAME_MAX + 1)];
    unsigned len = 0;
    for (unsigned s = 0; s < 7; ++s) {
        const char *f = (idx[s] >= 0) ? fm_recipe_file((unsigned)idx[s]) : "-";
        if (!f[0]) f = "-";
        for (unsigned j = 0; f[j] && len + 1 < sizeof buf; ++j) buf[len++] = f[j];
        if (len < sizeof buf) buf[len++] = '\n';
    }
    write_file("XCSLOTS.MAP", buf, len);
}
void fm_xc_slots_load(int *idx)
{
    for (unsigned s = 0; s < 7; ++s) idx[s] = -1;
    static char buf[7 * (RECIPE_FNAME_MAX + 1)];
    unsigned n = read_file("XCSLOTS.MAP", buf, sizeof buf);
    if (!n) return;
    unsigned p = 0, s = 0;
    while (p < n && s < 7) {
        char name[RECIPE_FNAME_MAX]; unsigned k = 0;
        while (p < n && buf[p] != '\n' && buf[p] != '\r') { if (k + 1 < sizeof name) name[k++] = buf[p]; ++p; }
        name[k] = 0;
        while (p < n && (buf[p] == '\n' || buf[p] == '\r')) ++p;
        if (name[0] && name[0] != '-') {
            unsigned ix = recipe_index_of(name);          /* returns 0 on miss, so verify the filename matches */
            const char *f = fm_recipe_file(ix);
            unsigned m = 0; while (name[m] && name[m] == f[m]) ++m;
            if (!name[m] && !f[m]) idx[s] = (int)ix;
        }
        ++s;
    }
}

/* --- Native "Save Custom Setting" of the current settings into bank C(slot+1), naming it `name`. ---
 * SAFE PATH (RE 2026-12-02, memory fujimod-xt5-recipes): this MUST be called from the Xcape INPUT handler,
 * which runs on the stock button-dispatch task -- the same task the stock save (sub_2B22BBC) uses. The
 * earlier reboot was from the OSD/compositor task (wrong task, deadlocked the NVRAM-writer lock). Here we
 * mirror the stock Edit/Save setup (sub_2BA0B94: prime 0x25F6C3C via sub_130C9A8) so sub_11336E8 stages
 * current->bank correctly, then sub_12DA734 commits + names it -- the camera's own locks/flush. Camera-only
 * (fm_xc_live). Writes RBANK.TXT before and after so a hang/reboot still leaves evidence on the card. */
#if FM_DIAG   /* RBANK.TXT bank-recall evidence log -- diagnostic only */
static void bk_num(char *o, unsigned *k, unsigned v) { char t[12]; unsigned m = 0; do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) o[(*k)++] = t[--m]; }
static void bk_str(char *o, unsigned *k, const char *s) { while (*s) o[(*k)++] = *s++; }
#endif

int recipe_save_native(unsigned slot, const char *name)
{
    if (!fm_xc_live || slot >= 7) return 0;
    if (!name) name = "";
#if FM_DIAG
    char d[160]; unsigned k = 0;
    bk_str(d, &k, "bank slot "); bk_num(d, &k, slot);
    bk_str(d, &k, " ctx "); bk_num(d, &k, *(volatile uint32_t *)0x25F6C3Cu);
    bk_str(d, &k, " name "); bk_str(d, &k, name[0] ? name : "-");
    bk_str(d, &k, " ATTEMPT\n"); d[k] = 0;
    write_file("RBANK.TXT", d, k);
#endif

    *(volatile uint32_t *)0x2600598u = slot;                        /* stills edit-target bank (identity-mapped) */
    unsigned v0 = *(volatile uint32_t *)0x25F6C3Cu;                 /* mirror sub_2BA0B94's stage setup */
    if (v0 > 8 && v0 != 10 && v0 != 11) v0 = 4;
    ((void (*)(unsigned))(uintptr_t)0x130C9A8u)(v0);                /* prime live-bank context */
    ((void (*)(void))(uintptr_t)0x11336E8u)();                     /* stage current settings -> bank */
    ((void (*)(const char *))(uintptr_t)0x12DA734u)(name);         /* commit + name the bank */

#if FM_DIAG
    k = 0; bk_str(d, &k, "bank slot "); bk_num(d, &k, slot); bk_str(d, &k, " DONE\n"); d[k] = 0;
    write_file("RBANK.TXT", d, k);
#endif
    return 1;
}

/* Once per boot, on the first value read (menu task, SD card mounted). A failed read keeps the
 * initial values; items the file does not name (an older table) keep theirs too.
 * shortcut: an SD card that is not mounted yet is not retried; retry on an SD card event once the mod
 * has one. */
static void settings_load(void)
{
    if (settings_read)
        return;
    settings_read = 1;
    for (unsigned i = 0; i < SETUP_CATEGORY_ITEMS; ++i)
        values[i] = fm_items[i].initial;
    {   /* FUJIMOD\USBDEBUG.TXT (any content): enable FF80 RAM reads over USB for the hang trace (trace.c). */
        char t[4];
        if (read_file("USBDEBUG.TXT", t, sizeof t))
            fm_trace_log.usb_debug = 1;
    }
    {   /* FUJIMOD\NOALIAS.TXT (any content): no cached plane view, effects read uncached (plane_alias.c A/B). */
        extern volatile uint32_t fm_alias_off;
        char t[4];
        if (read_file("NOALIAS.TXT", t, sizeof t))
            fm_alias_off = 1;
    }
    {   /* FUJIMOD\NOSMP.TXT (any content): every row pass on the still task alone (smp_pool.c A/B). */
        extern volatile uint32_t fm_smp_off;
        char t[4];
        if (read_file("NOSMP.TXT", t, sizeof t))
            fm_smp_off = 1;
    }
    {   /* FUJIMOD\STALL.TXT ("2500"): hook B waits that many ms instead of the effects (still_probe.c test). */
        extern uint32_t fm_stall_ms;
        char t[8];
        unsigned n = read_file("STALL.TXT", t, sizeof t), ms = 0;
        for (unsigned i = 0; i < n && t[i] >= '0' && t[i] <= '9'; ++i)
            ms = ms * 10 + (unsigned)(t[i] - '0');
        fm_stall_ms = ms <= 10000 ? ms : 10000;
    }
    {   /* ASPECT RATIO CUSTOM: FUJIMOD\RATIO.TXT ("2.39:1"); a missing or bad file keeps the default. */
        char t[32];
        uint16_t r[2];
        unsigned n = read_file("RATIO.TXT", t, sizeof t);
        if (n && fm_ratio_parse(t, n, r))
            fm_aspect_custom[0] = r[0], fm_aspect_custom[1] = r[1];
    }
    for (char d = BOOT_DRIVE; d <= BOOT_DRIVE; ++d) {
        char path[32];
        int fd;
        file_path(path, d, "XT5MOD.BIN");
        if (fm_fs_open(path, MODE_READ, &fd))
            continue;
        struct saved s = {0};
        unsigned done = 0;
        /* The file is SAVED_HEADER + 4*SETUP_CATEGORY_ITEMS bytes -- smaller than sizeof(s) (sized for
         * FM_MAX_ITEMS), so this read falls short of the request and fs_file_read reports that as an error.
         * The data is still complete (the file is self-sized by its `count`), so validate by `done`, NOT the
         * return code. Relying on the return aborted every load -> mod items reset to default on each boot
         * even though the save was valid. */
        fm_fs_read(fd, sizeof s, &s, &done);
        fm_fs_close(fd);
        if (done < SAVED_HEADER || s.magic != SAVED_MAGIC || s.version < 10 || s.version > SAVED_VERSION)
            return;
        unsigned n = (done - SAVED_HEADER) / 4;
        /* Version 10 HALATION: 4 RED, 5 MIST, 6 MIST STRONG. Now 4..6 are RED LIGHT/MEDIUM/STRONG (cine.c)
         * and 7, 8 MIST, MIST STRONG: RED stays red, the mists keep their look. */
        if (s.version == 10 && n > FM_ITEM_HALO && (s.values[FM_ITEM_HALO] == 5 || s.values[FM_ITEM_HALO] == 6))
            s.values[FM_ITEM_HALO] += 2;
        if (s.version < 12 && n > FM_ITEM_LUTFILM)      /* a LUT FILM choice is not an opacity */
            s.values[FM_ITEM_LUTFILM] = 0;
        for (unsigned i = 0; i < SETUP_CATEGORY_ITEMS && i < s.count && i < n; ++i)
            if (s.values[i] < fm_items[i].count)
                values[i] = s.values[i];
        break;
    }
    /* A persisted OPEN GATE setting must take effect without the user re-toggling it. This is the one
     * place values[] are final after a load, so apply here. (The words are re-checked later by
     * fm_og4k_poll, because section 5 reloads 21.5-25 s after power-on.) The "[4K]3:2" label is part of
     * open gate, so it is set from the same value rather than having a setting of its own. */
    if (values[FM_ITEM_OG4K]) {
        fm_og4k_set(1);                       /* the label follows the words (held while in MOVIE) */
    } else {
        fm_og_label_set(0);               /* a saved OFF must undo the RAM default */
    }
}

/* XMOD menu Q -> "All effects off": every effect row to its Off value (0), one settings write. The LOAD
 * RECIPE picker row (11) and OPEN GATE (a video capture mode) are not effects and are left alone; the camera's own settings are not touched,
 * and the custom ratio in RATIO.TXT is kept for the next time Custom is picked. */
void fm_items_all_off(void)
{
    settings_load();
    unsigned changed = 0;
    for (unsigned i = 0; i < SETUP_CATEGORY_ITEMS; ++i)
        if (i != 11 && i != FM_ITEM_OG4K && values[i])   /* OPEN GATE is a video mode, not an effect: kept */
            values[i] = 0, changed = 1;
    if (changed)
        settings_save();
    fm_lut_select(0);
}

/* ASPECT RATIO CUSTOM: write the ratio as text, so it can also be set from a computer. */
void fm_ratio_save(void)
{
    if (fm_card_busy()) {
        fm_card_defer(FM_CARD_RATIO);
        return;
    }
    char t[16];
    unsigned n = fm_ratio_format(t, fm_aspect_custom[0], fm_aspect_custom[1]);
    t[n++] = '\r', t[n++] = '\n';
    write_file("RATIO.TXT", t, n);
}

static void settings_save(void)
{
    if (fm_card_busy()) {                     /* a still is being saved: write once the card is quiet */
        fm_card_defer(FM_CARD_SETTINGS);
        return;
    }
    struct saved s = {SAVED_MAGIC, SAVED_VERSION, SETUP_CATEGORY_ITEMS, {0}};
    for (unsigned i = 0; i < SETUP_CATEGORY_ITEMS; ++i)
        s.values[i] = values[i];
    write_file("XT5MOD.BIN", &s, SAVED_HEADER + 4 * SETUP_CATEGORY_ITEMS);
}

/* Diagnostics (framing_v1: after leaving MENU with a half-press, the next MENU open goes black;
 * leaving with BACK is fine). FUJIMOD\DIAG.TXT gets three lines per MENU session, at its 1st, 8th
 * and 32nd lookup with MENU open, each written before that lookup uses any mod table:
 *   session.lookup id I caller A cursor C depth D closed N frames N flags F value V
 * A session starts at the first lookup with MENU open after MENU was seen closed, by a lookup or by
 * the OSD hook (fm_osd_closed_frames: planes converted with the MENU flag clear), since a half-press
 * exit may close MENU without any lookup. The last line written shows how far a session got. */
extern volatile uint32_t fm_osd_frames, fm_osd_closed_frames;
volatile uint32_t fm_menu_parks;

#ifndef FM_DIAG
#define FM_DIAG 0        /* 1 = compile the on-card DIAG/ATLAS/RBANK diagnostic subsystem (build with XCAPE_DIAG=1) */
#endif

enum { CURSOR_DEPTH = 0x1a34 };   /* cursor depth field, used by the input handler (production); CURSOR_ACTIVE: above */

/* Menu-session tracking. Kept even when diagnostics are compiled out (FM_DIAG=0) so diag_menu still fires
 * fm_clock_sync (RTC for datestamp) and the RAW sidecar flush once per MENU session. */
static uint32_t diag_closed;
static bool diag_active;

#if FM_DIAG
enum { DIAG_BYTES = 8192 };
static char diag_text[DIAG_BYTES];
static unsigned diag_length, diag_sessions, diag_lookups;

static void put(const char *text)
{
    while (*text && diag_length < DIAG_BYTES)
        diag_text[diag_length++] = *text++;
}

static void put_number(uint64_t value, unsigned base)
{
    char digits[21];
    unsigned n = 0;
    do {
        digits[n++] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value);
    while (n && diag_length < DIAG_BYTES)
        diag_text[diag_length++] = digits[--n];
}

/* Keep the newest lines: drop the oldest half when full. */
static void diag_room(void)
{
    if (diag_length <= DIAG_BYTES - 96)
        return;
    unsigned keep = DIAG_BYTES / 2, from = diag_length - keep;
    while (from < diag_length && diag_text[from - 1] != '\n')
        ++from;
    unsigned n = diag_length - from;
    for (unsigned i = 0; i < n; ++i)
        diag_text[i] = diag_text[from + i];
    diag_length = n;
}

static void diag_tail(const void *caller)
{
    put(" c"), put_number((uintptr_t)caller, 16);
    put(" n"), put_number(*(const volatile uint64_t *)menu_cursor, 16);
    put(" d"), put_number(*(const volatile uint32_t *)(menu_cursor + CURSOR_DEPTH), 10);
    put(" a"), put_number(*(const volatile uint32_t *)(menu_cursor + CURSOR_ACTIVE), 10);
    put("\r\n");
}

/* Still probe entries recorded since the last MENU open (still_probe.c), one line each:
 *   P<site> #<sequence> c<component> i<index> <16 descriptor words, hex> */
extern volatile uint32_t fm_leaks_ticks[4], fm_leaks_rows, fm_leaks_timer_hz, fm_leaks_runs;

/* Latest LIGHT LEAKS run in microseconds: T runs rows plan civac apply cvac. */
static void diag_timing(void)
{
    uint32_t hz = fm_leaks_timer_hz;
    if (!fm_leaks_runs || !hz)
        return;
    diag_room();
    put("T runs "), put_number(fm_leaks_runs, 10), put(" rows "), put_number(fm_leaks_rows, 10);
    put(" us");
    for (unsigned i = 0; i < 4; ++i)
        put(" "), put_number((uint64_t)fm_leaks_ticks[i] * 1000000u / hz, 10);
    put("\r\n");
}

/* ASPECT RATIO (xpan.c), one line per MENU session once a still went through hook A:
 *   X crops <n> lookups <n> letterboxes <n> refused <reason> last <w> <h> <left> <top> <crop w> <crop h> exif ...
 * reason: 0 none, 1 OFF, 2 not a stock 3:2 L/M/S plane, 3 plane layout, 4 lookup code not as expected. */
/* ui_mode changes at converted OSD planes (osd.c), oldest first, when new ones arrived:
 *   M skipped <planes not drawn on> <plane>:<current>/<previous>/<pending> ...  (3 REC, 4 PLAY, 5/6 SETUP) */
static void diag_modes(void)
{
    static uint32_t shown;
    uint32_t n = fm_osd_mode_changes;
    if (n == shown)
        return;
    uint32_t first = n - shown > 16 ? n - 16 : shown;
    shown = n;
    diag_room();
    put("M skipped "), put_number(fm_osd_skipped_frames, 10);
    for (uint32_t i = first; i < n; ++i) {
        const volatile uint32_t *e = fm_osd_mode_log[i % 16];
        put(" "), put_number(e[0], 10), put(":"), put_number(e[1], 10), put("/"), put_number(e[2], 10);
        put("/"), put_number(e[3], 10);
    }
    put("\r\n");
}

static void diag_xpan(void)
{
    static uint32_t shown = ~0u;
    uint32_t seen = fm_xpan_crops + fm_xpan_letterboxes + fm_xpan_exif_patched + fm_xpan_refused * 0x10000u + fm_still_count;
    if (seen == shown || !fm_still_count)
        return;
    shown = seen;
    diag_room();
    put("X crops "), put_number(fm_xpan_crops, 10), put(" dsq "), put_number(fm_xpan_dsq, 10);
    put(" lookups "), put_number(fm_xpan_lookups, 10);
    put(" letterboxes "), put_number(fm_xpan_letterboxes, 10), put(" refused "), put_number(fm_xpan_refused, 10);
    put(" last");
    for (unsigned i = 0; i < 6; ++i)
        put(" "), put_number(fm_xpan_last[i], 10);
    put(" exif "), put_number(fm_xpan_exif_patched, 10), put(" result "), put_number(fm_xpan_exif[0], 10);
    put(" at "), put_number(fm_xpan_exif[1], 16), put(" found "), put_number(fm_xpan_exif[2], 10);
    put(" "), put_number(fm_xpan_exif[3], 10);
    put("\r\n");
}

static void diag_still(void)
{
    static uint32_t logged;
    uint32_t count = fm_still_count;
    if (count - logged > FM_STILL_RING)
        logged = count - FM_STILL_RING;
    for (; logged < count; ++logged) {
        const struct fm_still_record *r = &fm_still_ring[logged % FM_STILL_RING];
        diag_room();
        char site[3] = {'P', (char)r->site, 0};
        put(site), put(" #"), put_number(r->sequence, 10);
        put(" c"), put_number(r->component, 10), put(" i"), put_number(r->index, 10);
        for (unsigned i = 0; i < FM_STILL_WORDS; ++i)
            put(" "), put_number(r->words[i], 16);
        put("\r\n");
    }
}

/* RECIPE PROBE (temporary): fm_prop_log_gate (menu_hooks.S) logs every fuji_native_property_write(id,
 * value) into this ring from any task. diag_props() emits the most recent writes into DIAG.TXT so a
 * native-menu setting change (e.g. set Film Simulation) reveals its property id and value encoding.
 * Read-only: the gate observes and continues; nothing here writes a property or a slot. */
enum { FM_PROP_RING = 512, FM_PROP_DUMP = 160, FM_PROP_IDS = 4096 };
struct fm_prop_rec { uint32_t seq, id, value; };
static volatile struct fm_prop_rec fm_prop_ring[FM_PROP_RING];
static volatile uint32_t fm_prop_count;
/* Live-view/metering rewrites the same few ids every frame; keep only CHANGES (per-id last value, with
 * a seen flag since value 0 is real) so a deliberate change isn't buried. The raw sequence is kept
 * because enum options have non-monotonic codes: scrolling an enum once reveals each option's code in
 * menu order. Sliders show their full span the same way. The big diag buffer holds a full scroll. */
static uint32_t fm_prop_last[FM_PROP_IDS];
static uint8_t fm_prop_seen[FM_PROP_IDS];

void fm_prop_log(unsigned id, unsigned value)        /* called from the asm gate, any task */
{
    if (id < FM_PROP_IDS) {
        if (fm_prop_seen[id] && fm_prop_last[id] == value)
            return;                                  /* unchanged: suppress the periodic background spam */
        fm_prop_seen[id] = 1;
        fm_prop_last[id] = value;
    }
    uint32_t i = fm_prop_count % FM_PROP_RING;
    fm_prop_ring[i].id = id;
    fm_prop_ring[i].value = value;
    fm_prop_ring[i].seq = fm_prop_count + 1;
    fm_prop_count = fm_prop_count + 1;               /* publish last; a rare torn read is fine for diag */
}

static void diag_props(void)
{
    uint32_t count = fm_prop_count;
    if (!count)
        return;
    uint32_t n = count < FM_PROP_DUMP ? count : FM_PROP_DUMP;
    diag_room();
    put("PROPS total "), put_number(count, 10), put(" last "), put_number(n, 10), put("\r\n");
    for (uint32_t k = count - n; k < count; ++k) {
        const volatile struct fm_prop_rec *r = &fm_prop_ring[k % FM_PROP_RING];
        diag_room();
        put("W #"), put_number(r->seq, 10);
        put(" id "), put_number(r->id, 10);
        put(" val "), put_number(r->value, 10);
        put(" 0x"), put_number(r->value, 16), put("\r\n");
    }
}

/* Settings atlas: a READ-ONLY walk of the stock menu tree recording every tab -> page -> setting, each with
 * its setting id (node +0x08 = the read/write link id), the row key (the value applied on OK), kind, choice
 * count and label text id, to FUJIMOD\ATLAS.TXT. This is the source the custom UI is generated from: every
 * setting is included and linked to its real stock id by construction. Structural only -- it follows the
 * proven node/row ABI and calls no stock function. Dumped once per power cycle on the first MENU session.
 * Enumeration: scan menu_registry (0x17d96f8, {int id; int pad; node*}) for top tabs (parent == root
 * 0x186c560) and DFS each; value-leaves (child->index == node->index) are settings, others are sub-pages. */
enum { ATLAS_BYTES = 2048, ATLAS_MAX_REG = 256, ATLAS_MAX_DEPTH = 6, ATLAS_END_KEY = 0x7ffffffe,
       ATLAS_REC = 0x60, ATLAS_MAX_ROWS = 64 };
static char atlas_buf[ATLAS_BYTES];
static unsigned atlas_len;
static bool atlas_done;
volatile uint32_t fm_atlas_tabs, fm_atlas_pages, fm_atlas_settings;   /* DIAG summary */

static int atlas_sane(const void *p)
{
    uintptr_t a = (uintptr_t)p;
    return a >= 0x100000u && a < 0x6000000u && !(a & 3u);   /* 4-align: shadow-copy tables may be 4-aligned */
}
static void atlas_puts(const char *s)
{
    while (*s && atlas_len < ATLAS_BYTES)
        atlas_buf[atlas_len++] = *s++;
}
static void atlas_num(uint64_t v, unsigned base)
{
    char d[21];
    unsigned n = 0;
    do { d[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    while (n && atlas_len < ATLAS_BYTES)
        atlas_buf[atlas_len++] = d[--n];
}
static unsigned atlas_file_n;
static void atlas_flush(void)       /* write the current buffer to ATLAS<n>.TXT and start the next */
{
    char name[11] = {'A','T','L','A','S','0','.','T','X','T',0};
    name[5] = (char)('0' + atlas_file_n % 10);
    write_file(name, atlas_buf, atlas_len);
    ++atlas_file_n;
    atlas_len = 0;
}
static void atlas_maybe_flush(void)
{
    if (atlas_len > ATLAS_BYTES - 256)
        atlas_flush();
}
static int atlas_rows(const struct fm_menu_node *n)
{
    if (!atlas_sane(n) || !atlas_sane(n->children))
        return -1;
    const struct fm_menu_row *r = n->children;
    for (int i = 0; i < ATLAS_MAX_ROWS; i++)
        if (r[i].key == ATLAS_END_KEY)
            return i;
    return -1;
}
static void atlas_walk(const struct fm_menu_node *n, int depth)
{
    if (depth > ATLAS_MAX_DEPTH)
        return;
    int rc = atlas_rows(n);
    if (rc < 0)
        return;
    const struct fm_menu_row *rows = n->children;
    const unsigned char *recs = atlas_sane(n->records) ? n->records : 0;
    for (int i = 0; i < rc; i++) {
        atlas_maybe_flush();
        const struct fm_menu_node *c = rows[i].child;
        if (!atlas_sane(c))
            continue;
        const unsigned char *rec = recs ? recs + (unsigned)i * ATLAS_REC : 0;   /* row template + text ids */
        uint32_t t  = rec ? *(const uint32_t *)(rec + 0x00) : 0;   /* template selector */
        uint32_t ra = rec ? *(const uint32_t *)(rec + 0x08) : 0;   /* text id A (choice-row label) */
        uint32_t rb = rec ? *(const uint32_t *)(rec + 0x10) : 0;   /* text id B (setting-row label) */
        for (int d = 0; d < depth; d++)
            atlas_puts(" ");
        if (c->index == n->index) {                 /* value-leaf = one setting */
            ++fm_atlas_settings;
            int ch = atlas_rows(c);
            atlas_puts("S set"), atlas_num((unsigned)c->setting, 10);
            atlas_puts(" key"), atlas_num((unsigned)rows[i].key, 10);
            atlas_puts(" k"), atlas_num((unsigned)c->kind, 10);
            atlas_puts(" ch"), atlas_num((unsigned)(ch < 0 ? 0 : ch), 10);
            atlas_puts(" t"), atlas_num(t, 16);
            atlas_puts(" a"), atlas_num(ra, 16);
            atlas_puts(" b"), atlas_num(rb, 16), atlas_puts("\r\n");
        } else {                                    /* sub-page */
            ++fm_atlas_pages;
            atlas_puts("P idx"), atlas_num((unsigned)c->index, 10);
            atlas_puts(" t"), atlas_num(t, 16);
            atlas_puts(" b"), atlas_num(rb, 16), atlas_puts("\r\n");
            atlas_walk(c, depth + 1);
        }
    }
}
static void fm_atlas_dump(void)
{
    if (atlas_done)
        return;
    atlas_done = true;
    atlas_len = 0;
    atlas_file_n = 0;
    fm_atlas_tabs = fm_atlas_pages = fm_atlas_settings = 0;
    const struct fm_menu_node *root = (const struct fm_menu_node *)(uintptr_t)0x186c560u;
    const unsigned char *reg = (const unsigned char *)(uintptr_t)0x17d96f8u;   /* {int id; int pad; node*} */
    for (unsigned e = 0; e < ATLAS_MAX_REG; e++) {
        const struct fm_menu_node *node = *(const struct fm_menu_node *const *)(reg + e * 16 + 8);
        if (!node)
            break;
        if (!atlas_sane(node) || node->parent != root)   /* top tabs only; sub-pages reached by DFS */
            continue;
        ++fm_atlas_tabs;
        int trc = atlas_rows(node);
        atlas_puts("TAB idx"), atlas_num((unsigned)node->index, 10);
        atlas_puts(" ord"), atlas_num(node->ordinal, 10);
        atlas_puts(" chld"), atlas_num((uintptr_t)node->children, 16);   /* diagnose empty tabs (SET UP) */
        atlas_puts(" rc"), (trc < 0 ? atlas_puts("-1") : atlas_num((unsigned)trc, 10)), atlas_puts("\r\n");
        if (node->index == 128 && atlas_setup_children) {
            struct fm_menu_node stock = *node;            /* SET UP: our shadow redirected children; walk stock */
            stock.children = atlas_setup_children;
            stock.records = atlas_setup_records;
            atlas_walk(&stock, 1);
        } else {
            atlas_walk(node, 1);
        }
    }
    atlas_puts("= tabs "), atlas_num(fm_atlas_tabs, 10);
    atlas_puts(" pages "), atlas_num(fm_atlas_pages, 10);
    atlas_puts(" settings "), atlas_num(fm_atlas_settings, 10), atlas_puts("\r\n");
    atlas_flush();                      /* write the final partial buffer (ATLAS0..ATLAS<n-1>.TXT total) */
}

#endif  /* FM_DIAG */

/* Every lookup with MENU open (S.L i<id>), and the first with it closed (S close); written to the
 * SD card at once when the cursor is on our nodes, at a session's first lookup and on close.
 * The shell always compiles -- it fires fm_clock_sync + the RAW sidecar flush per session; the DIAG.TXT
 * building/writing inside is compiled only when FM_DIAG=1. */
static void diag_menu(bool open, unsigned flags, int id, const void *caller)
{
    if (!open) {
#if FM_DIAG
        if (diag_active) {
            diag_active = false;
            diag_room();
            put_number(diag_sessions, 10), put(" close i"), put_number((uint32_t)id, 10);
            diag_tail(caller);
            fm_trace(FM_EV_MENU_CLOSE, (uint32_t)id, 0);
            if (fm_card_busy())
                fm_card_defer(FM_CARD_DIAG);
            else
                write_file("DIAG.TXT", diag_text, diag_length);
        }
#else
        diag_active = false;
#endif
        fm_card_flush();
        return;
    }
    uint32_t closed = fm_osd_closed_frames;
    bool start = !diag_active || closed != diag_closed;
    if (start) {
        fm_clock_sync();                      /* datestamp.c: the RTC is read here, never on the still task */
        diag_active = true;
        diag_closed = closed;
#if FM_DIAG
        diag_lookups = 0;
        ++diag_sessions;
#endif
    }
#if FM_DIAG
    ++diag_lookups;
#endif
    if (!start) {
        fm_card_flush();                      /* postponed card work, once the still has reached the card */
        return;
    }
    bool busy = fm_card_busy();
    fm_trace(FM_EV_MENU_SESSION, (uint32_t)id, busy);
#if FM_DIAG
    diag_room();
    put_number(diag_sessions, 10), put(" open i"), put_number((uint32_t)id, 10);
    put(" f"), put_number(flags, 16), put(" closed"), put_number(closed, 10);
    put(" parks"), put_number(fm_menu_parks, 10);
    put(" clock rtc"), put_number(fm_clock_rtc_result, 16), put(" hz"), put_number(fm_clock_hz, 10);
    put(" ticks"), put_number(fm_clock_ticks, 16), put(" syncs"), put_number(fm_clock_syncs, 10);
    put(" rehook"), put_number(fm_rehooks, 10), put(" refused"), put_number(fm_rehook_refused, 10);
    put(" halo st"), put_number(fm_halo_status, 10), put(" cells"), put_number(fm_halo_cells, 10);
    put(" lit"), put_number(fm_halo_lit, 10), put(" ticks"), put_number(fm_halo_ticks, 10);
    put(" recipe st"), put_number(fm_recipe_status, 10), put(" w"), put_number(fm_recipe_writes, 10);
    put(" ap"), put_number(fm_apply_calls, 10), put(" set"), put_number(fm_last_apply_set, 16);
    put(" sl"), put_number(fm_last_apply_slot, 10), put(" row"), put_number(fm_last_apply_row, 10);
    put(" cm"), put_number(fm_commit_n, 10), put(" cs"), put_number(fm_commit_slot, 10);
    put(" cr"), put_number(fm_commit_row, 10), put(" seen"), put_number(fm_slots_seen, 16);
    put(" grain runs"), put_number(fm_grain_runs, 10), put(" rows"), put_number(fm_grain_rows, 10);
    put(" in"), put_number(fm_grain_ticks[0], 10), put(" work"), put_number(fm_grain_ticks[1], 10);
    put(" out"), put_number(fm_grain_ticks[2], 10);
    {   /* TONE / MERGE / DESQUEEZE timing in microseconds (ticks * 1e6 / cntvct hz), so we can see each
         * effect's real cost at L and judge the sub-1s target. runs = how many shots applied it. */
        uint64_t hz = fm_clock_hz ? fm_clock_hz : 1u;
        put(" TIME tone runs"), put_number(fm_tone_runs, 10);
        put(" us"), put_number((uint64_t)fm_tone_ticks * 1000000u / hz, 10);
        put(" merge runs"), put_number(fm_merge_runs, 10);
        put(" us"), put_number((uint64_t)fm_merge_ticks * 1000000u / hz, 10);
        put(" dsq runs"), put_number(fm_xpan_dsq, 10);
        put(" us"), put_number((uint64_t)fm_xpan_dsq_ticks * 1000000u / hz, 10);
    }
    put(" lut st"), put_number(fm_lut_status, 10), put(" slot"), put_number(fm_lut_ready, 10);
    put(" runs"), put_number(fm_lut_runs, 10), put(" ticks"), put_number(fm_lut_ticks, 10);
    diag_tail(caller);
    diag_still();
    diag_timing();
    diag_props();                                 /* recipe probe: recent property writes */
    diag_xpan();                                  /* ASPECT RATIO: crops, Exif patch */
    diag_modes();                                 /* overlay ui_mode gate */
    if (busy) {
        /* A still is being processed or written: no card access from here (opening MENU during a ~10 s
         * multi-effect save froze the camera). DIAG.TXT and the sidecars wait for a quiet lookup; the atlas
         * waits for the next quiet session. */
        fm_card_defer(FM_CARD_DIAG);
        return;
    }
    fm_atlas_dump();                               /* once per power cycle: walk the stock tree -> ATLAS.TXT */
    diag_room();
    put("ATLAS t"), put_number(fm_atlas_tabs, 10), put(" p"), put_number(fm_atlas_pages, 10);
    put(" s"), put_number(fm_atlas_settings, 10), put(" files"), put_number(atlas_file_n, 10), put("\r\n");
    write_file("DIAG.TXT", diag_text, diag_length);
#endif  /* FM_DIAG */
    if (busy) {                               /* sidecars too wait for a quiet lookup (FM_DIAG=0 builds) */
        fm_card_defer(FM_CARD_DIAG);
        return;
    }
    /* RAW crop sidecars (sidecar.c): after DIAG.TXT is safely on the card, name the pending shots and, once
     * no shot has been noted for the quiet window, write their XMPs (opening DCIM mid-burst hung in testing). */
    fm_sidecar_name_pending();
    if (fm_sidecars_idle())
        fm_sidecars_flush();
    fm_card_flush();
}

/* Postponed card work (trace.c fm_card_flush), run on the menu/input task once the card is quiet. */
void fm_lut_select_pending(void);
void fm_card_job(unsigned job)
{
    switch (job) {
    case FM_CARD_SETTINGS: settings_save(); break;
    case FM_CARD_RATIO:    fm_ratio_save(); break;
    case FM_CARD_LUT:      fm_lut_select_pending(); break;
    case FM_CARD_DIAG:
#if FM_DIAG
        write_file("DIAG.TXT", diag_text, diag_length);
#endif
        fm_sidecar_name_pending();
        if (fm_sidecars_idle())
            fm_sidecars_flush();
        break;
    default: break;
    }
}


/* Item values for drawers on other tasks (no file access): the initial value until the menu task
 * has read the SD card. */
uint32_t fm_item_value(unsigned item)
{
    if (item >= SETUP_CATEGORY_ITEMS)
        return 0;
    settings_load();              /* ensure the SD store is loaded before the first read (XCAPE overlay draw,
                                   * or a capture-path feature) -- otherwise boot shows every item at its
                                   * default until something triggers a load. Idempotent (guards on settings_read). */
    return values[item];
}

/* LUT OPACITY shows the selected LUT film's own value (lutfilm.c keeps them per film): shown, not saved. */
void fm_item_show(unsigned item, uint32_t v)
{
    settings_load();
    if (item < SETUP_CATEGORY_ITEMS && v < fm_items[item].count)
        values[item] = v;
}

/* Gate targets: setting is FIRST_SETTING + i with i < SETUP_CATEGORY_ITEMS (menu_hooks.S). */
static unsigned item_of(unsigned setting)
{
    return setting - SETUP_CATEGORY_FIRST_SETTING;
}

void recipe_apply_index(unsigned row);
void recipe_assign_slot(unsigned slot, unsigned row);
extern unsigned recipe_active_slot;

/* The C-slot a setting belongs to (each slot leaf has its own setting C1..C7), or RECIPE_SLOTS if none. */
static unsigned slot_of_setting(unsigned setting)
{
    unsigned i = item_of(setting);
    return (i - RECIPE_SLOT_FIRST) < RECIPE_SLOTS ? i - RECIPE_SLOT_FIRST : RECIPE_SLOTS;
}

void fm_setup_category_apply(unsigned setting, unsigned row)
{
    unsigned i = item_of(setting);
    unsigned slot = slot_of_setting(setting);
    ++fm_apply_calls;                          /* DIAG: prove the engine reaches APPLY, and with what */
    fm_last_apply_set = setting;
    fm_last_apply_slot = slot;
    fm_last_apply_row = row;
    if (slot < RECIPE_SLOTS) {                 /* a RECIPES picker leaf: row = catalog recipe index */
        recipe_assign_slot(slot, row);         /* assign to this slot, apply, persist */
        return;
    }
    if (row >= fm_items[i].count)
        return;
    settings_load();                          /* never save initial values over an unread file */
    if (values[i] != row) {
        values[i] = row;
        settings_save();
    }
    if (i == FM_ITEM_LUT)
        fm_lut_select(row);                   /* read the table now, not at the first shot */
    if (i == FM_ITEM_OG4K) {
        fm_og4k_set(row != 0);                /* words + 6.2K cell + labels; held while in MOVIE (og_words.c) */
    }
#if FM_DIAG
    static char lut_text[640];
    if (fm_card_skip(FM_CARD_LUTTIME))
        return;
    unsigned n = fm_lut_report(lut_text, sizeof lut_text);   /* LUT timing of the shots since the last change */
    if (n)
        write_file("LUTTIME.TXT", lut_text, n);   /* diagnostic timing log -- release builds stay clean */
#endif
}

uint32_t fm_setup_category_value(unsigned setting)
{
    settings_load();
    unsigned i = item_of(setting);
    unsigned slot = slot_of_setting(setting);
    if (slot < RECIPE_SLOTS)
        return recipe_index_of(slot_file[slot]);   /* highlight this slot's current recipe */
    return values[i];
}

/* The selection wrapper accepts modes 3, 2 or 1; mode 1 admits the command. The picker's valid rows are
 * the whole catalog (one child row per recipe), not the placeholder choice count. */
uint32_t fm_setup_category_valid(unsigned mode, unsigned setting, unsigned row)
{
    unsigned i = item_of(setting);
    unsigned count = slot_of_setting(setting) < RECIPE_SLOTS ? recipe_cat_cache.count : fm_items[i].count;
    return mode == 1 && row < count;
}

/* (setting, key) -> 0 selectable (menu_hooks.S availability gate). */
uint32_t fm_setup_category_available(unsigned setting, unsigned key)
{
    (void)setting, (void)key;
    return 0;
}

/* MENU resumed after a half-press exit from MOD MENU goes black: the resume (stock, before any
 * lookup) cannot restore a cursor saved on our page or leaves (framing_v1i log: the exit is clean,
 * no session follows), while a BACK exit, which leaves the cursor on SET UP, reopens fine. So once
 * MENU has been closed for a few planes, walk the cursor up out of our nodes exactly as stock BACK
 * does (menu_cursor_change_level 0x293df70, level 0x17, without its redraw calls): node =
 * history[depth - 1] and its ordinal, saved[depth] = position, depth - 1, position =
 * saved[depth - 1]. Called by the OSD hook (GUI task) for every converted plane. */
enum { CURSOR_ORDINAL = 8, CURSOR_POSITION = 0xc, CURSOR_SAVED = 0x1944, CURSOR_HISTORY = 0x1a40,
       PARK_AFTER = 3, MAX_DEPTH = 32 };

void fm_menu_park(void)
{
    static unsigned closed_planes;
    volatile unsigned char *c = (volatile unsigned char *)menu_cursor;
    if (*(volatile uint32_t *)(c + CURSOR_ACTIVE)) {
        closed_planes = 0;
        return;
    }
    if (closed_planes < PARK_AFTER) {
        ++closed_planes;
        return;
    }
    for (unsigned n = 0; n < 4; ++n) {
        uintptr_t at = *(volatile uint64_t *)c;
        if (at < fm_page || at >= OUR_NODES_END)
            return;
        uint32_t depth = *(volatile uint32_t *)(c + CURSOR_DEPTH);
        if (depth < 2 || depth > MAX_DEPTH)
            return;
        uintptr_t up = *(volatile uint64_t *)(c + CURSOR_HISTORY + 8 * (depth - 1));
        if (!up)
            return;
        *(volatile uint64_t *)c = up;
        *(volatile uint16_t *)(c + CURSOR_ORDINAL) = ((const struct menu_node *)up)->ordinal;
        volatile uint32_t *position = (volatile uint32_t *)(c + CURSOR_POSITION);
        volatile uint32_t *saved = (volatile uint32_t *)(c + CURSOR_SAVED + 16 * depth);
        for (unsigned w = 0; w < 4; ++w)
            saved[w] = position[w];
        --depth;
        *(volatile uint32_t *)(c + CURSOR_DEPTH) = depth;
        saved = (volatile uint32_t *)(c + CURSOR_SAVED + 16 * depth);
        for (unsigned w = 0; w < 4; ++w)
            position[w] = saved[w];
        ++fm_menu_parks;
    }
}

/* Camera font: the X-T5's own text engine (as FujiMod's Focal uses it on older bodies). measure 0x5255db4(u16 *text,
 * u32 out[3], flag) and raster 0x5255ebc(u16 *text, req, 0) live in section 6 (loaded from flash, zero in the card
 * image), so both are hashed in RAM and must match stock 4.31 before any call. */
volatile uint32_t fm_camfont_state;                 /* 0 not run, 1 atlas ready, 2 code differs, 4 a glyph failed/too big, 5 atlas full */
volatile uint32_t fm_cf_sum, fm_cf_str;            /* sum of single-glyph advances vs the measured string (check) */
/* FNV-1a 64 of the stock 4.31 code bytes: measure 66 words, raster 113 words. */
#define FONT_MEASURE_FNV 0xf3cec2013e0ae2b4ull
#define FONT_RASTER_FNV 0xfd50d5ef0fbaa924ull
static int code_matches(uintptr_t at, unsigned words, uint64_t want)
{
    const volatile uint32_t *code = (const volatile uint32_t *)at;
    uint64_t h = 0xcbf29ce484222325ull;
    for (unsigned i = 0; i < words; ++i)
        for (unsigned k = 0; k < 4; ++k)
            h = (h ^ ((code[i] >> (8 * k)) & 0xff)) * 0x100000001b3ull;
    return h == want;
}
typedef int (*cf_measure_fn)(const uint16_t *, uint32_t *, int);
typedef int (*cf_raster_fn)(const uint16_t *, void *, void *);
static uint32_t cf_tmp[2048];                      /* one glyph's raster (u32 per px, coverage in the low byte) */
/* Camera font capture (text.c draws with it): on the first Xcape open with the stock font configured, raster
 * each character 0x20..0x5f (then a..z while they fit) alone with the stock engine (fontprobe-run2: one u32 per px, row stride = width,
 * coverage 0..255 in the low byte) into the atlas, then set fm_cf_ready. RAM only; nothing is drawn by the stock engine on screen. */
void fm_camfont_capture(void)
{
    extern volatile uint32_t fm_xc_live, fm_cf_ready;
    extern uint32_t fm_cf_h, fm_cf_captop, fm_cf_caph, fm_cf_off[96];
    extern uint8_t fm_cf_w[96], fm_cf_px[32768];
    if (!fm_xc_live || fm_camfont_state)
        return;
    if (!code_matches(0x5255db4u, 66, FONT_MEASURE_FNV) || !code_matches(0x5255ebcu, 113, FONT_RASTER_FNV)) {
        fm_camfont_state = 2;
        return;
    }
    if (!*(const volatile uint64_t *)(uintptr_t)0x4cc4b58u)
        return;                                    /* font not configured yet: try again next open */
    const cf_measure_fn measure = (cf_measure_fn)(uintptr_t)0x5255db4u;
    const cf_raster_fn raster = (cf_raster_fn)(uintptr_t)0x5255ebcu;
    uint32_t used = 0, h = 0, sum = 0;
    for (unsigned i = 0; i < 96; ++i) {
        int lower = i >= 0x40;                     /* 0x60..0x7f: optional (a..z for Title Case) */
        if (lower && (i < 0x41 || i > 0x5a)) {
            fm_cf_w[i] = 0;
            continue;
        }
        uint16_t t[2] = {(uint16_t)(0x20 + i), 0};
        uint32_t dims[3] = {0, 0, 0};
        fm_cf_w[i] = 0, fm_cf_off[i] = used;
        if (!measure(t, dims, 1) || !dims[0] || !dims[1]) {
            if (i == 0 || lower)
                continue;                          /* space: its advance is set below; a..z: drawn as capitals */
            fm_camfont_state = 4;
            return;
        }
        if (dims[0] > 255 || dims[0] * dims[1] > 2048 || (h && dims[1] != h)) {
            if (lower)
                continue;
            fm_camfont_state = 4;
            return;
        }
        h = dims[1];
        if (used + dims[0] * dims[1] > 65536) {     /* nibbles */
            if (lower)
                break;                             /* atlas full: the rest of a..z draw as capitals */
            fm_camfont_state = 5;
            return;
        }
        for (unsigned k = 0; k < dims[0] * dims[1]; ++k)
            cf_tmp[k] = 0;
        struct { uint32_t bytes, pad; void *pixels; uint32_t padx, pady; } req = {2048 * 4, 0, cf_tmp, 0, 0};
        if (!raster(t, &req, 0)) {
            fm_camfont_state = 4;
            return;
        }
        for (unsigned k = 0; k < dims[0] * dims[1]; ++k) {   /* 4-bit coverage, low nibble first */
            unsigned q = ((cf_tmp[k] & 0xff) * 15 + 127) / 255, at = used + k;
            fm_cf_px[at >> 1] = (uint8_t)((fm_cf_px[at >> 1] & (at & 1 ? 0x0f : 0xf0)) | q << ((at & 1) * 4));
        }
        fm_cf_w[i] = (uint8_t)dims[0];
        used += dims[0] * dims[1];
        used += used & 1;                          /* each glyph starts on a whole byte */
    }
    if (!fm_cf_w[0])
        fm_cf_w[0] = (uint8_t)(fm_cf_w['N' - 0x20] / 2);
    /* 'H': top row and cap height (rows with a pixel past half coverage) */
    unsigned hi = 'H' - 0x20, top = 0, bot = 0, seen = 0;
    for (unsigned r = 0; r < h; ++r)
        for (unsigned c = 0; c < fm_cf_w[hi]; ++c)
            if (((fm_cf_px[(fm_cf_off[hi] + r * fm_cf_w[hi] + c) >> 1] >> (((fm_cf_off[hi] + r * fm_cf_w[hi] + c) & 1) * 4)) & 15) > 7) {
                if (!seen)
                    top = r;
                bot = r, seen = 1;
                break;
            }
    fm_cf_h = h, fm_cf_captop = top, fm_cf_caph = seen ? bot - top + 1 : h * 2 / 3;
    {   /* check: per-glyph advances vs the engine's own string width */
        static const uint16_t chk[] = {'X','C','A','P','E',' ','M','E','N','U',' ','1','2','3',0};
        uint32_t dims[3] = {0, 0, 0};
        measure(chk, dims, 1);
        for (unsigned i = 0; chk[i]; ++i)
            sum += fm_cf_w[chk[i] - 0x20];
        fm_cf_sum = sum, fm_cf_str = dims[0];
    }
    __atomic_store_n(&fm_cf_ready, 1u, __ATOMIC_RELEASE);
    fm_camfont_state = 1;
}
