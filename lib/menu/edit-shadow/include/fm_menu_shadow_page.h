#ifndef FM_MENU_SHADOW_PAGE_H
#define FM_MENU_SHADOW_PAGE_H

#include "fm_menu_shadow.h"

struct fm_menu_page_layout {
    int tab_key;
    int page_key;
    int row_key;
    int template_index;
};

struct fm_menu_shadow_page {
    struct fm_menu_node node;
    struct fm_menu_row rows[2];
    uint32_t records[2][FM_MENU_RECORD_BYTES / sizeof(uint32_t)];
};

int FM_MenuShadow_attachPage(struct fm_menu_shadow *shadow, struct fm_menu_shadow_page *page,
                            struct fm_menu_node *root, const struct fm_menu_node *layout,
                            const struct fm_menu_page_layout *attachment,
                            uint32_t title, uint32_t caption);

#endif
