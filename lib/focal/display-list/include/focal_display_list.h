#ifndef FOCAL_DISPLAY_LIST_H
#define FOCAL_DISPLAY_LIST_H

/* Display lists: the retained content of compositor layers
 * (research/menu-ux/focal.md, section 1). Layout writes them; the GL
 * composer reads them. Each layer's list is a span of items, and of the text
 * its text items draw, in one arena shared by every layer. Freestanding: no
 * Clay, GL or allocator. */

#include <stdint.h>

/* Item coordinates are in 1/8 pixel units, in the owning layer's coordinates. */
#define FOCAL_DL_SUBPIXEL 8

enum Focal_DLOp {
    /* Fill `box` with `rgba`. arg: corner radii in whole pixels, one byte
     * each, top-left in the low byte, then top-right, bottom-left,
     * bottom-right. */
    FOCAL_DL_RECT,
    /* Stroke inside `box` with `rgba`. arg: side widths in whole pixels, one
     * byte each, left in the low byte, then right, top, bottom. a: corner
     * radius in whole pixels. b: the rounded corners, bit 0 top-left, then
     * top-right, bottom-left, bottom-right. */
    FOCAL_DL_BORDER,
    /* Draw UTF-8 text with its top-left at the box's top-left, in `rgba`.
     * a: font id, b: font size in pixels, c: letter spacing in pixels, as a
     * signed byte. arg: FOCAL_DL_TEXT_ARG(offset, length), the bytes' place in
     * the arena's text. The box is the text's measured extent. */
    FOCAL_DL_TEXT,
    /* Draw image asset `arg` (a vector or bitmap atlas id) stretched to the
     * box, tinted by `rgba` (0 means untinted). a: the paint set the artwork
     * draws with, when its element asked for a stock place's three colors;
     * 0 when the asset's ID supplies its own colors. */
    FOCAL_DL_IMAGE,
    /* A soft shadow around `box` in `rgba`. a: blur radius in whole pixels.
     * arg: vertical offset in whole pixels, as a signed 32-bit value. */
    FOCAL_DL_SHADOW,
    /* Intersect the clip with `box` until the matching FOCAL_DL_CLIP_POP. */
    FOCAL_DL_CLIP_PUSH,
    FOCAL_DL_CLIP_POP,
    /* Draw sublayer `arg` (a layer index) here, with its own properties. */
    FOCAL_DL_SUBLAYER,
    /* Draw nothing. `box` is where element `arg` takes touches. */
    FOCAL_DL_HIT,
    /* Draw nothing. `box` is where element `arg` shows focus. */
    FOCAL_DL_FOCUS,
    /* Draw custom content with drawer `arg` into `box`. rgba is its value;
     * a, b and c are the low, middle and high bytes of its 24-bit param. */
    FOCAL_DL_CUSTOM,
    /* Fill `box`, square-cornered, shaded from `rgba` along its top edge to
     * `arg` (packed as rgba) along its bottom edge, or with c's
     * FOCAL_DL_GRADIENT_ACROSS from its left edge to its right edge. */
    FOCAL_DL_GRADIENT,
};

/* Set in an item's `op` byte (with the operation in the low bits): the item
 * is the layer's own frame decoration (its background or border), drawn in
 * frame coordinates, which bounds.origin does not scroll. Other items are
 * content. */
#define FOCAL_DL_IN_FRAME 0x80u
/* A FOCAL_DL_GRADIENT's c: shaded left to right instead of top to bottom. */
#define FOCAL_DL_GRADIENT_ACROSS 1u
#define FOCAL_DL_OP(item) ((enum Focal_DLOp)((item)->op & 0x7fu))

/* 1 when `op` puts pixels on the screen (not a clip, sublayer or region). */
static inline int Focal_DLOp_paints(enum Focal_DLOp op)
{
    return op == FOCAL_DL_RECT || op == FOCAL_DL_BORDER || op == FOCAL_DL_TEXT ||
           op == FOCAL_DL_IMAGE || op == FOCAL_DL_SHADOW || op == FOCAL_DL_CUSTOM ||
           op == FOCAL_DL_GRADIENT;
}

/* 20 bytes. Fields an operation does not name are zero. */
struct Focal_DLItem {
    uint8_t op, a, b, c;
    int16_t x, y, w, h;
    uint32_t rgba; /* red in the low byte, then green, blue, alpha */
    uint32_t arg;
};

#define FOCAL_DL_TEXT_MAX_BYTES 255u
#define FOCAL_DL_TEXT_ARG(offset, length) \
    ((uint32_t)(offset) | (uint32_t)(length) << 24)
#define FOCAL_DL_TEXT_OFFSET(arg) ((arg) & 0xffffffu)
#define FOCAL_DL_TEXT_LENGTH(arg) ((arg) >> 24)

/* A layer's list: items [first, first + count) and text bytes
 * [text_first, text_first + text_bytes) of the arena. An empty span has
 * count 0 and text_bytes 0. */
struct Focal_DLSpan {
    uint32_t first, count;
    uint32_t text_first, text_bytes;
};

/* The arena every layer's list lives in. Spans are allocated at the used
 * ends; a replaced span leaves a hole until Focal_DLArena_compact. */
struct Focal_DLArena {
    struct Focal_DLItem *items;
    uint32_t item_capacity, items_used;
    char *text;
    uint32_t text_capacity, text_used;
};

/* Text offsets are 24 bits: text past FOCAL_DL_TEXT_OFFSET_LIMIT is refused. */
#define FOCAL_DL_TEXT_OFFSET_LIMIT 0xffffffu

void Focal_DLArena_init(struct Focal_DLArena *arena,
                       struct Focal_DLItem *items, uint32_t item_capacity,
                       char *text, uint32_t text_capacity);

/* A list being written: items and text are appended at the arena's used
 * ends, after every live span. Only one writer is open at a time. */
struct Focal_DLWriter {
    struct Focal_DLArena *arena;
    uint32_t first, text_first;
    int overflow;
};

void Focal_DLWriter_begin(struct Focal_DLWriter *writer,
                         struct Focal_DLArena *arena);
/* Append one item; return a pointer to it, or 0 (and set overflow) when the
 * arena is full. Overflow is sticky: every later write returns 0. */
struct Focal_DLItem *Focal_DL_write(struct Focal_DLWriter *writer,
                                 enum Focal_DLOp op);
/* Append a text item whose bytes are copied into the arena's text. Return
 * the item, or 0 (and set overflow) when the arena is full or length exceeds
 * FOCAL_DL_TEXT_MAX_BYTES. */
struct Focal_DLItem *Focal_DL_writeText(struct Focal_DLWriter *writer,
                                      const char *utf8, uint32_t length);
/* Finish and close the list. On success store its span and return 0; on
 * overflow return -1, leave *span unchanged and give the written space back.
 * A span's text is in the same order as its text items. */
int Focal_DLWriter_end(struct Focal_DLWriter *writer, struct Focal_DLSpan *span);

/* Move the live spans named in spans[0..count) (distinct, non-null) to the
 * start of the arena,
 * in order of their current positions, update each span, and rewrite the
 * text offsets of their text items to the moved text. Spans with count 0 and
 * text_bytes 0 are left as they are. Every span not named is dropped. Call
 * only while no frame built from the arena is in flight. It needs no scratch
 * storage and takes time quadratic in count, which is at most a layer table. */
void Focal_DLArena_compact(struct Focal_DLArena *arena,
                          struct Focal_DLSpan *const *spans, uint32_t count);

/* 1 when spans `a` and `b` of the arena paint the same pixels: their painting
 * and clip items are equal in order, text compared by its bytes rather than
 * its arena offset. Sublayer, hit and focus items are ignored: they put no
 * pixels of the span's own on screen (a sublayer damages its own box). */
int Focal_DLSpan_paintsSame(const struct Focal_DLArena *arena,
                            const struct Focal_DLSpan *a,
                            const struct Focal_DLSpan *b);

/* The first of a text item's FOCAL_DL_TEXT_LENGTH(item->arg) bytes. */
static inline const char *Focal_DL_text(const struct Focal_DLArena *arena,
                                      const struct Focal_DLItem *item)
{
    return arena->text + FOCAL_DL_TEXT_OFFSET(item->arg);
}

#endif
