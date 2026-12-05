/* A: shadow nodes. The stock tree stays untouched (on X-H2S part of it is mapped
 * read-only). The path from a root to the edited page is copied into mod RAM;
 * each copy points at the next one, and the page copy holds the reordered rows
 * and records. The registry lookup override maps a stock node to its copy, so
 * every open of the root, an intermediate page or the page itself lands in the
 * copies; stock enter/back and the row builder then read the copies. */
#include "fm_menu_shadow.h"

static void *take(struct fm_menu_shadow *shadow, size_t size)
{
    size_t at = (shadow->used + 15) & ~(size_t)15;
    if (at + size > shadow->capacity)
        return 0;
    shadow->used = at + size;
    return shadow->arena + at;
}

static struct fm_menu_node *copy_node(struct fm_menu_shadow *shadow, const struct fm_menu_node *node)
{
    struct fm_menu_node *copy = take(shadow, sizeof *copy);
    if (copy)
        fm_menu_copy_bytes(copy, node, sizeof *copy);
    return copy;
}

static struct fm_menu_row *copy_rows(struct fm_menu_shadow *shadow, const struct fm_menu_node *node)
{
    int count = fm_menu_row_count(node);
    struct fm_menu_row *rows;
    if (count <= 0)
        return 0;
    rows = take(shadow, sizeof *rows * (size_t)(count + 1));
    if (rows)
        fm_menu_copy_bytes(rows, node->children, sizeof *rows * (size_t)(count + 1));
    return rows;
}

int fm_menu_shadow_build(struct fm_menu_shadow *shadow, const struct fm_menu_order *order,
                         struct fm_menu_node *root)
{
    struct fm_menu_node *stock = root, *copy;
    int count;
    shadow->used = 0;
    shadow->levels = 0;
    if (order->depth + 1 > FM_MENU_SHADOW_LEVELS || !fm_menu_order_page(order, root))
        return -1;
    copy = copy_node(shadow, root);
    if (!copy)
        return -1;
    shadow->stock[0] = root;
    shadow->copy[0] = copy;
    for (unsigned int level = 0; level < order->depth; level++) {
        int row = fm_menu_row_index(stock, order->path[level]);
        struct fm_menu_row *rows = copy_rows(shadow, stock);
        struct fm_menu_node *next;
        if (row < 0 || !rows)
            return -1;
        next = copy_node(shadow, stock->children[row].child);
        if (!next)
            return -1;
        rows[row].child = next;
        copy->children = rows;
        next->parent = copy;
        stock = stock->children[row].child;
        copy = next;
        shadow->stock[level + 1] = stock;
        shadow->copy[level + 1] = copy;
    }
    count = fm_menu_row_count(stock);
    if (count <= 0)
        return -1;
    copy->children = take(shadow, sizeof(struct fm_menu_row) * (size_t)(count + 1));
    copy->records = take(shadow, (size_t)count * FM_MENU_RECORD_BYTES);
    if (!copy->children || !copy->records || fm_menu_order_rows(order, stock, copy->children, copy->records))
        return -1;
    shadow->levels = order->depth + 1;
    return 0;
}

int fm_menu_shadow_append(struct fm_menu_shadow *shadow, struct fm_menu_node *page,
                          const struct fm_menu_row *extra, const void *records,
                          unsigned int count)
{
    shadow->levels = 0;
    shadow->used = 0;
    int stock_count = fm_menu_row_count(page);
    if (stock_count <= 0 || !page->records || !count ||
        count > FM_MENU_MAX_ROWS - (unsigned int)stock_count)
        return -1;

    for (unsigned int i = 0; i < count; ++i) {
        if (extra[i].key == FM_MENU_END_KEY || fm_menu_row_index(page, extra[i].key) >= 0)
            return -1;
        for (unsigned int j = 0; j < i; ++j)
            if (extra[j].key == extra[i].key)
                return -1;
    }

    struct fm_menu_node *copy = copy_node(shadow, page);
    size_t total = (size_t)stock_count + count;
    struct fm_menu_row *rows = take(shadow, sizeof *rows * (total + 1));
    unsigned char *new_records = take(shadow, FM_MENU_RECORD_BYTES * (total + 1));
    if (!copy || !rows || !new_records)
        return -1;

    size_t stock_bytes = FM_MENU_RECORD_BYTES * (size_t)stock_count;
    fm_menu_copy_bytes(rows, page->children, sizeof *rows * (size_t)stock_count);
    fm_menu_copy_bytes(rows + stock_count, extra, sizeof *rows * count);
    rows[total] = page->children[stock_count];
    fm_menu_copy_bytes(new_records, page->records, stock_bytes);
    fm_menu_copy_bytes(new_records + stock_bytes, records, FM_MENU_RECORD_BYTES * count);
    fm_menu_copy_bytes(new_records + FM_MENU_RECORD_BYTES * total,
                       page->records + stock_bytes, FM_MENU_RECORD_BYTES);
    copy->children = rows;
    copy->records = new_records;
    shadow->stock[0] = page;
    shadow->copy[0] = copy;
    shadow->levels = 1;
    return 0;
}

int fm_menu_shadow_append_path(struct fm_menu_shadow *shadow, struct fm_menu_node *root,
                              const int *path, unsigned int depth, const struct fm_menu_row *extra,
                              const void *records, unsigned int count)
{
    struct fm_menu_node *ancestors[FM_MENU_MAX_DEPTH];
    int indices[FM_MENU_MAX_DEPTH];
    struct fm_menu_node *page = root;
    shadow->levels = 0;
    shadow->used = 0;
    if (!root || depth > FM_MENU_MAX_DEPTH)
        return -1;
    for (unsigned int level = 0; level < depth; ++level) {
        int index = fm_menu_row_index(page, path[level]);
        if (index < 0 || !page->children[index].child)
            return -1;
        ancestors[level] = page;
        indices[level] = index;
        page = page->children[index].child;
    }
    if (fm_menu_shadow_append(shadow, page, extra, records, count))
        return -1;

    shadow->levels = 0;
    shadow->stock[depth] = page;
    shadow->copy[depth] = shadow->copy[0];
    for (unsigned int level = depth; level > 0; --level) {
        struct fm_menu_node *stock = ancestors[level - 1];
        struct fm_menu_node *parent = copy_node(shadow, stock);
        struct fm_menu_row *rows = copy_rows(shadow, stock);
        if (!parent || !rows)
            return -1;
        rows[indices[level - 1]].child = shadow->copy[level];
        shadow->copy[level]->parent = parent;
        parent->children = rows;
        shadow->stock[level - 1] = stock;
        shadow->copy[level - 1] = parent;
    }
    shadow->levels = depth + 1;
    return 0;
}

struct fm_menu_node *fm_menu_shadow_map(const struct fm_menu_shadow *shadow, struct fm_menu_node *node)
{
    for (unsigned int level = 0; level < shadow->levels; level++)
        if (shadow->stock[level] == node)
            return shadow->copy[level];
    return node;
}

int fm_menu_shadow_owns(const struct fm_menu_shadow *shadow, const void *pointer)
{
    const unsigned char *at = pointer;
    return shadow->levels && at >= shadow->arena && at < shadow->arena + shadow->used;
}
