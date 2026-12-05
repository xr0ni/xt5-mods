#ifndef FM_MENU_SHADOW_H
#define FM_MENU_SHADOW_H

#include "fm_menu_xp5.h"

#define FM_MENU_SHADOW_LEVELS (FM_MENU_MAX_DEPTH + 1)

struct fm_menu_shadow {
    unsigned char *arena;
    size_t capacity;
    size_t used;
    unsigned int levels;
    struct fm_menu_node *stock[FM_MENU_SHADOW_LEVELS];
    struct fm_menu_node *copy[FM_MENU_SHADOW_LEVELS];
};

/* Copy root..page into the arena with the page's rows in the order's order.
 * Returns 0, or -1 (levels 0, nothing mapped) when the path or order does not
 * match the stock tree or the arena is too small. */
int fm_menu_shadow_build(struct fm_menu_shadow *shadow, const struct fm_menu_order *order,
                         struct fm_menu_node *root);
/* Copy a page, appending rows before its end marker. XP5 selection lists
 * terminate their records as well as their child table. The supplied records
 * contain one record per extra row; the stock record terminator is preserved. */
int fm_menu_shadow_append(struct fm_menu_shadow *shadow, struct fm_menu_node *page,
                          const struct fm_menu_row *extra, const void *records,
                          unsigned int count);
/* Copy a path from the root and add rows at its last page. On success the
 * caller can attach new child nodes to shadow->copy[depth]. */
int fm_menu_shadow_append_path(struct fm_menu_shadow *shadow, struct fm_menu_node *root,
                              const int *path, unsigned int depth, const struct fm_menu_row *extra,
                              const void *records, unsigned int count);
/* The copy of a stock node on the path, else the node itself. */
struct fm_menu_node *fm_menu_shadow_map(const struct fm_menu_shadow *shadow, struct fm_menu_node *node);
/* Whether a pointer (cursor node, history slot) lies in the built copies. */
int fm_menu_shadow_owns(const struct fm_menu_shadow *shadow, const void *pointer);

#endif
