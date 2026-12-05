#ifndef FOCAL_LAYER_TREE_H
#define FOCAL_LAYER_TREE_H

/* The compositor's layer tree (research/menu-ux/focal.md, section 1):
 * Core Animation's layer properties, each layer's display list, change marks,
 * damage and hit testing. Layout and components change it on the UI task; the
 * GL composer reads it on VGLIB, never at the same time. Freestanding: no
 * Clay, GL or allocator. It knows nothing of menus, lists or input. */

#include <stdint.h>
#include "../../display-list/include/focal_display_list.h"

#define FOCAL_LAYER_NONE 0xffffu
#define FOCAL_LAYER_DIRTY_RECTS 2u

enum Focal_LayerFlags {
    /* Drawn at the FOCAL_DL_SUBLAYER item that names it in its parent's list.
     * Without it the layer is hosted: drawn after its parent's own items, in
     * child order. */
    FOCAL_LAYER_INLINE = 1u << 0,
    /* Core Animation's opaque: its content paints every pixel of its frame. */
    FOCAL_LAYER_OPAQUE = 1u << 1,
    /* Hides the layer and its descendants. */
    FOCAL_LAYER_HIDDEN = 1u << 2,
    /* Hit testing may return it. */
    FOCAL_LAYER_INTERACTIVE = 1u << 3,
    /* Its frame clips its content and sublayers (CA's masksToBounds). */
    FOCAL_LAYER_MASKS_TO_BOUNDS = 1u << 4,
};

/* What changed since the layer was last drawn (Focal_LayerTree_drawn). */
enum Focal_LayerChanges {
    FOCAL_LAYER_CHANGED_PROPERTIES = 1u << 0,
    FOCAL_LAYER_CHANGED_CONTENT = 1u << 1,
    FOCAL_LAYER_ADDED = 1u << 2,
};

/* Floats are pixels. Coordinates follow the plan's departures from Core
 * Animation: `frame` places the layer in its parent's content coordinates,
 * `position` offsets it from there, and `anchor` is relative to the frame's
 * top-left corner. A point p of the layer's content maps into its parent's
 * content as frame + anchor * (1 - scale) + position + scale * (p -
 * bounds_origin). Boxes are half-open. */
struct Focal_Layer {
    uint32_t id;      /* the element id of the component that declared it */
    uint16_t parent, first_child, next_sibling;
    uint16_t flags;   /* enum Focal_LayerFlags */
    uint16_t changes; /* enum Focal_LayerChanges */
    uint16_t dirty_count;
    uint16_t paints;  /* its content has items that put pixels on screen */
    uint16_t drawn_flags; /* `flags` as last drawn */
    float frame_x, frame_y, width, height;
    float bounds_origin_x, bounds_origin_y;
    float position_x, position_y;
    float scale_x, scale_y, anchor_x, anchor_y;
    float opacity;
    float halo; /* how far its content paints outside its frame */
    struct Focal_DLSpan content;
    uint32_t content_revision;
    /* setNeedsDisplayInRect since the last draw, in content coordinates; past
     * FOCAL_LAYER_DIRTY_RECTS they merge into their bounding rectangle. */
    int16_t dirty[FOCAL_LAYER_DIRTY_RECTS][4]; /* x0, y0, x1, y1 */
    /* As last drawn: the composed screen box including the halo, clipped to
     * the screen (x0, y0, x1, y1; empty when x1 <= x0), the composed
     * opacity, and where its content's origin was on screen. The clipped box
     * alone cannot show content moving under a mask it fills, as a scroll
     * view's content does. */
    int16_t drawn_box[4];
    float drawn_opacity;
    float drawn_x, drawn_y;
};

/* A composed map from a layer's coordinates to the screen. */
struct Focal_LayerMap {
    float scale_x, scale_y, x, y, opacity;
};

struct Focal_LayerTree {
    struct Focal_Layer *layers;
    uint16_t capacity, count; /* index 0 is the root once added */
    uint16_t free_list;       /* removed slots, linked through next_sibling */
    struct Focal_DLArena *arena;
    /* capacity entries, for Focal_LayerTree_compact */
    struct Focal_DLSpan **compact_spans;
    /* Set when a layer was removed since the last draw: its drawn box is
     * damage the next frame must repaint. */
    int16_t removed_box[4];
};

void Focal_LayerTree_init(struct Focal_LayerTree *tree, struct Focal_Layer *layers,
                         uint16_t capacity, struct Focal_DLArena *arena,
                         struct Focal_DLSpan **compact_spans);

/* Add a layer as the last child of `parent` (FOCAL_LAYER_NONE for the root,
 * which must be the first layer added). Properties start as Core Animation's
 * defaults: no offset or scroll, scale 1, opacity 1, empty frame and content.
 * Return its index, or FOCAL_LAYER_NONE when the table is full or a second
 * root is added. Ids are unique among live layers. */
uint16_t Focal_Layer_add(struct Focal_LayerTree *tree, uint16_t parent,
                       uint32_t id, uint16_t flags);
/* Remove a layer and its subtree; their content spans become arena holes and
 * their drawn boxes join removed_box. Removing the root empties the tree. */
void Focal_Layer_remove(struct Focal_LayerTree *tree, uint16_t index);
/* Move a layer to be the child of `parent` after `after` (FOCAL_LAYER_NONE: the
 * first child). Hosted children draw in this order. */
void Focal_Layer_move(struct Focal_LayerTree *tree, uint16_t index,
                    uint16_t parent, uint16_t after);
/* The index of the layer with element id `id`, or FOCAL_LAYER_NONE. */
uint16_t Focal_Layer_find(const struct Focal_LayerTree *tree, uint32_t id);

/* Property setters mark FOCAL_LAYER_CHANGED_PROPERTIES only when a value
 * changes. */
void Focal_Layer_setFrame(struct Focal_LayerTree *tree, uint16_t index,
                         float x, float y, float width, float height);
void Focal_Layer_setPosition(struct Focal_LayerTree *tree, uint16_t index,
                            float x, float y);
void Focal_Layer_setBoundsOrigin(struct Focal_LayerTree *tree, uint16_t index,
                                 float x, float y);
void Focal_Layer_setScale(struct Focal_LayerTree *tree, uint16_t index,
                         float scale_x, float scale_y,
                         float anchor_x, float anchor_y);
void Focal_Layer_setOpacity(struct Focal_LayerTree *tree, uint16_t index,
                           float opacity);
void Focal_Layer_setFlags(struct Focal_LayerTree *tree, uint16_t index,
                         uint16_t flags);
void Focal_Layer_setHalo(struct Focal_LayerTree *tree, uint16_t index,
                        float halo);

/* Replace a layer's display list with `span` (already written to the arena);
 * the old span becomes a hole. When the new list draws differently, advances
 * content_revision and marks FOCAL_LAYER_CHANGED_CONTENT, which repaints the
 * whole frame box; a list that paints the same (Focal_DLSpan_paintsSame)
 * changes nothing. */
void Focal_Layer_setContent(struct Focal_LayerTree *tree, uint16_t index,
                           struct Focal_DLSpan span);
/* Draw the layer again with its content unchanged (assets it drew blank
 * have arrived): damages its whole frame box. */
void Focal_Layer_redraw(struct Focal_LayerTree *tree, uint16_t index);
/* Core Animation's setNeedsDisplayInRect, after Focal_Layer_setContent: the
 * new content differs from the drawn content only inside `rect` (content
 * coordinates, x0, y0, x1, y1), which covers everything the change paints,
 * shadows included. The content change then damages only these rectangles. */
void Focal_Layer_needsDisplayInRect(struct Focal_LayerTree *tree,
                                     uint16_t index, const int16_t rect[4]);

/* The map of a layer's content (including its own bounds origin) and of its
 * frame (without it), composed through its ancestors. */
void Focal_Layer_contentMap(const struct Focal_LayerTree *tree, uint16_t index,
                           struct Focal_LayerMap *map);
void Focal_Layer_frameMap(const struct Focal_LayerTree *tree, uint16_t index,
                         struct Focal_LayerMap *map);

/* Rectangles of the width x height screen to repaint for the changes since
 * the last Focal_LayerTree_drawn: per changed layer its drawn and current
 * boxes (or its dirty rectangles mapped to the screen when only its content
 * changed and they are set), changes inherited by descendants, and
 * removed_box, added to the `count` disjoint rectangles already in `out`
 * (damage a frame that was not drawn left). Rectangles are disjoint and
 * merge into their bounding rectangle past `capacity`, which is at least 1.
 * Return the count; 0 means nothing changed. */
unsigned int Focal_LayerTree_damage(const struct Focal_LayerTree *tree,
                                   int width, int height, int16_t (*out)[4],
                                   unsigned int count, unsigned int capacity);
/* Record every layer's current box and opacity as drawn and clear the change
 * marks, dirty rectangles and removed_box. Call after a frame is drawn. */
void Focal_LayerTree_drawn(struct Focal_LayerTree *tree, int width, int height);

/* The deepest visible, interactive layer containing the screen point, in
 * reverse paint order, honoring masks and hidden or transparent ancestors;
 * the point in its content coordinates goes to *local_x, *local_y, ready for
 * Focal_Layer_hitRegion. Hosted children are above inline ones; inline ones
 * are above each other in the order of their sublayer items, and an inline
 * layer no item names is neither drawn nor hit. FOCAL_LAYER_NONE, with the
 * outputs untouched, when none does. */
uint16_t Focal_Layer_hitTest(const struct Focal_LayerTree *tree, float x,
                            float y, float *local_x, float *local_y);
/* The element id of the last FOCAL_DL_HIT item in the layer's own list that
 * contains the point in content coordinates, or 0. */
uint32_t Focal_Layer_hitRegion(const struct Focal_LayerTree *tree,
                              uint16_t index, float x, float y);

/* Compact the arena around every live layer's content. Call only while no
 * frame built from the tree is in flight. */
void Focal_LayerTree_compact(struct Focal_LayerTree *tree);

#endif
