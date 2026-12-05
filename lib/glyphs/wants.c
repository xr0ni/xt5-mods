#include "include/x70_glyphs.h"

int x70_glyph_wants_add(struct x70_glyph_wants *w, unsigned int code, unsigned int size)
{
    unsigned int head = w->head, tail = w->tail, i;
    struct x70_glyph_want *entry;
    for (i = tail; i != head; ++i) {
        entry = &w->entries[i & (X70_GLYPH_WANTS - 1)];
        if (entry->code == code && entry->size == size) return 0;
    }
    if (head - tail == X70_GLYPH_WANTS) {
        ++w->dropped;
        return -1;
    }
    entry = &w->entries[head & (X70_GLYPH_WANTS - 1)];
    entry->code = code;
    entry->size = size;
    __sync_synchronize();
    w->head = head + 1;
    return 0;
}

int x70_glyph_wants_take(struct x70_glyph_wants *w, struct x70_glyph_want *out)
{
    unsigned int tail = w->tail;
    if (tail == w->head) return 0;
    *out = w->entries[tail & (X70_GLYPH_WANTS - 1)];
    __sync_synchronize();
    w->tail = tail + 1;
    return 1;
}

int x70_glyph_wants_pending(const struct x70_glyph_wants *w)
{
    return w->head != w->tail;
}
