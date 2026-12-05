/* Display list arena, writer and compaction. The contract is in
 * include/focal_display_list.h. */
#include "focal_display_list.h"

#include <string.h>



static int span_is_live(const struct Focal_DLSpan *span)
{
    return span->count != 0 || span->text_bytes != 0;
}

void Focal_DLArena_init(struct Focal_DLArena *arena,
                       struct Focal_DLItem *items, uint32_t item_capacity,
                       char *text, uint32_t text_capacity)
{
    arena->items = items;
    arena->item_capacity = item_capacity;
    arena->items_used = 0;
    arena->text = text;
    arena->text_capacity = text_capacity;
    arena->text_used = 0;
}

void Focal_DLWriter_begin(struct Focal_DLWriter *writer,
                         struct Focal_DLArena *arena)
{
    writer->arena = arena;
    writer->first = arena->items_used;
    writer->text_first = arena->text_used;
    writer->overflow = 0;
}

/* Once a list overflows, nothing more is appended to it: writer_end gives
 * back everything it wrote, so later items would only be discarded. */
struct Focal_DLItem *Focal_DL_write(struct Focal_DLWriter *writer,
                                 enum Focal_DLOp op)
{
    struct Focal_DLArena *arena = writer->arena;
    struct Focal_DLItem *item;

    if (writer->overflow || arena->items_used >= arena->item_capacity) {
        writer->overflow = 1;
        return 0;
    }
    item = &arena->items[arena->items_used++];
    memset(item, 0, sizeof *item);
    item->op = (uint8_t)op;
    return item;
}

struct Focal_DLItem *Focal_DL_writeText(struct Focal_DLWriter *writer,
                                      const char *utf8, uint32_t length)
{
    struct Focal_DLArena *arena = writer->arena;
    uint32_t offset = arena->text_used;
    struct Focal_DLItem *item;

    /* The text must fit the arena, the 8-bit length and the 24-bit offset. */
    if (writer->overflow || length > FOCAL_DL_TEXT_MAX_BYTES
        || length > arena->text_capacity - arena->text_used
        || offset > FOCAL_DL_TEXT_OFFSET_LIMIT - length) {
        writer->overflow = 1;
        return 0;
    }
    item = Focal_DL_write(writer, FOCAL_DL_TEXT);
    if (!item)
        return 0;
    if (length)
        memcpy(arena->text + offset, utf8, length);
    arena->text_used += length;
    item->arg = FOCAL_DL_TEXT_ARG(offset, length);
    return item;
}

int Focal_DLWriter_end(struct Focal_DLWriter *writer, struct Focal_DLSpan *span)
{
    struct Focal_DLArena *arena = writer->arena;

    if (writer->overflow) {
        arena->items_used = writer->first;
        arena->text_used = writer->text_first;
        return -1;
    }
    span->first = writer->first;
    span->count = arena->items_used - writer->first;
    span->text_first = writer->text_first;
    span->text_bytes = arena->text_used - writer->text_first;
    return 0;
}

/* Spans are visited in ascending order of their item position. Each pass
 * picks the lowest live position above the last one moved, so no scratch
 * storage is needed and the caller's array stays untouched. A moved span
 * now starts at or below the last position moved, so it is never picked
 * again. Items and text are in the same order (the writer appends both in
 * step, and compaction preserves that), so each move slides down over
 * ground that is already free. */
void Focal_DLArena_compact(struct Focal_DLArena *arena,
                          struct Focal_DLSpan *const *spans, uint32_t count)
{
    uint32_t items_end = 0, text_end = 0;
    uint32_t cursor = 0;
    int moved_any = 0;

    for (;;) {
        struct Focal_DLSpan *next = 0;
        uint32_t i, j;

        for (i = 0; i < count; i++) {
            struct Focal_DLSpan *span = spans[i];

            if (!span || !span_is_live(span))
                continue;
            if (moved_any && span->first <= cursor)
                continue;
            if (!next || span->first < next->first)
                next = span;
        }
        if (!next)
            break;

        cursor = next->first;
        moved_any = 1;
        if (next->count)
            memmove(&arena->items[items_end], &arena->items[cursor],
                    next->count * sizeof arena->items[0]);
        if (next->text_bytes)
            memmove(arena->text + text_end, arena->text + next->text_first,
                    next->text_bytes);
        for (j = 0; j < next->count; j++) {
            struct Focal_DLItem *item = &arena->items[items_end + j];

            if (FOCAL_DL_OP(item) == FOCAL_DL_TEXT) {
                uint32_t offset = FOCAL_DL_TEXT_OFFSET(item->arg);

                item->arg = FOCAL_DL_TEXT_ARG(
                    offset - next->text_first + text_end,
                    FOCAL_DL_TEXT_LENGTH(item->arg));
            }
        }
        next->first = items_end;
        next->text_first = text_end;
        items_end += next->count;
        text_end += next->text_bytes;
    }
    arena->items_used = items_end;
    arena->text_used = text_end;
}

/* The next item at or after `i` of the span that paints or clips. */
static uint32_t next_drawing(const struct Focal_DLArena *arena,
                             const struct Focal_DLSpan *span, uint32_t i)
{
    for (; i < span->count; ++i) {
        enum Focal_DLOp op = FOCAL_DL_OP(&arena->items[span->first + i]);
        if (Focal_DLOp_paints(op) || op == FOCAL_DL_CLIP_PUSH || op == FOCAL_DL_CLIP_POP)
            break;
    }
    return i;
}

int Focal_DLSpan_paintsSame(const struct Focal_DLArena *arena,
                            const struct Focal_DLSpan *a,
                            const struct Focal_DLSpan *b)
{
    uint32_t i = next_drawing(arena, a, 0), j = next_drawing(arena, b, 0);
    for (; i < a->count && j < b->count;
         i = next_drawing(arena, a, i + 1), j = next_drawing(arena, b, j + 1)) {
        const struct Focal_DLItem *x = arena->items + a->first + i;
        const struct Focal_DLItem *y = arena->items + b->first + j;
        if (FOCAL_DL_OP(x) != FOCAL_DL_TEXT) {
            if (memcmp(x, y, sizeof *x)) return 0;
            continue;
        }
        if (x->op != y->op || x->a != y->a || x->b != y->b || x->c != y->c ||
            x->x != y->x || x->y != y->y || x->w != y->w || x->h != y->h ||
            x->rgba != y->rgba ||
            FOCAL_DL_TEXT_LENGTH(x->arg) != FOCAL_DL_TEXT_LENGTH(y->arg) ||
            memcmp(Focal_DL_text(arena, x), Focal_DL_text(arena, y),
                   FOCAL_DL_TEXT_LENGTH(x->arg)))
            return 0;
    }
    return i == a->count && j == b->count;
}
