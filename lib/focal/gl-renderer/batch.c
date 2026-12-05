#include "focal_layer_gl.h"
#include <limits.h>
#include <stdint.h>

/* The layer being drawn: its maps, and whether its opaque cover is recorded. */
struct layer_state {
    const struct Focal_Layer *layer;
    unsigned int nesting;
    struct Focal_LayerMap content, frame;
    int covered;
};

/* Clip nesting: masked layers and CLIP_PUSH items share one stack. */
enum { CLIP_DEPTH = 8, LAYER_NESTING = 16 };

struct builder {
    struct Focal_LayerGL *batch;
    const struct Focal_LayerTree *tree;
    const struct x70_glyphs *glyphs;
    const struct x70_vector_atlases *vectors;
    /* The map of the item being drawn: its layer's frame map for
     * FOCAL_DL_IN_FRAME items, else its content map. */
    const struct Focal_LayerMap *map;
    short clips[CLIP_DEPTH + 1][4];
    /* Each pushed clip's own right edge, before intersecting the outer ones:
     * a fitting text is checked against the clip it is laid out in. */
    short clip_right[CLIP_DEPTH + 1];
    unsigned int depth;
    int active_span;
    uint16_t layer; /* the layer whose items are drawn */
};

/* A box in its layer's coordinates, from an item's 1/8 pixel fields. */
struct item_box {
    float x, y, width, height;
};

static const struct Focal_LayerMap identity = {
    1.0f, 1.0f, 0.0f, 0.0f, 1.0f,
};

static int rounded(float value)
{
    return (int)(value >= 0 ? value + 0.5f : value - 0.5f);
}

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

/* An unscaled layer translates before rounding, so its commands land where a
 * fresh layout at the translated position would put them. A scaled layer
 * maps the rounded corners in append_quad. */
static int command_coordinate(const struct builder *builder, float value,
                              int vertical)
{
    if (builder->map->scale_x == 1.0f && builder->map->scale_y == 1.0f)
        value += vertical ? builder->map->y : builder->map->x;
    return rounded(value);
}

static int screen_coordinate(const struct builder *builder, float value,
                             int vertical)
{
    return rounded((vertical ? builder->map->scale_y :
                               builder->map->scale_x) * value +
                   (vertical ? builder->map->y : builder->map->x));
}

/* The first frame rectangle of an opaque layer at full opacity covers the
 * quads before it, clipped as its own quads are. */
static void record_cover(struct builder *builder, const struct item_box *box)
{
    struct Focal_LayerGL *batch = builder->batch;
    const short *clip = builder->clips[builder->depth];
    struct Focal_LayerGLCover *cover;
    int x0, y0, x1, y1;
    if (batch->cover_count >= FOCAL_LAYER_GL_LAYER_COVERS) return;
    /* Round the corners as the element's own quads round them. */
    x0 = command_coordinate(builder, box->x, 0);
    y0 = command_coordinate(builder, box->y, 1);
    x1 = command_coordinate(builder, box->x + box->width, 0);
    y1 = command_coordinate(builder, box->y + box->height, 1);
    if (builder->map->scale_x != 1.0f || builder->map->scale_y != 1.0f) {
        x0 = screen_coordinate(builder, (float)x0, 0);
        y0 = screen_coordinate(builder, (float)y0, 1);
        x1 = screen_coordinate(builder, (float)x1, 0);
        y1 = screen_coordinate(builder, (float)y1, 1);
    }
    if (x1 < x0) { int swap = x0; x0 = x1; x1 = swap; }
    if (y1 < y0) { int swap = y0; y0 = y1; y1 = swap; }
    x0 = maximum(x0, clip[0]); y0 = maximum(y0, clip[1]);
    x1 = minimum(x1, clip[2]); y1 = minimum(y1, clip[3]);
    if (x1 <= x0 || y1 <= y0) return;
    cover = &batch->covers[batch->cover_count++];
    cover->bounds[0] = (short)x0; cover->bounds[1] = (short)y0;
    cover->bounds[2] = (short)x1; cover->bounds[3] = (short)y1;
    cover->quad = (unsigned short)batch->quads;
}

static int start_span(struct builder *builder, unsigned int texture)
{
    struct Focal_LayerGL *batch = builder->batch;
    struct Focal_LayerGLSpan *span;
    unsigned int i;
    if (builder->active_span >= 0) {
        const struct Focal_LayerGLSpan *active =
            &batch->spans[builder->active_span];
        unsigned int i;
        if (active->texture != texture) builder->active_span = -1;
        else for (i = 0; i < 4; ++i) {
            if (active->clip[i] != builder->clips[builder->depth][i]) {
                builder->active_span = -1;
                break;
            }
        }
    }
    if (builder->active_span >= 0) return 0;
    if (batch->span_count >= FOCAL_LAYER_GL_SPANS) return -1;
    builder->active_span = (int)batch->span_count++;
    span = &batch->spans[builder->active_span];
    span->first = (unsigned short)batch->quads;
    span->count = 0;
    span->texture = (unsigned short)texture;
    for (i = 0; i < 4; ++i) span->clip[i] = builder->clips[builder->depth][i];
    return 0;
}

/* A quad painted `rgba` along its top edge and `to` along its bottom edge,
 * or with `across` along its left and right edges, shaded between. */
static int append_shaded_quad(struct builder *builder,
                              int x0, int y0, int x1, int y1,
                              int u0, int v0, int u1, int v1,
                              uint32_t rgba, uint32_t to, int across,
                              unsigned int texture)
{
    struct Focal_LayerGL *batch = builder->batch;
    struct Focal_LayerGLVertex *vertices;
    struct Focal_LayerGLSpan *span;
    float alpha = builder->map->opacity;
    /* The final alpha is the paint's alpha times its composed layer opacity.
     * A transparent quad blends nothing, so it is not emitted. */
    int final_alpha = maximum(0, minimum(255, rounded((float)(rgba >> 24) * alpha)));
    const int to_alpha = maximum(0, minimum(255, rounded((float)(to >> 24) * alpha)));
    struct Focal_LayerGLVertex vertex;
    if (x1 <= x0 || y1 <= y0) return 0;
    if (!final_alpha && !to_alpha) return 0;
    if (builder->map->scale_x != 1.0f || builder->map->scale_y != 1.0f) {
        x0 = screen_coordinate(builder, (float)x0, 0);
        y0 = screen_coordinate(builder, (float)y0, 1);
        x1 = screen_coordinate(builder, (float)x1, 0);
        y1 = screen_coordinate(builder, (float)y1, 1);
    }
    /* Retained navigation pages and lazy rows may lie wholly outside the
     * current scissor. Reject them before consuming a quad or texture span. */
    const short *clip = builder->clips[builder->depth];
    if (clip[2] <= clip[0] || clip[3] <= clip[1] || x0 == x1 || y0 == y1 ||
        maximum(x0, x1) <= clip[0] || minimum(x0, x1) >= clip[2] ||
        maximum(y0, y1) <= clip[1] || minimum(y0, y1) >= clip[3]) return 0;
    if (batch->quads >= FOCAL_LAYER_GL_QUADS) return -1;
    if (start_span(builder, texture)) return -1;
    /* Input corners are already rounded. Each quad shares four coordinate
     * endpoints and one paint, including in a scaled layer. */
    vertex = (struct Focal_LayerGLVertex){
        .x = (short)x0, .y = (short)y0, .u = (short)u0, .v = (short)v0,
        .rgba = {(unsigned char)rgba, (unsigned char)(rgba >> 8),
                 (unsigned char)(rgba >> 16), (unsigned char)final_alpha},
    };
    vertices = &batch->vertices[batch->quads * 4];
    const struct Focal_LayerGLVertex from = vertex;
    vertex.rgba[0] = (unsigned char)to; vertex.rgba[1] = (unsigned char)(to >> 8);
    vertex.rgba[2] = (unsigned char)(to >> 16); vertex.rgba[3] = (unsigned char)to_alpha;
    const struct Focal_LayerGLVertex shaded = vertex;
    /* Corners in order: top-left, top-right, bottom-right, bottom-left. */
    vertices[0] = from;
    vertices[1] = across ? shaded : from;
    vertices[1].x = (short)x1; vertices[1].u = (short)u1;
    vertices[2] = shaded;
    vertices[2].x = (short)x1; vertices[2].u = (short)u1;
    vertices[2].y = (short)y1; vertices[2].v = (short)v1;
    vertices[3] = across ? from : shaded;
    vertices[3].y = (short)y1; vertices[3].v = (short)v1;
    ++batch->quads;
    span = &batch->spans[builder->active_span];
    ++span->count;
    return 0;
}

static int append_quad(struct builder *builder,
                       int x0, int y0, int x1, int y1,
                       int u0, int v0, int u1, int v1,
                       uint32_t rgba, unsigned int texture)
{
    return append_shaded_quad(builder, x0, y0, x1, y1, u0, v0, u1, v1, rgba, rgba, 0,
                              texture);
}

/* Count samples from the circle center along one subpixel row. Moving down
 * the quadrant only extends the covered interval, so each boundary advances
 * at most 16*radius times over the entire tile. */
static unsigned int disk_extent(unsigned int extent, unsigned int limit,
                                 int remaining)
{
    while (extent < limit) {
        int dx = (int)(extent * 2 + 1);
        if (dx * dx > remaining) break;
        ++extent;
    }
    return extent;
}

static void add_disk_row(int *changes, unsigned int radius,
                          unsigned int extent, int sign)
{
    /* The interval ends at the circle center: full pixels to the right of
     * edge, plus at most one partial pixel on its left. Prefix-sum per row. */
    unsigned int edge = radius - extent / 16;
    int partial = (int)(extent % 16) * sign;
    changes[edge] += 16 * sign;
    if (partial) {
        changes[edge - 1] += partial;
        changes[edge] -= partial;
    }
}

static void raster_shape(struct Focal_LayerGL *batch, unsigned int radius,
                         unsigned int width, unsigned int x, unsigned int y)
{
    unsigned int i, j, sy, outer_extent = 0, inner_extent = 0;
    int outer = (int)(radius * 32), inner = (int)((radius - width) * 32);
    /* Original 16x16 sample centers are odd integers in units of 1/32 pixel.
     * For radius <= 64, dx^2+dy^2 < 2^23 in these units, so the old float
     * comparisons were exact too. Counting intervals preserves every alpha
     * byte, including subtracting the inner disk for a border. O(r^2+16r)
     * work replaces 256 distance tests per pixel; shape_tile caches (r,width). */
    for (j = 0; j < radius; ++j) {
        int changes[FOCAL_LAYER_GL_RADIUS + 1], covered = 0;
        for (i = 0; i <= radius; ++i) changes[i] = 0;
        for (sy = 0; sy < 16; ++sy) {
            int dy = (int)((radius - j) * 32 - sy * 2 - 1);
            int dy_squared = dy * dy;
            outer_extent = disk_extent(outer_extent, radius * 16,
                                        outer * outer - dy_squared);
            add_disk_row(changes, radius, outer_extent, 1);
            if (width) {
                inner_extent = disk_extent(inner_extent, (radius - width) * 16,
                                            inner * inner - dy_squared);
                add_disk_row(changes, radius, inner_extent, -1);
            }
        }
        for (i = 0; i < radius; ++i) {
            covered += changes[i];
            batch->atlas[(y + j) * FOCAL_LAYER_GL_ATLAS + x + i] =
                (unsigned char)((covered * 255 + 128) / 256);
        }
    }
}

/* Three symmetric cubics, normalized to the full 1.52866-radius footprint
 * in units of 1/4096. Their shared control points give equal first and
 * second derivatives at both joins and zero curvature at the edges. The
 * remaining degrees of freedom fit the UIKit outline in shapes_check.c. */
struct corner_point { int x, y; };
static const struct corner_point continuous_controls[10] = {
    {4096, 0}, {2928, 0}, {2196, 0}, {1586, 244},
    {976, 488}, {488, 976}, {244, 1586},
    {0, 2196}, {0, 2928}, {0, 4096}
};

static int corner_lerp(int a, int b, int t)
{
    return (a * (16 - t) + b * t + 8) / 16;
}

static int corner_cubic(int a, int b, int c, int d, int t)
{
    int ab = corner_lerp(a, b, t), bc = corner_lerp(b, c, t);
    int cd = corner_lerp(c, d, t);
    return corner_lerp(corner_lerp(ab, bc, t), corner_lerp(bc, cd, t), t);
}

/* A monotone polyline permits a single forward walk over the sample rows. */
static void continuous_polyline(struct corner_point *points)
{
    unsigned int segment, step, n = 0;
    for (segment = 0; segment < 3; ++segment) {
        const struct corner_point *p = continuous_controls + segment * 3;
        for (step = 0; step < 16; ++step) {
            points[n].x = corner_cubic(p[0].x, p[1].x, p[2].x, p[3].x, (int)step);
            points[n].y = corner_cubic(p[0].y, p[1].y, p[2].y, p[3].y, (int)step);
            ++n;
        }
    }
    points[n] = continuous_controls[9];
}

/* Number of covered 1/16-pixel samples from the right edge, on a row.
 * The inset curve shares the outer curve's endpoints on the two inner edges. */
static unsigned int continuous_extent(const struct corner_point *points,
                                      unsigned int size, unsigned int inset,
                                      unsigned int row, unsigned int *segment)
{
    unsigned int span = size - inset, normalized, edge;
    int x, dy;
    if (!span || row < inset * 16u) return 0;
    normalized = ((row - inset * 16u) * 2u + 1u) * 128u / span;
    if (normalized >= 4096u) return span * 16u;
    while (*segment < 47u && points[*segment + 1].y < (int)normalized) ++*segment;
    dy = points[*segment + 1].y - points[*segment].y;
    x = points[*segment].x;
    if (dy) x += (points[*segment + 1].x - x) *
                 ((int)normalized - points[*segment].y) / dy;
    edge = inset * 16u + ((unsigned int)x * span * 16u + 2048u) / 4096u;
    return size * 16u - edge;
}

static void raster_continuous(struct Focal_LayerGL *batch, unsigned int size,
                              unsigned int width, unsigned int x, unsigned int y)
{
    struct corner_point points[49];
    unsigned int i, j, sy, outer_segment = 0, inner_segment = 0;
    continuous_polyline(points);
    for (j = 0; j < size; ++j) {
        int changes[FOCAL_LAYER_GL_RADIUS + 1], covered = 0;
        for (i = 0; i <= size; ++i) changes[i] = 0;
        for (sy = 0; sy < 16; ++sy) {
            unsigned int row = j * 16u + sy;
            add_disk_row(changes, size, continuous_extent(points, size, 0, row, &outer_segment), 1);
            if (width) add_disk_row(changes, size,
                continuous_extent(points, size, width, row, &inner_segment), -1);
        }
        for (i = 0; i < size; ++i) {
            covered += changes[i];
            batch->atlas[(y + j) * FOCAL_LAYER_GL_ATLAS + x + i] =
                (unsigned char)((covered * 255 + 128) / 256);
        }
    }
}

enum { SHAPE_KIND_CIRCLE = 0, SHAPE_KIND_SHADOW = 1, SHAPE_KIND_CONTINUOUS = 2 };

/* Falloff profile of a shadow, integer and exact: a smoothstep from 0 at the
 * outer edge to 255 at `falloff` texels in, scaled by falloff^3. */
static unsigned int shadow_profile(unsigned int i, unsigned int falloff)
{
    unsigned int cube;
    if (i >= falloff) return 255u;
    cube = falloff * falloff * falloff;
    return (255u * (3u * i * i * falloff - 2u * i * i * i) + cube / 2u) / cube;
}

/* Shadow tiles are (falloff + 2) texels square. Texels 0..falloff-1 hold the
 * falloff of each corner and edge, and columns or rows falloff and falloff + 1
 * are the plateau, so edge quads may sample across one texel without leaving it. */
static void raster_shadow(struct Focal_LayerGL *batch, unsigned int falloff,
                          unsigned int x, unsigned int y)
{
    unsigned int size = falloff + 2u, i, j;
    for (j = 0; j < size; ++j) {
        unsigned int row = shadow_profile(j, falloff);
        for (i = 0; i < size; ++i) {
            unsigned int column = shadow_profile(i, falloff);
            batch->atlas[(y + j) * FOCAL_LAYER_GL_ATLAS + x + i] =
                (unsigned char)((row * column + 127u) / 255u);
        }
    }
}

/* Reserve a square cell of `size` texels in the atlas, shelf by shelf. */
static int allocate_cell(struct Focal_LayerGL *batch, unsigned int size,
                         unsigned int *cell_x, unsigned int *cell_y)
{
    unsigned int x = batch->shelf_x, y = batch->shelf_y;
    unsigned int shelf_height = batch->shelf_height;
    if (batch->shape_count >= FOCAL_LAYER_GL_SHAPES) return -1;
    if (x + size > FOCAL_LAYER_GL_ATLAS) {
        x = 0;
        y += shelf_height;
        shelf_height = 0;
    }
    if (y + size > FOCAL_LAYER_GL_ATLAS) return -1;
    batch->shelf_x = x + size;
    batch->shelf_y = y;
    batch->shelf_height = maximum((int)shelf_height, (int)size);
    *cell_x = x;
    *cell_y = y;
    return 0;
}

/* The atlas cell of a shape, rasterized on first use. */
static int shape_cell(struct Focal_LayerGL *batch, unsigned int kind,
                      unsigned int size, unsigned int width,
                      unsigned int *tile_x, unsigned int *tile_y)
{
    unsigned int i, x, y;
    for (i = 0; i < batch->shape_count; ++i) {
        if (batch->shapes[i].kind == kind && batch->shapes[i].radius == size &&
            batch->shapes[i].width == width) {
            *tile_x = batch->shapes[i].x;
            *tile_y = batch->shapes[i].y;
            return 0;
        }
    }
    if (!size || size > FOCAL_LAYER_GL_RADIUS || allocate_cell(batch, size + 2u, &x, &y)) return -1;
    ++x; ++y;
    batch->shapes[batch->shape_count].radius = (unsigned char)size;
    batch->shapes[batch->shape_count].width = (unsigned char)width;
    batch->shapes[batch->shape_count].x = (unsigned char)x;
    batch->shapes[batch->shape_count].y = (unsigned char)y;
    batch->shapes[batch->shape_count].kind = (unsigned char)kind;
    ++batch->shape_count;
    if (kind == SHAPE_KIND_SHADOW) raster_shadow(batch, width, x, y);
    else if (kind == SHAPE_KIND_CONTINUOUS) raster_continuous(batch, size, width, x, y);
    else raster_shape(batch, size, width, x, y);
    /* Linear sampling must never reach a neighboring cell as shadows
     * enlarge or a parent scales. Extend each edge through a one-texel gutter. */
    for (unsigned int row = 0; row < size + 2u; ++row) {
        unsigned int source_y = y + (row ? row > size ? size - 1u : row - 1u : 0);
        for (unsigned int column = 0; column < size + 2u; ++column) {
            unsigned int source_x = x + (column ? column > size ? size - 1u : column - 1u : 0);
            batch->atlas[(y - 1u + row) * FOCAL_LAYER_GL_ATLAS + x - 1u + column] =
                batch->atlas[source_y * FOCAL_LAYER_GL_ATLAS + source_x];
        }
    }
    *tile_x = x;
    *tile_y = y;
    return 0;
}

static unsigned int clamped_radius(float value, int width, int height)
{
    int max_radius = minimum(width, height) / 2;
    int radius;
    if (value <= 0 || max_radius <= 0) return 0;
    radius = rounded(value);
    return (unsigned int)minimum(radius, max_radius);
}

/* Corners may meet at the middle of a short side; their cells stay at most
 * 64 texels, with linear sampling when the screen footprint is larger. */
static unsigned int corner_extent(unsigned int radius, unsigned int requested,
                                  int width, int height, int *circle)
{
    int half = minimum(width, height) / 2;
    unsigned int extent;
    *circle = requested * 2u >= (unsigned int)minimum(width, height);
    if (*circle) return radius;
    extent = (radius * 152866u + 50000u) / 100000u;
    return (unsigned int)minimum((int)extent, half);
}

static int corner_quad(struct builder *builder, unsigned int corner,
                       int x0, int y0, int x1, int y1,
                       unsigned int radius, unsigned int width, int circle, uint32_t rgba)
{
    unsigned int tile_x, tile_y, size, cell_width;
    int right = (corner & 1) != 0;
    int bottom = (corner & 2) != 0;
    int r = (int)radius;
    if (!radius) return 0;
    size = (unsigned int)minimum((int)radius, FOCAL_LAYER_GL_RADIUS);
    cell_width = width ? maximum(1, (int)((width * size + radius / 2u) / radius)) : 0;
    if (cell_width > size) cell_width = size;
    if (shape_cell(builder->batch, circle ? SHAPE_KIND_CIRCLE : SHAPE_KIND_CONTINUOUS,
                   size, cell_width, &tile_x, &tile_y)) return -1;
    return append_quad(builder,
        right ? x1 - r : x0,
        bottom ? y1 - r : y0,
        right ? x1 : x0 + r,
        bottom ? y1 : y0 + r,
        right ? (int)tile_x + (int)size : (int)tile_x,
        bottom ? (int)tile_y + (int)size : (int)tile_y,
        right ? (int)tile_x : (int)tile_x + (int)size,
        bottom ? (int)tile_y : (int)tile_y + (int)size,
        rgba, 0);
}

static int rounded_box(struct builder *builder,
                       int x0, int y0, int x1, int y1,
                       const unsigned int radius[4], const int circle[4], uint32_t rgba)
{
    int points[6], count = 0, i, j;
    for (i = 0; i < 4; ++i) {
        if (corner_quad(builder, (unsigned int)i, x0, y0, x1, y1,
                        radius[i], 0, circle[i], rgba)) return -1;
    }
    points[count++] = y0;
    points[count++] = y0 + (int)radius[0];
    points[count++] = y0 + (int)radius[1];
    points[count++] = y1 - (int)radius[2];
    points[count++] = y1 - (int)radius[3];
    points[count++] = y1;
    for (i = 1; i < count; ++i) {
        int value = points[i];
        for (j = i; j > 0 && points[j - 1] > value; --j) points[j] = points[j - 1];
        points[j] = value;
    }
    for (i = 0; i + 1 < count; ++i) {
        int top = points[i], bottom = points[i + 1], left = 0, right = 0;
        if (bottom <= top) continue;
        if (top < y0 + (int)radius[0]) left = (int)radius[0];
        else if (top >= y1 - (int)radius[2]) left = (int)radius[2];
        if (top < y0 + (int)radius[1]) right = (int)radius[1];
        else if (top >= y1 - (int)radius[3]) right = (int)radius[3];
        if (append_quad(builder, x0 + left, top, x1 - right, bottom,
                        1, 1, 1, 1, rgba, 0)) return -1;
    }
    return 0;
}

static int solid_box(struct builder *builder, int x0, int y0,
                     int x1, int y1, uint32_t rgba)
{
    return append_quad(builder, x0, y0, x1, y1, 1, 1, 1, 1, rgba, 0);
}

/* RECT: corner radii are one byte each in arg, top-left lowest. */
static int draw_rectangle(struct builder *builder, const struct item_box *box,
                          const struct Focal_DLItem *item)
{
    int x0 = command_coordinate(builder, box->x, 0);
    int y0 = command_coordinate(builder, box->y, 1);
    int x1 = command_coordinate(builder, box->x + box->width, 0);
    int y1 = command_coordinate(builder, box->y + box->height, 1);
    unsigned int radius[4];
    int circle[4], i;
    int width = x1 - x0, height = y1 - y0;
    if (width <= 0 || height <= 0) return 0;
    radius[0] = item->arg & 0xffu;
    radius[1] = (item->arg >> 8) & 0xffu;
    radius[2] = (item->arg >> 16) & 0xffu;
    radius[3] = item->arg >> 24;
    if (!radius[0] && !radius[1] && !radius[2] && !radius[3])
        return solid_box(builder, x0, y0, x1, y1, item->rgba);
    for (i = 0; i < 4; ++i) {
        unsigned int requested = radius[i];
        radius[i] = corner_extent(clamped_radius((float)requested, width, height),
                                  requested, width, height, &circle[i]);
    }
    return rounded_box(builder, x0, y0, x1, y1, radius, circle, item->rgba);
}

/* GRADIENT: square, `rgba` at the top edge shading to `arg` at the bottom, or
 * left to right with FOCAL_DL_GRADIENT_ACROSS. */
static int draw_gradient(struct builder *builder, const struct item_box *box,
                         const struct Focal_DLItem *item)
{
    int x0 = command_coordinate(builder, box->x, 0);
    int y0 = command_coordinate(builder, box->y, 1);
    int x1 = command_coordinate(builder, box->x + box->width, 0);
    int y1 = command_coordinate(builder, box->y + box->height, 1);
    return append_shaded_quad(builder, x0, y0, x1, y1, 1, 1, 1, 1, item->rgba, item->arg,
                              item->c & FOCAL_DL_GRADIENT_ACROSS, 0);
}

/* BORDER: side widths are one byte each in arg, left lowest; a is the radius
 * of the corners b marks, bit 0 top-left. */
static int draw_border(struct builder *builder, const struct item_box *box,
                       const struct Focal_DLItem *item)
{
    int x0 = command_coordinate(builder, box->x, 0);
    int y0 = command_coordinate(builder, box->y, 1);
    int x1 = command_coordinate(builder, box->x + box->width, 0);
    int y1 = command_coordinate(builder, box->y + box->height, 1);
    int width = x1 - x0, height = y1 - y0;
    int left = (int)(item->arg & 0xffu), right = (int)((item->arg >> 8) & 0xffu);
    int top = (int)((item->arg >> 16) & 0xffu), bottom = (int)(item->arg >> 24);
    unsigned int radius[4];
    int rc, i, circle[4];
    if (width <= 0 || height <= 0) return 0;
    left = minimum(left, width); right = minimum(right, width);
    top = minimum(top, height); bottom = minimum(bottom, height);
    for (i = 0; i < 4; ++i) {
        unsigned int requested = item->b >> i & 1u ? item->a : 0u;
        radius[i] = corner_extent(clamped_radius((float)requested, width, height),
                                  requested, width, height, &circle[i]);
    }
    for (i = 0; i < 4; ++i) {
        unsigned int adjacent;
        if (!radius[i]) continue;
        if (i == 0) adjacent = maximum(left, top);
        else if (i == 1) adjacent = maximum(right, top);
        else if (i == 2) adjacent = maximum(left, bottom);
        else adjacent = maximum(right, bottom);
        if (!adjacent) continue;
        rc = corner_quad(builder, (unsigned int)i, x0, y0, x1, y1,
                         radius[i], adjacent, circle[i], item->rgba);
        if (rc) return -1;
    }
    rc = solid_box(builder, x0 + (int)radius[0], y0,
                   x1 - (int)radius[1], y0 + top, item->rgba);
    if (rc) return -1;
    rc = solid_box(builder, x0 + (int)radius[2], y1 - bottom,
                   x1 - (int)radius[3], y1, item->rgba);
    if (rc) return -1;
    rc = solid_box(builder, x0, radius[0] ? y0 + (int)radius[0] : y0 + top,
                   x0 + left, radius[2] ? y1 - (int)radius[2] : y1 - bottom, item->rgba);
    if (rc) return -1;
    return solid_box(builder, x1 - right, radius[1] ? y0 + (int)radius[1] : y0 + top,
                     x1, radius[3] ? y1 - (int)radius[3] : y1 - bottom, item->rgba);
}

/* One shadow piece: texel rectangle (u0,v0)-(u1,v1) of the shadow tile at
 * screen rectangle (x0,y0)-(x1,y1). Corners map the falloff texels to their
 * own corner; each edge samples one plateau texel beyond its falloff. */
static int shadow_quad(struct builder *builder, int x0, int y0, int x1, int y1,
                       int u0, int v0, int u1, int v1, uint32_t rgba)
{
    return append_quad(builder, x0, y0, x1, y1, u0, v0, u1, v1, rgba, 0);
}

/* SHADOW: a is the blur radius, arg the vertical offset as a signed value.
 * As a blurred box, the shadow is half its color at the box's edge and fades
 * across a band of the blur radius on each side, out to nothing and in to
 * the full color; corners are the product of their two edges. A box smaller
 * than the band narrows it. */
static int draw_shadow(struct builder *builder, const struct item_box *box,
                       const struct Focal_DLItem *item)
{
    const uint32_t rgba = item->rgba;
    const int32_t offset_y = (int32_t)item->arg;
    unsigned int tile_x, tile_y;
    int r, f, x0, y0, x1, y1, tx, ty, bx0, by0, bx1, by1;
    if (!item->a || !(box->width > 0.0f && box->height > 0.0f))
        return 0;
    bx0 = command_coordinate(builder, box->x, 0);
    by0 = command_coordinate(builder, box->y, 1) + offset_y;
    bx1 = command_coordinate(builder, box->x + box->width, 0);
    by1 = command_coordinate(builder, box->y + box->height, 1) + offset_y;
    r = (int)item->a;
    if (2 * r > bx1 - bx0) r = (bx1 - bx0) / 2;
    if (2 * r > by1 - by0) r = (by1 - by0) / 2;
    if (r <= 0) return 0;
    f = 2 * r; /* the band: r outside the edge and r inside */
    /* Gaussian coverage is low frequency. Store one texel for every two
     * display pixels and let the atlas's linear sampler reconstruct it. */
    int t = r;
    if (shape_cell(builder->batch, SHAPE_KIND_SHADOW, (unsigned int)t + 2u,
                   (unsigned int)t, &tile_x, &tile_y)) return -1;
    x0 = bx0 - r;
    y0 = by0 - r;
    x1 = bx1 + r;
    y1 = by1 + r;
    tx = (int)tile_x;
    ty = (int)tile_y;
    /* Corners: texel u runs from the outer edge inward, as corner_quad maps. */
    if (shadow_quad(builder, x0, y0, x0 + f, y0 + f, tx, ty, tx + t, ty + t, rgba) ||
        shadow_quad(builder, x1 - f, y0, x1, y0 + f, tx + t, ty, tx, ty + t, rgba) ||
        shadow_quad(builder, x0, y1 - f, x0 + f, y1, tx, ty + t, tx + t, ty, rgba) ||
        shadow_quad(builder, x1 - f, y1 - f, x1, y1, tx + t, ty + t, tx, ty, rgba))
        return -1;
    /* Edges: the falloff varies across the edge's width, and the plateau
     * texel varies along its length. */
    if (shadow_quad(builder, x0 + f, y0, x1 - f, y0 + f, tx + t, ty, tx + t + 1, ty + t, rgba) ||
        shadow_quad(builder, x0 + f, y1 - f, x1 - f, y1, tx + t, ty + t, tx + t + 1, ty, rgba) ||
        shadow_quad(builder, x0, y0 + f, x0 + f, y1 - f, tx, ty + t, tx + t, ty + t + 1, rgba) ||
        shadow_quad(builder, x1 - f, y0 + f, x1, y1 - f, tx + t, ty + t, tx, ty + t + 1, rgba))
        return -1;
    return shadow_quad(builder, x0 + f, y0 + f, x1 - f, y1 - f, 1, 1, 1, 1, rgba);
}

static void intersect_clip(short out[4], const short a[4], int x0, int y0, int x1, int y1)
{
    out[0] = (short)maximum(a[0], x0);
    out[1] = (short)maximum(a[1], y0);
    out[2] = (short)minimum(a[2], x1);
    out[3] = (short)minimum(a[3], y1);
}

void Focal_LayerGL_init(struct Focal_LayerGL *batch)
{
    unsigned int i, j;
    batch->image_count = 0;
    for (i = 0; i < FOCAL_LAYER_GL_CUSTOMS; ++i) batch->custom_state[i] = 0;
    batch->view_depth_bits = 0;
    batch->viewport_width = batch->viewport_height = 0;
    batch->quads = 0;
    batch->span_count = 0;
    batch->custom_count = 0;
    batch->cover_count = 0;
    batch->glyph_wants = 0;
    batch->glyph_pages = 0;
    batch->blank_glyphs = 0;
    batch->unfit_texts = 0;
    batch->blank_layer_count = 0;
    batch->blank_layer_overflow = 0;
    batch->draw_count = 0;
    batch->shape_count = 0;
    batch->shelf_x = 8;
    batch->shelf_y = 0;
    batch->shelf_height = 8;
    batch->shapes_uploaded = 0;
    batch->textures[0] = 0;
    batch->textures[1] = 0;
    batch->textures[2] = 0;
    batch->glyph_allocated = batch->glyph_uploaded = 0;
    batch->buffers[0] = batch->buffers[1] = 0;
    for (i = 0; i < FOCAL_LAYER_GL_ATLAS * FOCAL_LAYER_GL_ATLAS; ++i) batch->atlas[i] = 0;
    for (j = 0; j < 8; ++j)
        for (i = 0; i < 8; ++i) batch->atlas[j * FOCAL_LAYER_GL_ATLAS + i] = 255;
}

static int draw_layer(struct builder *builder, uint16_t index, unsigned int nesting);

/* `layer` drew a blank glyph or a missing image. */
static void note_blank(struct Focal_LayerGL *batch, uint16_t layer)
{
    for (unsigned int i = 0; i < batch->blank_layer_count; ++i)
        if (batch->blank_layers[i] == layer) return;
    if (batch->blank_layer_count < FOCAL_LAYER_GL_BLANK_LAYERS)
        batch->blank_layers[batch->blank_layer_count++] = layer;
    else
        batch->blank_layer_overflow = 1;
}

/* Only consulted on a miss. Prefer the original, uncondensed cell for a
 * fitted label, then the resident cell closest in height and width. */
static const struct x70_glyph *substitute_glyph(const struct x70_glyphs *atlas,
                                                 unsigned int code, unsigned int size)
{
    int height = X70_GLYPH_HEIGHT(size), width = X70_GLYPH_WIDTH(size);
    const struct x70_glyph *best = 0;
    int distance = 1024;
    if (width != height && (best = x70_glyphs_find(atlas, code, height))) return best;
    for (unsigned int i = 0; i < atlas->count; ++i) {
        const struct x70_glyph *cell = &atlas->glyphs[i];
        if (cell->code != code) continue;
        int dx = (int)X70_GLYPH_WIDTH(cell->size) - width;
        int dy = (int)X70_GLYPH_HEIGHT(cell->size) - height;
        int score = maximum(dx, -dx) + 2 * maximum(dy, -dy);
        if (score < distance) { best = cell; distance = score; }
    }
    return best;
}

/* A missing cell has no exact ink bounds yet. Allow the full offset and
 * bitmap range of an atlas cell so a glyph overhanging its origin can still
 * count as a miss, including the extra pixels drawn by synthetic weight.
 * The pen has already been translated for an unscaled map. */
static int missing_glyph_may_draw(const struct builder *builder, int pen, int y,
                                  unsigned int weight)
{
    int x0 = pen + SCHAR_MIN, x1 = pen + SCHAR_MAX + UCHAR_MAX + (int)weight;
    int y0 = y + SCHAR_MIN, y1 = y + SCHAR_MAX + UCHAR_MAX;
    if (builder->map->scale_x != 1.0f || builder->map->scale_y != 1.0f) {
        x0 = screen_coordinate(builder, (float)x0, 0);
        x1 = screen_coordinate(builder, (float)x1, 0);
        y0 = screen_coordinate(builder, (float)y0, 1);
        y1 = screen_coordinate(builder, (float)y1, 1);
    }
    const short *clip = builder->clips[builder->depth];
    return x0 != x1 && y0 != y1 && maximum(x0, x1) > clip[0] &&
           minimum(x0, x1) < clip[2] && maximum(y0, y1) > clip[1] &&
           minimum(y0, y1) < clip[3];
}

static int draw_text(struct builder *builder, const struct item_box *box,
                     const struct Focal_DLItem *item)
{
    const struct x70_glyphs *glyphs = builder->glyphs;
    unsigned int length = FOCAL_DL_TEXT_LENGTH(item->arg);
    const char *cursor, *end;
    int pen = command_coordinate(builder, box->x, 0);
    int y = command_coordinate(builder, box->y, 1);
    int letter_spacing = (int8_t)item->c;
    unsigned int size = x70_glyphs_font_size(item->a, item->b);
    unsigned int weight = X70_FONT_WEIGHT(item->a), blank = 0;

    /* Transparent text paints nothing. */
    if (!glyphs || !length || !(item->rgba >> 24)) return 0;
    cursor = Focal_DL_text(builder->tree->arena, item);
    end = cursor + length;
    while (cursor < end) {
        unsigned int code = x70_utf8_next(&cursor, end);
        const struct x70_glyph *glyph = x70_glyphs_find(glyphs, code, size);
        int advance;
        int x0, y0, x1, y1;
        if (glyph) {
            advance = x70_glyphs_advance(glyphs, glyph, letter_spacing);
            x0 = pen + glyph->left;
            y0 = y + glyph->top;
            x1 = x0 + glyph->w;
            y1 = y0 + glyph->h;
        } else {
            advance = FM_Glyph_estimatedAdvance(size, glyphs->tracking + letter_spacing);
            ++blank;
            if (builder->batch->glyph_wants)
                (void)x70_glyph_wants_add(builder->batch->glyph_wants, code, size);
            glyph = substitute_glyph(glyphs, code, size);
            if (!glyph) {
                if (missing_glyph_may_draw(builder, pen, y, weight)) {
                    note_blank(builder->batch, builder->layer);
                    ++builder->batch->blank_glyphs;
                }
                pen += advance;
                continue;
            }
            note_blank(builder->batch, builder->layer);
            float sx = (float)X70_GLYPH_WIDTH(size) / X70_GLYPH_WIDTH(glyph->size);
            float sy = (float)X70_GLYPH_HEIGHT(size) / X70_GLYPH_HEIGHT(glyph->size);
            if (X70_GLYPH_WIDTH(size) != X70_GLYPH_HEIGHT(size))
                advance = FM_Glyph_scaledAdvance(glyph, size, glyphs->tracking + letter_spacing);
            x0 = pen + rounded(glyph->left * sx);
            y0 = y + rounded(glyph->top * sy);
            x1 = pen + rounded((glyph->left + glyph->w) * sx);
            y1 = y + rounded((glyph->top + glyph->h) * sy);
        }
        {
            const unsigned int first = builder->batch->quads;
            int rc = append_quad(builder, x0, y0, x1, y1,
                                 glyph->x, glyph->y,
                                 glyph->x + glyph->w, glyph->y + glyph->h,
                                 item->rgba, 1u + glyph->page);
            if (rc) return rc;
            for (unsigned int offset = 1; offset <= weight; ++offset) {
                rc = append_quad(builder, x0 + offset, y0, x1 + offset,
                                 y1, glyph->x, glyph->y,
                                 glyph->x + glyph->w, glyph->y + glyph->h,
                                 item->rgba, 1u + glyph->page);
                if (rc) return rc;
            }
            /* Clipped glyphs and spaces emit no quad and do not keep a
             * whole atlas page resident for the current frame. */
            if (builder->batch->quads != first)
                builder->batch->glyph_pages |= 1u << glyph->page;
        }
        pen += advance;
    }
    if ((item->a & X70_FONT_FIT) && !blank && builder->depth &&
        builder->map->scale_x == 1.0f && pen > builder->clip_right[builder->depth] + 1)
        ++builder->batch->unfit_texts;
    return 0;
}

/* Texture rows of `vector`'s top and bottom edges: pages whose renderer
 * stores rows upward hold a cell's top row last. */
static void cell_rows(const struct x70_vector_atlases *atlases, unsigned int texture,
                      const struct x70_vector *vector, int *top, int *bottom)
{
    const struct x70_vectors *cache = x70_vector_atlas(atlases, texture);
    const int up = cache && cache->rows_bottom_up;
    *top = up ? vector->y + vector->h : vector->y;
    *bottom = up ? vector->y : vector->y + vector->h;
}

/* A cropped atlas cell covers the ink's sub-rect of the image box, so the
 * artwork keeps the offset it had in its canvas. */
static void cropped_box(const struct x70_vector *vector, const struct item_box *box,
                        float *x0, float *y0, float *x1, float *y1)
{
    *x0 = box->x;
    *y0 = box->y;
    *x1 = box->x + box->width;
    *y1 = box->y + box->height;
    if (!vector || !vector->canvas_w || !vector->canvas_h) return;
    *x0 = box->x + box->width * (float)vector->origin_x / vector->canvas_w;
    *x1 = box->x + box->width * (float)(vector->origin_x + vector->w) / vector->canvas_w;
    *y0 = box->y + box->height * (float)vector->origin_y / vector->canvas_h;
    *y1 = box->y + box->height * (float)(vector->origin_y + vector->h) / vector->canvas_h;
}

/* IMAGE: arg is the asset id and a the stock place's paint set; a zero tint
 * is white. The image fills its box: stock artwork is rasterized at the box's
 * size, and an entry that fills any width (an owned icon) is stretched. */
static int draw_image(struct builder *builder, const struct item_box *box,
                      const struct Focal_DLItem *item)
{
    unsigned int id = item->arg;
    unsigned int paint_set = item->a;
    unsigned int height = (unsigned int)rounded(box->height), texture = 0;
    unsigned int width = box->width > 0 ? (unsigned int)rounded(box->width) : 0;
    const struct x70_vector *vector;
    const uint32_t tint = item->rgba ? item->rgba : 0xffffffffu;
    float left, top, right_edge, bottom_edge;
    int x, y, right, bottom;

    if (!id || !height) return 0;
    vector = builder->vectors ? x70_vector_atlases_find_painted(builder->vectors, id, height,
                                                                width, paint_set, &texture) : 0;
    if (builder->vectors && !vector) return 0;
    cropped_box(vector, box, &left, &top, &right_edge, &bottom_edge);
    x = command_coordinate(builder, left, 0);
    y = command_coordinate(builder, top, 1);
    right = command_coordinate(builder, right_edge, 0);
    bottom = command_coordinate(builder, bottom_edge, 1);
    if (builder->vectors) {
        int top_row, bottom_row;
        cell_rows(builder->vectors, texture, vector, &top_row, &bottom_row);
        return append_quad(builder, x, y, right, bottom,
                           vector->x, top_row, vector->x + vector->w, bottom_row,
                           tint, FOCAL_LAYER_GL_VECTOR_TEXTURE + texture);
    }
    unsigned int quad = builder->batch->quads;
    builder->active_span = -1;
    int result = append_quad(builder, x, y, right, bottom, 0, 0, 0, 0, tint, 0);
    if (!result && builder->batch->quads != quad) {
        unsigned int index = builder->batch->image_count++;
        builder->batch->images[index].id = id;
        builder->batch->images[index].height = height;
        builder->batch->images[index].width = width;
        builder->batch->images[index].paint_set = paint_set;
        builder->batch->images[index].quad = quad;
        builder->batch->images[index].span = builder->active_span;
        builder->batch->images[index].layer = builder->layer;
    }
    builder->active_span = -1;
    return result;
}

/* Intersect the clip with `box` mapped by `map`, and push it. */
static int push_clip(struct builder *builder, const struct Focal_LayerMap *map,
                     const struct item_box *box)
{
    if (builder->depth >= CLIP_DEPTH) return -1;
    builder->map = map;
    intersect_clip(builder->clips[builder->depth + 1],
        builder->clips[builder->depth],
        screen_coordinate(builder, box->x, 0),
        screen_coordinate(builder, box->y, 1),
        screen_coordinate(builder, box->x + box->width, 0),
        screen_coordinate(builder, box->y + box->height, 1));
    builder->clip_right[builder->depth + 1] =
        (short)screen_coordinate(builder, box->x + box->width, 0);
    ++builder->depth;
    builder->active_span = -1;
    return 0;
}

static void pop_clips(struct builder *builder, unsigned int depth)
{
    if (builder->depth == depth) return;
    builder->depth = depth;
    builder->active_span = -1;
}

static int draw_custom(struct builder *builder, const struct item_box *box,
                       const struct Focal_DLItem *item)
{
    struct Focal_LayerGL *batch = builder->batch;
    struct Focal_LayerGLCustomFrame *frame;
    struct Focal_LayerGLSpan *span;
    int x0 = command_coordinate(builder, box->x, 0);
    int y0 = command_coordinate(builder, box->y, 1);
    int x1 = command_coordinate(builder, box->x + box->width, 0);
    int y1 = command_coordinate(builder, box->y + box->height, 1);
    if (builder->map->scale_x != 1.0f || builder->map->scale_y != 1.0f) {
        x0 = screen_coordinate(builder, (float)x0, 0);
        y0 = screen_coordinate(builder, (float)y0, 1);
        x1 = screen_coordinate(builder, (float)x1, 0);
        y1 = screen_coordinate(builder, (float)y1, 1);
    }
    if (batch->span_count >= FOCAL_LAYER_GL_SPANS || batch->custom_count >= FOCAL_LAYER_GL_SPANS) return -1;
    frame = &batch->custom[batch->custom_count].frame;
    frame->box[0] = (short)minimum(x0, x1); frame->box[1] = (short)minimum(y0, y1);
    frame->box[2] = (short)maximum(x0, x1); frame->box[3] = (short)maximum(y0, y1);
    for (unsigned int i = 0; i < 4; ++i) frame->scissor[i] = builder->clips[builder->depth][i];
    frame->opacity = builder->map->opacity;
    frame->value = item->rgba;
    frame->param = (uint32_t)item->a | (uint32_t)item->b << 8 | (uint32_t)item->c << 16;
    batch->custom[batch->custom_count].id = item->arg;
    span = &batch->spans[batch->span_count++];
    span->texture = FOCAL_LAYER_GL_CUSTOM_TEXTURE;
    span->first = (unsigned short)batch->custom_count++;
    span->count = 0;
    builder->active_span = -1;
    return 0;
}

static int draw_item(struct builder *builder, struct layer_state *state,
                     const struct Focal_DLItem *item)
{
    const enum Focal_DLOp op = FOCAL_DL_OP(item);
    const struct Focal_LayerMap *map = (item->op & FOCAL_DL_IN_FRAME) ?
        &state->frame : &state->content;
    struct item_box box;
    box.x = (float)item->x / FOCAL_DL_SUBPIXEL;
    box.y = (float)item->y / FOCAL_DL_SUBPIXEL;
    box.width = (float)item->w / FOCAL_DL_SUBPIXEL;
    box.height = (float)item->h / FOCAL_DL_SUBPIXEL;
    builder->map = map;
    /* The layer's first frame rectangle is its cover, as its own element's
     * first command was. */
    if (op == FOCAL_DL_RECT && (item->op & FOCAL_DL_IN_FRAME) && !state->covered) {
        state->covered = 1;
        if ((state->layer->flags & FOCAL_LAYER_OPAQUE) && map->opacity >= 1.0f)
            record_cover(builder, &box);
    }
    /* A transparent layer paints nothing: its paint items emit no quads. Clip
     * items still run so clip state stays balanced. */
    const short *clip = builder->clips[builder->depth];
    if (Focal_DLOp_paints(op) &&
        (map->opacity <= 0.0f || clip[2] <= clip[0] || clip[3] <= clip[1])) return 0;
    switch (op) {
    case FOCAL_DL_CUSTOM:
        return draw_custom(builder, &box, item);
    case FOCAL_DL_RECT:
        return draw_rectangle(builder, &box, item);
    case FOCAL_DL_GRADIENT:
        return draw_gradient(builder, &box, item);
    case FOCAL_DL_BORDER:
        return draw_border(builder, &box, item);
    case FOCAL_DL_TEXT:
        return draw_text(builder, &box, item);
    case FOCAL_DL_IMAGE:
        return draw_image(builder, &box, item);
    case FOCAL_DL_SHADOW:
        return draw_shadow(builder, &box, item);
    case FOCAL_DL_CLIP_PUSH:
        return push_clip(builder, map, &box);
    case FOCAL_DL_CLIP_POP:
        if (builder->depth) pop_clips(builder, builder->depth - 1);
        return 0;
    case FOCAL_DL_SUBLAYER: {
        if (item->arg >= builder->tree->count) return -1;
        const struct Focal_Layer *child = &builder->tree->layers[item->arg];
        /* Motion may remove or reparent a child after its parent's layout.
         * Match the hit-test walk: an inline reference belongs only to a live
         * inline child of this layer, including when a free slot is reused. */
        if (!child->id || !(child->flags & FOCAL_LAYER_INLINE) ||
            child->parent != (uint16_t)(state->layer - builder->tree->layers)) return 0;
        return draw_layer(builder, (uint16_t)item->arg, state->nesting + 1);
    }
    default:
        /* FOCAL_DL_HIT and FOCAL_DL_FOCUS draw nothing. */
        return 0;
    }
}

int Focal_LayerGL_prepareShapes(struct Focal_LayerGL *batch,
                                const struct Focal_LayerTree *tree)
{
    struct builder builder = {0};
    struct layer_state state = {0};
    builder.batch = batch;
    builder.tree = tree;
    builder.active_span = -1;
    state.frame = state.content = identity;
    state.covered = 1;
    /* The empty clip emits no quads; the paint routines still prepare their
     * atlas cells through the same sizing path used by ordinary batching. */
    for (unsigned int i = 0; i < tree->capacity; ++i) {
        const struct Focal_Layer *layer = &tree->layers[i];
        if (!layer->id) continue;
        state.layer = layer;
        for (unsigned int j = 0; j < layer->content.count; ++j) {
            const struct Focal_DLItem *item = &tree->arena->items[layer->content.first + j];
            enum Focal_DLOp op = FOCAL_DL_OP(item);
            if ((op == FOCAL_DL_RECT || op == FOCAL_DL_BORDER || op == FOCAL_DL_SHADOW) &&
                draw_item(&builder, &state, item)) return -1;
        }
    }
    return 0;
}

static int draw_layer(struct builder *builder, uint16_t index, unsigned int nesting)
{
    const struct Focal_LayerTree *tree = builder->tree;
    const struct Focal_Layer *layer = &tree->layers[index];
    struct layer_state state;
    unsigned int clip_depth = builder->depth, i;
    uint16_t child;
    int rc = 0;
    if (layer->flags & FOCAL_LAYER_HIDDEN) return 0;
    if (nesting >= LAYER_NESTING) return -1;
    state.layer = layer;
    state.nesting = nesting;
    state.covered = 0;
    Focal_Layer_contentMap(tree, index, &state.content);
    Focal_Layer_frameMap(tree, index, &state.frame);
    if (layer->flags & FOCAL_LAYER_MASKS_TO_BOUNDS) {
        struct item_box frame = {0.0f, 0.0f, layer->width, layer->height};
        if (push_clip(builder, &state.frame, &frame)) return -1;
    }
    const short *clip = builder->clips[builder->depth];
    if (clip[2] <= clip[0] || clip[3] <= clip[1]) {
        pop_clips(builder, clip_depth);
        return 0;
    }
    /* Inline sublayers draw among these items: each item is this layer's. */
    for (i = 0; i < layer->content.count && !rc; ++i) {
        builder->layer = index;
        rc = draw_item(builder, &state, &tree->arena->items[layer->content.first + i]);
    }
    /* Hosted children draw after the layer's own items, in child order. */
    for (child = layer->first_child; !rc && child < tree->count;
         child = tree->layers[child].next_sibling) {
        if (!(tree->layers[child].flags & FOCAL_LAYER_INLINE))
            rc = draw_layer(builder, child, nesting + 1);
    }
    pop_clips(builder, clip_depth);
    return rc;
}

/* Fit-flagged labels the latest layout drew past their clip: what is on screen now.
 * Focal_unfitLabels (renderer) adds every frame's count, so one label held for N frames adds N. */
#ifdef XP4_TARGET
unsigned int Focal_unfitLabelsLastBuild;
#endif

int Focal_LayerGL_build(struct Focal_LayerGL *batch, const struct Focal_LayerTree *tree,
                       int width, int height, const struct x70_glyphs *glyphs,
                       const struct x70_vector_atlases *vectors)
{
    struct builder builder;
    batch->image_count = 0;
    batch->quads = 0;
    batch->span_count = 0;
    batch->custom_count = 0;
    batch->cover_count = 0;
    batch->glyph_pages = 0;
    batch->blank_glyphs = 0;
    batch->unfit_texts = 0;
    batch->blank_layer_count = 0;
    batch->blank_layer_overflow = 0;
    if (!tree->count) return 0;
    builder.batch = batch;
    builder.tree = tree;
    builder.layer = 0;
    builder.glyphs = glyphs;
    builder.vectors = vectors;
    builder.map = &identity;
    builder.depth = 0;
    builder.active_span = -1;
    builder.clips[0][0] = 0;
    builder.clips[0][1] = 0;
    builder.clips[0][2] = (short)width;
    builder.clips[0][3] = (short)height;
#ifdef XP4_TARGET
    {
        int rc = draw_layer(&builder, 0, 0) ? -1 : 0;
        Focal_unfitLabelsLastBuild = batch->unfit_texts;
        return rc;
    }
#else
    return draw_layer(&builder, 0, 0) ? -1 : 0;
#endif
}

int Focal_LayerGL_resolveImages(struct Focal_LayerGL *batch,
                                const struct x70_vector_atlases *atlases)
{
    int missing = 0;
    for (unsigned int i = 0; i < batch->image_count; ++i) {
        unsigned int texture;
        const struct x70_vector *vector = x70_vector_atlases_find_painted(atlases,
            batch->images[i].id, batch->images[i].height, batch->images[i].width,
            batch->images[i].paint_set, &texture);
        struct Focal_LayerGLVertex *v = &batch->vertices[batch->images[i].quad * 4];
        if (!vector) {
            /* Not prepared yet: the image draws nothing this frame. */
            v[1].x = v[2].x = v[3].x = v[0].x;
            v[1].y = v[2].y = v[3].y = v[0].y;
            note_blank(batch, batch->images[i].layer);
            ++missing;
            continue;
        }
        if (vector->canvas_w && vector->canvas_h) {
            /* The quad still covers the image box: narrow it to the crop. */
            int x0 = v[0].x, y0 = v[0].y, x1 = v[1].x, y1 = v[2].y;
            v[0].x = v[3].x = (short)rounded(x0 + (x1 - x0) *
                (float)vector->origin_x / vector->canvas_w);
            v[1].x = v[2].x = (short)rounded(x0 + (x1 - x0) *
                (float)(vector->origin_x + vector->w) / vector->canvas_w);
            v[0].y = v[1].y = (short)rounded(y0 + (y1 - y0) *
                (float)vector->origin_y / vector->canvas_h);
            v[2].y = v[3].y = (short)rounded(y0 + (y1 - y0) *
                (float)(vector->origin_y + vector->h) / vector->canvas_h);
        }
        v[0].u = v[3].u = vector->x;
        v[1].u = v[2].u = vector->x + vector->w;
        int top_row, bottom_row;
        cell_rows(atlases, texture, vector, &top_row, &bottom_row);
        v[0].v = v[1].v = (short)top_row;
        v[2].v = v[3].v = (short)bottom_row;
        batch->spans[batch->images[i].span].texture = FOCAL_LAYER_GL_VECTOR_TEXTURE + texture;
    }
    return missing;
}
