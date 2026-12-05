/* The compositor's layer tree: properties, change marks, damage and hit
 * testing. The contract is in include/focal_layer_tree.h. Maps are composed
 * from the tree on demand, and nothing here allocates. */
#include "focal_layer_tree.h"

#include <string.h>

/* Pieces of damage waiting to be merged into the disjoint list. */
#define DAMAGE_PIECES 64u

/* Screen or content rectangle: [left, right) x [top, bottom). */
struct rect {
    int left, top, right, bottom;
};

static const struct Focal_LayerMap identity_map = {1.0f, 1.0f, 0.0f, 0.0f, 1.0f};

static struct rect rect_of(const int16_t box[4])
{
    struct rect r = {box[0], box[1], box[2], box[3]};
    return r;
}

static int is_empty(struct rect r)
{
    return r.left >= r.right || r.top >= r.bottom;
}

/* Store `r` in a box; an empty rectangle is stored as all zeros. */
static void store_box(int16_t box[4], struct rect r)
{
    if (is_empty(r)) {
        memset(box, 0, 4 * sizeof box[0]);
        return;
    }
    box[0] = (int16_t)r.left;
    box[1] = (int16_t)r.top;
    box[2] = (int16_t)r.right;
    box[3] = (int16_t)r.bottom;
}

static struct rect intersect(struct rect a, struct rect b)
{
    struct rect r = {
        a.left > b.left ? a.left : b.left,
        a.top > b.top ? a.top : b.top,
        a.right < b.right ? a.right : b.right,
        a.bottom < b.bottom ? a.bottom : b.bottom,
    };
    return r;
}

static struct rect join(struct rect a, struct rect b)
{
    struct rect r = {
        a.left < b.left ? a.left : b.left,
        a.top < b.top ? a.top : b.top,
        a.right > b.right ? a.right : b.right,
        a.bottom > b.bottom ? a.bottom : b.bottom,
    };
    return r;
}

static int overlaps(struct rect a, struct rect b)
{
    return a.left < b.right && b.left < a.right &&
        a.top < b.bottom && b.top < a.bottom;
}

/* Whether `a` and `b` share an edge of equal span, so their union is exactly
 * their two areas. */
static int joinable(struct rect a, struct rect b)
{
    return (a.left == b.left && a.right == b.right &&
            (a.bottom == b.top || b.bottom == a.top)) ||
        (a.top == b.top && a.bottom == b.bottom &&
         (a.right == b.left || b.right == a.left));
}

/* The up to four pieces of `r` outside `cut`, which overlaps it. */
static unsigned int subtract(struct rect r, struct rect cut,
                             struct rect *pieces)
{
    unsigned int count = 0;
    int top = r.top > cut.top ? r.top : cut.top;
    int bottom = r.bottom < cut.bottom ? r.bottom : cut.bottom;
    if (r.top < cut.top)
        pieces[count++] = (struct rect){r.left, r.top, r.right, cut.top};
    if (cut.bottom < r.bottom)
        pieces[count++] = (struct rect){r.left, cut.bottom, r.right, r.bottom};
    if (r.left < cut.left)
        pieces[count++] = (struct rect){r.left, top, cut.left, bottom};
    if (cut.right < r.right)
        pieces[count++] = (struct rect){cut.right, top, r.right, bottom};
    return count;
}

/* Merge everything into one bounding rectangle, the damage list's overflow. */
static unsigned int collapse(int16_t (*out)[4], unsigned int count,
                             const struct rect *pending, unsigned int waiting,
                             struct rect piece)
{
    struct rect all = piece;
    unsigned int i;
    for (i = 0; i < waiting; ++i) all = join(all, pending[i]);
    for (i = 0; i < count; ++i) all = join(all, rect_of(out[i]));
    store_box(out[0], all);
    return 1;
}

/* Add `damage` to the disjoint list out[0..count) and return the new count.
 * Only the parts of it no listed rectangle covers are added, and a part that
 * extends a listed rectangle along a shared edge of equal span joins it. When
 * the list is full, everything collapses into one bounding rectangle. */
static unsigned int add_damage(int16_t (*out)[4], unsigned int count,
                               unsigned int capacity, struct rect damage)
{
    struct rect pending[DAMAGE_PIECES];
    unsigned int waiting = 0, i;
    if (is_empty(damage)) return count;
    pending[waiting++] = damage;
    while (waiting) {
        struct rect piece = pending[--waiting];
        for (i = 0; i < count && !overlaps(rect_of(out[i]), piece); ++i) {}
        if (i < count) {
            if (waiting + 4u > DAMAGE_PIECES)
                return collapse(out, count, pending, waiting, piece);
            waiting += subtract(piece, rect_of(out[i]), pending + waiting);
            continue;
        }
        for (i = 0; i < count && !joinable(rect_of(out[i]), piece); ++i) {}
        if (i < count) {
            store_box(out[i], join(rect_of(out[i]), piece));
            continue;
        }
        if (count == capacity)
            return collapse(out, count, pending, waiting, piece);
        store_box(out[count++], piece);
    }
    return count;
}

/* Whether two screen rectangles differ. */
static int rect_differs(struct rect a, struct rect b)
{
    return a.left != b.left || a.top != b.top ||
        a.right != b.right || a.bottom != b.bottom;
}

/* Screen edges: a leading edge rounds down and a trailing edge rounds up,
 * and both clip to [0, limit]. */
static int leading_edge(float value, int limit)
{
    if (value <= 0.0f) return 0;
    if (value >= (float)limit) return limit;
    return (int)value;
}

static int trailing_edge(float value, int limit)
{
    int whole;
    if (value <= 0.0f) return 0;
    if (value >= (float)limit) return limit;
    whole = (int)value;
    return (float)whole < value ? whole + 1 : whole;
}

/* The screen rectangle that the local rectangle [x0, x1) x [y0, y1) covers
 * under `map`, rounded outward and clipped to the width x height screen. */
static struct rect screen_rect(const struct Focal_LayerMap *map,
                               float x0, float y0, float x1, float y1,
                               int width, int height)
{
    struct rect r = {0, 0, 0, 0};
    float left = map->scale_x * x0 + map->x;
    float right = map->scale_x * x1 + map->x;
    float top = map->scale_y * y0 + map->y;
    float bottom = map->scale_y * y1 + map->y;
    float swap;
    if (left > right) {
        swap = left;
        left = right;
        right = swap;
    }
    if (top > bottom) {
        swap = top;
        top = bottom;
        bottom = swap;
    }
    if (!(left < right && top < bottom)) return r;
    r.left = leading_edge(left, width);
    r.top = leading_edge(top, height);
    r.right = trailing_edge(right, width);
    r.bottom = trailing_edge(bottom, height);
    return r;
}

/* Compose the map from a layer's coordinates to the screen, through its
 * ancestors. A layer's own coordinates are its content coordinates when
 * `own_origin` is set, and its frame coordinates (its top-left at 0,0)
 * otherwise. Each step takes the point into the layer's frame coordinates by
 * subtracting its bounds origin, scales about its anchor, offsets by its
 * position and places it in its parent's content by its frame. */
static void compose_map(const struct Focal_LayerTree *tree, uint16_t index,
                        int own_origin, struct Focal_LayerMap *map)
{
    unsigned int depth = 0;
    *map = identity_map;
    while (index < tree->capacity) {
        const struct Focal_Layer *layer = &tree->layers[index];
        float sx = layer->scale_x, sy = layer->scale_y;
        int subtracts_origin = depth || own_origin;
        float origin_x = subtracts_origin ? layer->bounds_origin_x : 0.0f;
        float origin_y = subtracts_origin ? layer->bounds_origin_y : 0.0f;
        if (++depth > tree->capacity) return;
        map->x = layer->frame_x + layer->anchor_x - sx * layer->anchor_x +
            layer->position_x + sx * (map->x - origin_x);
        map->y = layer->frame_y + layer->anchor_y - sy * layer->anchor_y +
            layer->position_y + sy * (map->y - origin_y);
        map->scale_x *= sx;
        map->scale_y *= sy;
        map->opacity *= layer->opacity;
        if (layer->parent == FOCAL_LAYER_NONE) return;
        index = layer->parent;
    }
}

/* The next layer in pre-order (parent before children, children in order),
 * or FOCAL_LAYER_NONE after the last one. Only live layers are reachable. */
static uint16_t preorder_next(const struct Focal_LayerTree *tree, uint16_t index)
{
    const struct Focal_Layer *layers = tree->layers;
    if (layers[index].first_child != FOCAL_LAYER_NONE)
        return layers[index].first_child;
    while (index != 0) {
        if (layers[index].next_sibling != FOCAL_LAYER_NONE)
            return layers[index].next_sibling;
        index = layers[index].parent;
    }
    return FOCAL_LAYER_NONE;
}

/* Whether `index` is a live layer: reachable from the root. */
static int is_live(const struct Focal_LayerTree *tree, uint16_t index)
{
    uint16_t live;
    if (index >= tree->count) return 0;
    for (live = 0; live != FOCAL_LAYER_NONE; live = preorder_next(tree, live))
        if (live == index) return 1;
    return 0;
}

/* Whether `index` or an ancestor is hidden. */
static int hidden_in_chain(const struct Focal_LayerTree *tree, uint16_t index)
{
    for (; index != FOCAL_LAYER_NONE; index = tree->layers[index].parent)
        if (tree->layers[index].flags & FOCAL_LAYER_HIDDEN) return 1;
    return 0;
}

/* Whether `index` or an ancestor has changed its properties since the last
 * draw, so that its screen position may have changed. */
static int moved_in_chain(const struct Focal_LayerTree *tree, uint16_t index)
{
    for (; index != FOCAL_LAYER_NONE; index = tree->layers[index].parent)
        if (tree->layers[index].changes & FOCAL_LAYER_CHANGED_PROPERTIES)
            return 1;
    return 0;
}

/* The screen box a layer paints now: its frame under its frame map, grown
 * by its halo, clipped to its ancestors' masks and to the screen. Hidden and
 * transparent layers, and layers whose content draws nothing, paint nothing. `opacity` receives the composed opacity. */
static struct rect current_box(const struct Focal_LayerTree *tree, uint16_t index,
                               int width, int height, float *opacity)
{
    const struct Focal_Layer *layer = &tree->layers[index];
    struct Focal_LayerMap frame, mask_map;
    struct rect box = {0, 0, 0, 0};
    uint16_t ancestor;
    float halo = layer->halo;

    compose_map(tree, index, 0, &frame);
    if (opacity) *opacity = frame.opacity;
    if (!layer->paints || hidden_in_chain(tree, index) || !(frame.opacity > 0.0f) ||
        !(layer->width > 0.0f && layer->height > 0.0f) ||
        !(layer->width + 2.0f * halo > 0.0f && layer->height + 2.0f * halo > 0.0f))
        return box;
    box = screen_rect(&frame, -halo, -halo, layer->width + halo,
                      layer->height + halo, width, height);
    for (ancestor = layer->parent; ancestor != FOCAL_LAYER_NONE;
         ancestor = tree->layers[ancestor].parent) {
        const struct Focal_Layer *masking = &tree->layers[ancestor];
        if (!(masking->flags & FOCAL_LAYER_MASKS_TO_BOUNDS)) continue;
        compose_map(tree, ancestor, 0, &mask_map);
        box = intersect(box, screen_rect(&mask_map, 0.0f, 0.0f,
                                         masking->width, masking->height,
                                         width, height));
    }
    return is_empty(box) ? (struct rect){0, 0, 0, 0} : box;
}

/* Join a removed layer's drawn box into the tree's removed box. */
static void join_removed(struct Focal_LayerTree *tree, struct rect drawn)
{
    struct rect removed = rect_of(tree->removed_box);
    if (is_empty(drawn)) return;
    store_box(tree->removed_box,
              is_empty(removed) ? drawn : join(removed, drawn));
}

/* Free a layer and its subtree: their drawn boxes join the removed box, and
 * their slots join the free list. */
static void free_subtree(struct Focal_LayerTree *tree, uint16_t index)
{
    struct Focal_Layer *layers = tree->layers;
    uint16_t child = layers[index].first_child;
    while (child != FOCAL_LAYER_NONE) {
        uint16_t next = layers[child].next_sibling;
        free_subtree(tree, child);
        child = next;
    }
    join_removed(tree, rect_of(layers[index].drawn_box));
    /* A freed slot has no identity: nothing may find or own it by id. */
    layers[index].id = 0;
    layers[index].next_sibling = tree->free_list;
    tree->free_list = index;
}

/* Unlink `index` from the child list of `parent`. */
static void unlink_child(struct Focal_LayerTree *tree, uint16_t parent,
                         uint16_t index)
{
    uint16_t *link = &tree->layers[parent].first_child;
    while (*link != index) link = &tree->layers[*link].next_sibling;
    *link = tree->layers[index].next_sibling;
}

/* The child of `index`'s parent just before it, or FOCAL_LAYER_NONE. */
static uint16_t previous_sibling(const struct Focal_LayerTree *tree, uint16_t index)
{
    uint16_t previous = FOCAL_LAYER_NONE, child;
    for (child = tree->layers[tree->layers[index].parent].first_child;
         child != index && child != FOCAL_LAYER_NONE;
         child = tree->layers[child].next_sibling)
        previous = child;
    return previous;
}

static void mark(struct Focal_Layer *layer, unsigned int change)
{
    layer->changes |= (uint16_t)change;
}

static struct Focal_Layer *layer_at(struct Focal_LayerTree *tree, uint16_t index)
{
    return index < tree->capacity ? &tree->layers[index] : 0;
}

void Focal_LayerTree_init(struct Focal_LayerTree *tree, struct Focal_Layer *layers,
                         uint16_t capacity, struct Focal_DLArena *arena,
                         struct Focal_DLSpan **compact_spans)
{
    tree->layers = layers;
    tree->capacity = capacity;
    tree->count = 0;
    tree->free_list = FOCAL_LAYER_NONE;
    tree->arena = arena;
    tree->compact_spans = compact_spans;
    memset(tree->removed_box, 0, sizeof tree->removed_box);
}

uint16_t Focal_Layer_add(struct Focal_LayerTree *tree, uint16_t parent,
                       uint32_t id, uint16_t flags)
{
    struct Focal_Layer *layer;
    uint16_t index;

    if (parent == FOCAL_LAYER_NONE) {
        if (tree->count) return FOCAL_LAYER_NONE;
    } else if (!tree->count || !is_live(tree, parent)) {
        return FOCAL_LAYER_NONE;
    }
    if (tree->free_list != FOCAL_LAYER_NONE) {
        index = tree->free_list;
        tree->free_list = tree->layers[index].next_sibling;
    } else if (tree->count < tree->capacity) {
        index = tree->count++;
    } else {
        return FOCAL_LAYER_NONE;
    }

    layer = &tree->layers[index];
    memset(layer, 0, sizeof *layer);
    layer->id = id;
    layer->parent = parent;
    layer->first_child = FOCAL_LAYER_NONE;
    layer->next_sibling = FOCAL_LAYER_NONE;
    layer->flags = flags;
    layer->changes = FOCAL_LAYER_ADDED;
    layer->scale_x = 1.0f;
    layer->scale_y = 1.0f;
    layer->opacity = 1.0f;

    if (parent != FOCAL_LAYER_NONE) {
        uint16_t *link = &tree->layers[parent].first_child;
        while (*link != FOCAL_LAYER_NONE) link = &tree->layers[*link].next_sibling;
        *link = index;
    }
    return index;
}

void Focal_Layer_remove(struct Focal_LayerTree *tree, uint16_t index)
{
    if (!is_live(tree, index)) return;
    if (index == 0) {
        /* The root is the whole tree: removing it empties the table. */
        free_subtree(tree, 0);
        tree->count = 0;
        tree->free_list = FOCAL_LAYER_NONE;
        return;
    }
    unlink_child(tree, tree->layers[index].parent, index);
    free_subtree(tree, index);
}

void Focal_Layer_move(struct Focal_LayerTree *tree, uint16_t index,
                    uint16_t parent, uint16_t after)
{
    struct Focal_Layer *layers = tree->layers;
    struct Focal_Layer *layer;
    uint16_t old_parent, ancestor;

    if (index == 0 || after == index || !is_live(tree, index) ||
        !is_live(tree, parent))
        return;
    for (ancestor = parent; ancestor != FOCAL_LAYER_NONE;
         ancestor = layers[ancestor].parent)
        if (ancestor == index) return;
    if (after != FOCAL_LAYER_NONE &&
        (!is_live(tree, after) || layers[after].parent != parent))
        return;

    layer = &layers[index];
    old_parent = layer->parent;
    if (old_parent == parent && previous_sibling(tree, index) == after)
        return;

    unlink_child(tree, old_parent, index);
    if (after == FOCAL_LAYER_NONE) {
        layer->next_sibling = layers[parent].first_child;
        layers[parent].first_child = index;
    } else {
        layer->next_sibling = layers[after].next_sibling;
        layers[after].next_sibling = index;
    }
    layer->parent = parent;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

uint16_t Focal_Layer_find(const struct Focal_LayerTree *tree, uint32_t id)
{
    uint16_t index;
    /* Removal clears a slot's identity. Nonzero ids can be found directly
     * without following the tree's parent and sibling links. A zero id
     * additionally needs reachability, to distinguish it from freed slots. */
    for (index = 0; index < tree->count; ++index)
        if (tree->layers[index].id == id && (id || is_live(tree, index))) return index;
    return FOCAL_LAYER_NONE;
}

void Focal_Layer_setFrame(struct Focal_LayerTree *tree, uint16_t index,
                         float x, float y, float width, float height)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || (layer->frame_x == x && layer->frame_y == y &&
                   layer->width == width && layer->height == height))
        return;
    layer->frame_x = x;
    layer->frame_y = y;
    layer->width = width;
    layer->height = height;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setPosition(struct Focal_LayerTree *tree, uint16_t index,
                            float x, float y)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || (layer->position_x == x && layer->position_y == y))
        return;
    layer->position_x = x;
    layer->position_y = y;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setBoundsOrigin(struct Focal_LayerTree *tree, uint16_t index,
                                 float x, float y)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || (layer->bounds_origin_x == x && layer->bounds_origin_y == y))
        return;
    layer->bounds_origin_x = x;
    layer->bounds_origin_y = y;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setScale(struct Focal_LayerTree *tree, uint16_t index,
                         float scale_x, float scale_y,
                         float anchor_x, float anchor_y)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || (layer->scale_x == scale_x && layer->scale_y == scale_y &&
                   layer->anchor_x == anchor_x && layer->anchor_y == anchor_y))
        return;
    /* An anchor contributes anchor * (1 - scale) to the transform. Store
     * an anchor on an unscaled axis without damaging an unchanged subtree. */
    int moved = layer->scale_x != scale_x || layer->scale_y != scale_y ||
        (scale_x != 1.0f && layer->anchor_x != anchor_x) ||
        (scale_y != 1.0f && layer->anchor_y != anchor_y);
    layer->scale_x = scale_x;
    layer->scale_y = scale_y;
    layer->anchor_x = anchor_x;
    layer->anchor_y = anchor_y;
    if (moved) mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setOpacity(struct Focal_LayerTree *tree, uint16_t index,
                           float opacity)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || layer->opacity == opacity) return;
    layer->opacity = opacity;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setFlags(struct Focal_LayerTree *tree, uint16_t index,
                         uint16_t flags)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || layer->flags == flags) return;
    layer->flags = flags;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setHalo(struct Focal_LayerTree *tree, uint16_t index,
                        float halo)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    if (!layer || layer->halo == halo) return;
    layer->halo = halo;
    mark(layer, FOCAL_LAYER_CHANGED_PROPERTIES);
}

void Focal_Layer_setContent(struct Focal_LayerTree *tree, uint16_t index,
                           struct Focal_DLSpan span)
{
    struct Focal_Layer *layer = layer_at(tree, index);
    uint32_t i;
    int same;
    if (!layer) return;
    /* Content that paints the same, laid out again, damages nothing; its
     * sublayers damage their own boxes. */
    same = !(layer->changes & FOCAL_LAYER_ADDED) &&
        Focal_DLSpan_paintsSame(tree->arena, &layer->content, &span);
    layer->content = span;
    if (same) return;
    layer->paints = 0;
    for (i = 0; i < span.count && !layer->paints; ++i)
        layer->paints = (uint16_t)Focal_DLOp_paints(FOCAL_DL_OP(&tree->arena->items[span.first + i]));
    layer->content_revision++;
    layer->dirty_count = 0;
    mark(layer, FOCAL_LAYER_CHANGED_CONTENT);
}

void Focal_Layer_redraw(struct Focal_LayerTree *tree, uint16_t index)
{
    struct Focal_Layer *layer = index < tree->count ? layer_at(tree, index) : 0;
    if (!layer) return;
    layer->dirty_count = 0;
    mark(layer, FOCAL_LAYER_CHANGED_CONTENT);
}

void Focal_Layer_needsDisplayInRect(struct Focal_LayerTree *tree,
                                     uint16_t index, const int16_t rect[4])
{
    struct Focal_Layer *layer = layer_at(tree, index);
    struct rect merged;
    unsigned int i;
    if (!layer) return;
    if (layer->dirty_count < FOCAL_LAYER_DIRTY_RECTS) {
        memcpy(layer->dirty[layer->dirty_count], rect, sizeof layer->dirty[0]);
        layer->dirty_count++;
    } else {
        merged = rect_of(rect);
        for (i = 0; i < layer->dirty_count; ++i)
            merged = join(merged, rect_of(layer->dirty[i]));
        store_box(layer->dirty[0], merged);
        layer->dirty_count = 1;
    }
    mark(layer, FOCAL_LAYER_CHANGED_CONTENT);
}

void Focal_Layer_contentMap(const struct Focal_LayerTree *tree, uint16_t index,
                           struct Focal_LayerMap *map)
{
    compose_map(tree, index, 1, map);
}

void Focal_Layer_frameMap(const struct Focal_LayerTree *tree, uint16_t index,
                         struct Focal_LayerMap *map)
{
    compose_map(tree, index, 0, map);
}

unsigned int Focal_LayerTree_damage(const struct Focal_LayerTree *tree,
                                   int width, int height, int16_t (*out)[4],
                                   unsigned int count, unsigned int capacity)
{
    uint16_t index;

    if (!capacity) return 0;
    if (count > capacity) count = capacity;
    count = add_damage(out, count, capacity, rect_of(tree->removed_box));
    for (index = 0; tree->count && index != FOCAL_LAYER_NONE;
         index = preorder_next(tree, index)) {
        const struct Focal_Layer *layer = &tree->layers[index];
        unsigned int changes = layer->changes;
        int moved = moved_in_chain(tree, index);
        int repainted = changes & (FOCAL_LAYER_CHANGED_CONTENT | FOCAL_LAYER_ADDED);
        struct rect now;
        float opacity = 0.0f;

        if (!moved && !repainted) continue;
        now = current_box(tree, index, width, height, &opacity);
        /* A frame may move a layer and put it back, as the navigation and a
         * presentation both applying their pushes to one page do; the net
         * state is what the screen shows, so only that damages. Content that
         * moved under a mask it fills keeps its clipped box, so its origin
         * is compared too. */
        if (moved && !repainted &&
            !rect_differs(now, rect_of(layer->drawn_box)) &&
            opacity == layer->drawn_opacity &&
            layer->flags == layer->drawn_flags) {
            struct Focal_LayerMap content;
            compose_map(tree, index, 1, &content);
            if (content.x == layer->drawn_x && content.y == layer->drawn_y) continue;
        }
        if (moved || (changes & FOCAL_LAYER_ADDED) || !(changes & FOCAL_LAYER_CHANGED_CONTENT) ||
            !layer->dirty_count) {
            count = add_damage(out, count, capacity, rect_of(layer->drawn_box));
            count = add_damage(out, count, capacity, now);
            continue;
        }
        {
            struct Focal_LayerMap content;
            unsigned int r;
            compose_map(tree, index, 1, &content);
            for (r = 0; r < layer->dirty_count; ++r) {
                const int16_t *dirty = layer->dirty[r];
                if (dirty[2] <= dirty[0] || dirty[3] <= dirty[1]) continue;
                count = add_damage(out, count, capacity, intersect(
                    screen_rect(&content, dirty[0], dirty[1], dirty[2], dirty[3],
                                width, height), now));
            }
        }
    }
    return count;
}

void Focal_LayerTree_drawn(struct Focal_LayerTree *tree, int width, int height)
{
    uint16_t index;

    memset(tree->removed_box, 0, sizeof tree->removed_box);
    for (index = 0; tree->count && index != FOCAL_LAYER_NONE;
         index = preorder_next(tree, index)) {
        struct Focal_Layer *layer = &tree->layers[index];
        struct Focal_LayerMap content;
        float opacity = 0.0f;
        store_box(layer->drawn_box,
                  current_box(tree, index, width, height, &opacity));
        layer->drawn_opacity = opacity;
        layer->drawn_flags = layer->flags;
        compose_map(tree, index, 1, &content);
        layer->drawn_x = content.x;
        layer->drawn_y = content.y;
        layer->changes = 0;
        layer->dirty_count = 0;
    }
}

/* Whether the point lies in the layer's frame under `frame`. */
static int in_frame(const struct Focal_LayerMap *frame,
                    const struct Focal_Layer *layer, float x, float y)
{
    float local_x, local_y;
    if (!(frame->scale_x != 0.0f && frame->scale_y != 0.0f)) return 0;
    local_x = (x - frame->x) / frame->scale_x;
    local_y = (y - frame->y) / frame->scale_y;
    return local_x >= 0.0f && local_x < layer->width &&
        local_y >= 0.0f && local_y < layer->height;
}

static uint16_t hit_node(const struct Focal_LayerTree *tree, uint16_t index,
                         float x, float y);

/* The deepest hit among a layer's sublayers, in reverse paint order: hosted
 * children last, in child order; inline children before them, in the order of
 * the sublayer items in the parent's list. */
static uint16_t hit_sublayers(const struct Focal_LayerTree *tree, uint16_t parent,
                              float x, float y)
{
    const struct Focal_Layer *layers = tree->layers;
    const struct Focal_DLArena *arena = tree->arena;
    const struct Focal_DLSpan *span = &layers[parent].content;
    uint16_t hit = FOCAL_LAYER_NONE, child;
    uint32_t i;

    if (arena && span->count && span->first <= arena->items_used &&
        span->count <= arena->items_used - span->first) {
        for (i = 0; i < span->count; ++i) {
            const struct Focal_DLItem *item = &arena->items[span->first + i];
            uint16_t sublayer;
            uint16_t result;
            if (FOCAL_DL_OP(item) != FOCAL_DL_SUBLAYER || item->arg >= tree->capacity)
                continue;
            sublayer = (uint16_t)item->arg;
            if (layers[sublayer].parent != parent ||
                !(layers[sublayer].flags & FOCAL_LAYER_INLINE) ||
                !is_live(tree, sublayer))
                continue;
            result = hit_node(tree, sublayer, x, y);
            if (result != FOCAL_LAYER_NONE) hit = result;
        }
    }
    for (child = layers[parent].first_child; child != FOCAL_LAYER_NONE;
         child = layers[child].next_sibling) {
        uint16_t result;
        if (layers[child].flags & FOCAL_LAYER_INLINE) continue;
        result = hit_node(tree, child, x, y);
        if (result != FOCAL_LAYER_NONE) hit = result;
    }
    return hit;
}

/* The deepest layer under the point at or below `index`, which the caller
 * has already found inside its ancestors' masks. */
static uint16_t hit_node(const struct Focal_LayerTree *tree, uint16_t index,
                         float x, float y)
{
    const struct Focal_Layer *layer = &tree->layers[index];
    struct Focal_LayerMap frame;
    uint16_t hit;
    int inside;

    if (layer->flags & FOCAL_LAYER_HIDDEN) return FOCAL_LAYER_NONE;
    compose_map(tree, index, 0, &frame);
    if (!(frame.opacity > 0.0f)) return FOCAL_LAYER_NONE;
    inside = in_frame(&frame, layer, x, y);
    if (!(layer->flags & FOCAL_LAYER_MASKS_TO_BOUNDS) || inside) {
        hit = hit_sublayers(tree, index, x, y);
        if (hit != FOCAL_LAYER_NONE) return hit;
    }
    return inside && (layer->flags & FOCAL_LAYER_INTERACTIVE) ? index : FOCAL_LAYER_NONE;
}

uint16_t Focal_Layer_hitTest(const struct Focal_LayerTree *tree, float x,
                            float y, float *local_x, float *local_y)
{
    uint16_t index;
    struct Focal_LayerMap content;

    if (!tree->count) return FOCAL_LAYER_NONE;
    index = hit_node(tree, 0, x, y);
    if (index == FOCAL_LAYER_NONE) return FOCAL_LAYER_NONE;
    compose_map(tree, index, 1, &content);
    *local_x = (x - content.x) / content.scale_x;
    *local_y = (y - content.y) / content.scale_y;
    return index;
}

uint32_t Focal_Layer_hitRegion(const struct Focal_LayerTree *tree,
                              uint16_t index, float x, float y)
{
    const struct Focal_DLArena *arena = tree->arena;
    const struct Focal_DLSpan *span;
    uint32_t hit = 0, i;

    if (!arena || index >= tree->capacity) return 0;
    span = &tree->layers[index].content;
    if (span->first > arena->items_used ||
        span->count > arena->items_used - span->first)
        return 0;
    for (i = 0; i < span->count; ++i) {
        const struct Focal_DLItem *item = &arena->items[span->first + i];
        float x0, y0, x1, y1;
        if (FOCAL_DL_OP(item) != FOCAL_DL_HIT) continue;
        x0 = (float)item->x / FOCAL_DL_SUBPIXEL;
        y0 = (float)item->y / FOCAL_DL_SUBPIXEL;
        x1 = (float)(item->x + item->w) / FOCAL_DL_SUBPIXEL;
        y1 = (float)(item->y + item->h) / FOCAL_DL_SUBPIXEL;
        if (x >= x0 && x < x1 && y >= y0 && y < y1) hit = item->arg;
    }
    return hit;
}

void Focal_LayerTree_compact(struct Focal_LayerTree *tree)
{
    uint32_t live = 0;
    uint16_t index;

    for (index = 0; tree->count && index != FOCAL_LAYER_NONE;
         index = preorder_next(tree, index))
        tree->compact_spans[live++] = &tree->layers[index].content;
    Focal_DLArena_compact(tree->arena, tree->compact_spans, live);
}
