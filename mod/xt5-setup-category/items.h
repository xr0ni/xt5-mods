#ifndef FM_SETUP_CATEGORY_ITEMS_H
#define FM_SETUP_CATEGORY_ITEMS_H

#include <stdint.h>
#include "menu_ids.h"

/* The MOD MENU table. The SD card image builder (README.md) reads fm_items from
 * the linked region to build the page and one leaf per item, so this layout is fixed: 24-byte
 * items, 16-byte choices. */
enum { FM_MAX_ITEMS = 19, FM_MAX_CHOICES = 9 };   /* total items across all sub-categories (buffer bound) */

struct fm_choice {
    uint16_t stock;                /* stock text id, or 0 for text */
    uint16_t reserved[3];
    const uint16_t *text;          /* UTF-16, at most 27 characters */
};

struct fm_item {
    const uint16_t *label;         /* row label, UTF-16, at most 27 characters */
    uint8_t count;                 /* 2..FM_MAX_CHOICES */
    uint8_t initial;
    uint8_t reserved[6];
    const struct fm_choice *choices;
};

_Static_assert(sizeof(struct fm_choice) == 16 && sizeof(struct fm_item) == 24, "builder layout");
_Static_assert(SETUP_CATEGORY_ITEMS <= FM_MAX_ITEMS, "total items exceed the values buffer");

extern const struct fm_item fm_items[SETUP_CATEGORY_ITEMS];

/* Sub-categories. Items are grouped by contiguous range [first, first + count); the builder makes one
 * MOD MENU row and page per category, with that range's leaves under it. */
struct fm_category {
    const uint16_t *name;          /* page label, UTF-16, at most 27 characters */
    uint8_t first;                 /* first item index */
    uint8_t count;                 /* items in this category */
    uint8_t shared_leaf;           /* 1 = RECIPES: single-column; all slot rows share one picker leaf */
    uint8_t reserved[5];
};
_Static_assert(sizeof(struct fm_category) == 16, "builder layout");
extern const struct fm_category fm_categories[SETUP_CATEGORY_CATEGORIES];

#endif
