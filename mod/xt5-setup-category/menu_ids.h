#ifndef FM_SETUP_CATEGORY_IDS_H
#define FM_SETUP_CATEGORY_IDS_H

/* Item i's virtual setting is FIRST_SETTING + i: above every X-T5 4.31 stock setting (0xded). */
#define SETUP_CATEGORY_FIRST_SETTING 0xe02
/* Items across all sub-categories (items.c); the gates in menu_hooks.S answer this many settings. */
#define SETUP_CATEGORY_ITEMS 20   /* 11 feature items + 1 recipe picker slot (11) + 5 x70 ports (MATTE 12,
                                   * VIGNETTE 13, ROLLOFF 14, SPLIT 15, DIGITAL CROP 16) + LUT 17 + LUT FILM 18
                                   * + OPEN GATE 19 (leaks.h) */
#define RECIPE_SLOT_FIRST 11       /* item index of the single recipe picker slot */
#define RECIPE_SLOTS 1
/* Sub-category pages under MOD MENU (items.c). */
#define SETUP_CATEGORY_CATEGORIES 4   /* FILM LOOK, IMAGE, COMPOSE, RECIPE */
/* MOD MENU is POWER MANAGEMENT's section id; the sub-category pages are section 192's. A node is a
 * page only when parent->index != index (notes), so the categories must not share MOD MENU's id. */
#define MOD_MENU_PAGE_ID 191
#define MOD_MENU_CATEGORY_ID 192

#endif
