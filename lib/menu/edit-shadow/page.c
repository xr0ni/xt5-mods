#include "fm_menu_shadow_page.h"

int FM_MenuShadow_attachPage(struct fm_menu_shadow *shadow, struct fm_menu_shadow_page *page,
                            struct fm_menu_node *root, const struct fm_menu_node *layout,
                            const struct fm_menu_page_layout *attachment,
                            uint32_t title, uint32_t caption)
{
    int tab_index = fm_menu_row_index(root, attachment->tab_key);
    if (tab_index < 0)
        return -1;
    const struct fm_menu_node *tab = root->children[tab_index].child;
    if (!tab || fm_menu_row_count(tab) <= 0 || !tab->records)
        return -1;

    uint32_t entry[FM_MENU_RECORD_BYTES / sizeof(uint32_t)] = {0};
    const struct fm_menu_row row = {.key = attachment->page_key, .child = &page->node};
    fm_menu_copy_bytes(entry, tab->records, sizeof entry[0]);
    entry[2] = title;
    if (fm_menu_shadow_append_path(shadow, root, &attachment->tab_key, 1, &row, entry, 1))
        return -1;

    fm_menu_copy_bytes(&page->node, layout, sizeof page->node);
    /* Use the list setting so the entry has no stock choice value. */
    page->node.setting = tab->setting;
    page->node.parent = shadow->copy[1];
    page->node.children = page->rows;
    page->node.records = (unsigned char *)page->records;
    page->rows[0] = (struct fm_menu_row){.key = attachment->row_key};
    page->rows[1] = (struct fm_menu_row){.key = FM_MENU_END_KEY};
    page->records[0][0] = title;
    page->records[0][4] = caption;
    for (size_t word = 0; word < sizeof page->records[1] / sizeof page->records[1][0]; ++word)
        page->records[1][word] = UINT32_MAX;
    return 0;
}
