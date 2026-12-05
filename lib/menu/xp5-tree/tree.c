#include "fm_menu_xp5.h"

void fm_menu_copy_bytes(void *to, const void *from, size_t size)
{
    unsigned char *out = to;
    const unsigned char *in = from;
    while (size--)
        *out++ = *in++;
}

int fm_menu_row_count(const struct fm_menu_node *node)
{
    if (!node->children)
        return 0;
    for (int row = 0; row <= FM_MENU_MAX_ROWS; row++)
        if (node->children[row].key == FM_MENU_END_KEY)
            return node->children[row].child ? -1 : row;
    return -1;
}

int fm_menu_row_index(const struct fm_menu_node *node, int key)
{
    int count = fm_menu_row_count(node);
    for (int row = 0; row < count; row++)
        if (node->children[row].key == key)
            return row;
    return -1;
}

struct fm_menu_node *fm_menu_order_page(const struct fm_menu_order *order, struct fm_menu_node *root)
{
    struct fm_menu_node *node = root;
    if (order->depth > FM_MENU_MAX_DEPTH)
        return 0;
    for (unsigned int level = 0; node && level < order->depth; level++) {
        int row = fm_menu_row_index(node, order->path[level]);
        node = row < 0 ? 0 : node->children[row].child;
    }
    return node;
}

int fm_menu_order_rows(const struct fm_menu_order *order, const struct fm_menu_node *page,
                       struct fm_menu_row *rows, unsigned char *records)
{
    int count = fm_menu_row_count(page);
    unsigned long long used = 0;
    if (count <= 0 || count > FM_MENU_MAX_ROWS || (unsigned int)count != order->rows || !page->records)
        return -1;
    for (int target = 0; target < count; target++) {
        int source = fm_menu_row_index(page, order->order[target]);
        if (source < 0 || used & (1ull << source))
            return -1;
        used |= 1ull << source;
        rows[target] = page->children[source];
        fm_menu_copy_bytes(records + (size_t)target * FM_MENU_RECORD_BYTES,
                   page->records + (size_t)source * FM_MENU_RECORD_BYTES, FM_MENU_RECORD_BYTES);
    }
    rows[count] = page->children[count];
    return 0;
}
