#ifndef X70_VECTORS_H
#define X70_VECTORS_H

#define X70_VECTORS_PAGE 256
#define X70_VECTORS_NATIVE_PAGE 128
#define X70_VECTORS_ARTWORK_PAGE 512
#define X70_VECTORS_MAX_SIZE (X70_VECTORS_ARTWORK_PAGE - 2)
#define X70_VECTORS_PAGES 12
#define X70_VECTORS_MAX 64
/* Rendering's result when the GPU cannot allocate a page the atlas has not
 * used yet: the graphics heap holds only the pages it already has. */
#define X70_VECTORS_PAGE_UNAVAILABLE (-2)
/* Stock GVFF resource ids are 0xff000000 plus the resource index. */
#define X70_VECTOR_ID(index) ((0xffu << 24) | (unsigned int)(index))

/* Prepare solid-paint GVFFs in caller-owned scratch, preserving geometry and
 * alpha. Capacity bounds both the readable source and writable destination.
 * Return zero and publish scratch on success, or -1 for unsupported data.
 * Keys invert dark/light paints; masks hide the bounds plate and whiten ink;
 * ink keeps every path and whitens the paints (artwork whose single plate
 * path is the picture, such as the stock-plate template's pictograms). */
int x70_vectors_prepare_key(const void *resource, void *scratch,
                             unsigned int capacity, const void **prepared);
int x70_vectors_prepare_mask(const void *resource, void *scratch,
                              unsigned int capacity, const void **prepared);
int x70_vectors_prepare_ink(const void *resource, void *scratch,
                             unsigned int capacity, const void **prepared);

/* A paint color, as the camera and the host preview hand it over. */
struct x70_vector_color {
    unsigned char r, g, b, a;
};

/* The three colors a stock place draws a GVFF template with, one each for
 * the template's exact black, white and red paints. The bounds plate is the
 * white paint's path, so a transparent white hides it. */
struct x70_vector_paints {
    struct x70_vector_color black, white, red;
};

/* Paint the template's exact black, white and red placeholders with
 * `paints`, preserving geometry. A template may use a subset of the three,
 * or repeat one; any other paint color is authored artwork and keeps it. */
int x70_vectors_prepare_paints(const void *resource, void *scratch,
                                unsigned int capacity, const void **prepared,
                                const struct x70_vector_paints *paints);

/* The 24 floats stock's gradient mapper reads: for each authored placeholder
 * (black, white, red), its RGBA and the place's RGBA. */
void x70_vectors_paint_mapping(const struct x70_vector_paints *paints,
                               float out[24]);

/* Paint sets are registered by value at runtime, like shadow IDs: a set's
 * number identifies the same three colors in every cache of one process.
 * Register returns 1..X70_VECTORS_PAINT_SET_MAX, 0 for no paints, or -1 when
 * the table is full. The atlas keys an entry by its ID, height, width and
 * set. */
#define X70_VECTORS_PAINT_SET_MAX 64
int x70_vectors_paint_set(const struct x70_vector_paints *paints);
/* As x70_vectors_paint_set, but registers new colors only while fewer than
 * `limit` sets exist: a caller with open-ended colors leaves the rest of the
 * fixed table to callers with a few fixed ones. */
int x70_vectors_paint_set_within(const struct x70_vector_paints *paints, unsigned int limit);
const struct x70_vector_paints *x70_vectors_paint_set_colors(unsigned int set);

/* height and width are the display size the entry was rasterized for; w/h
 * are stored atlas texels. Blurred silhouettes store half as many texels
 * along each axis. A width of 0 marks an entry that fills any box at its
 * height (an owned icon, a silhouette): only stock GVFFs are rasterized for
 * one width, so drawing them never resamples.
 *
 * A stock GVFF's cell is its painted bounds cropped out of the resource's
 * canvas: canvas_w/h is that canvas in display texels and origin_x/y is the
 * cell's place in it. Drawing places the cell at the same fraction of the
 * image's box, so a crop keeps the artwork's original offset. An entry
 * without a canvas (an owned icon, a silhouette) fills its box. */
struct x70_vector {
    unsigned int id;
    unsigned short height, width;
    unsigned char page;
    unsigned char paint_set; /* x70_vectors_paint_set's number, 0 when unpainted */
    unsigned short x, y, w, h;
    unsigned short canvas_w, canvas_h, origin_x, origin_y;
};

typedef int (*x70_vectors_measure_fn)(unsigned int id, unsigned int height,
                                      unsigned int *width_out);
typedef int (*x70_vectors_draw_fn)(const struct x70_vector *entries,
                                   unsigned int count, unsigned int page);
typedef int (*x70_vectors_stock_prepare_fn)(const struct x70_vector *entry,
                                             const void **resource,
                                             const struct x70_vector_paints **paints);

enum x70_vectors_format { X70_VECTORS_RGBA8, X70_VECTORS_RGBA4, X70_VECTORS_ALPHA8 };

/* Cached vector IDs across caller-owned atlas pages. */
struct x70_vectors {
    struct x70_vector entries[X70_VECTORS_MAX];
    unsigned int count, shelf_x, shelf_y, shelf_height, page;
    unsigned int textures[X70_VECTORS_PAGES];
    void *surface;
    unsigned int page_size;
    enum x70_vectors_format format;
    unsigned int page_limit;
    /* x70_vectors_frame's count when each page was last used (an entry drawn
     * from it or prepared into it); the least recently used page is evicted
     * first. */
    unsigned int page_used[X70_VECTORS_PAGES];
    unsigned int frame;
    unsigned int evictions;
    /* Set by the renderer that fills the pages: a cell's first row holds
     * its artwork's bottom row (OpenVG's upward y), not its top. */
    unsigned int rows_bottom_up;
};

/* Call init once before use. Atlas pages must be 128x128, 256x256 or 512x512. */
void x70_vectors_init(struct x70_vectors *v, unsigned int page_size,
                       enum x70_vectors_format format);
/* Repack current content while retaining allocated textures and scratch surface. */
void x70_vectors_reset(struct x70_vectors *v);
/* Set a caller's texture-page budget before any entries are prepared. */
int x70_vectors_set_page_limit(struct x70_vectors *v, unsigned int pages);
/* Start a frame: entries marked used from here are this frame's working set,
 * which eviction never takes. */
void x70_vectors_frame(struct x70_vectors *v);
/* The frame uses this entry (it is drawn, or a caller keeps it resident). */
void x70_vectors_mark_used(struct x70_vectors *v, const struct x70_vector *entry);
/* Completed rasterizations across all caches; hits and resets do not change it. */
unsigned int x70_vectors_rasterized(void);
const struct x70_vector *x70_vectors_find(const struct x70_vectors *v,
                                           unsigned int id,
                                           unsigned int height);
/* The entry for an ID drawn at height by width with `paint_set` (0 for
 * unpainted). A width of 0 finds the entry at any width; an entry of width
 * 0 fills a box of any width. */
const struct x70_vector *x70_vectors_find_painted(const struct x70_vectors *v,
                                                   unsigned int id,
                                                   unsigned int height,
                                                   unsigned int width,
                                                   unsigned int paint_set);
/* A full atlas evicts the least recently used page not used this frame, and
 * fails only when every page is in this frame's working set. A page the GPU
 * cannot allocate lowers the page limit to the pages already held. */
int x70_vectors_ensure(struct x70_vectors *v, const unsigned int *ids,
                       unsigned int count, unsigned int height);
/* Add another vector ID space through the shared atlas using its own paths. */
int x70_vectors_ensure_with(struct x70_vectors *v, const unsigned int *ids,
                            unsigned int count, unsigned int height,
                            x70_vectors_measure_fn measure,
                            x70_vectors_draw_fn draw);
/* One requested icon: its stock ID, the paint set it draws with and the
 * display width it draws at; width 0 takes the measured width. */
struct x70_vector_request {
    unsigned int id, paint_set, width;
};
int x70_vectors_ensure_painted_with(struct x70_vectors *v,
                                    const struct x70_vector_request *requests,
                                    unsigned int count, unsigned int height,
                                    x70_vectors_measure_fn measure,
                                    x70_vectors_draw_fn draw);
int x70_vectors_measure(unsigned int id, unsigned int height,
                        unsigned int *width_out);
/* The painted bounds of stock GVFF id at height, in canvas texels: the union
 * of its drawn paths, half their stroke and one antialias texel, inside the
 * canvas_width by canvas_height canvas. -1 when the resource is not a stock
 * GVFF or paints nothing. */
int x70_vectors_ink_bounds(unsigned int id, unsigned int height,
                           unsigned int canvas_width, unsigned int canvas_height,
                           unsigned int *left, unsigned int *top,
                           unsigned int *right, unsigned int *bottom);
/* `prepare` may publish colors for the entry's three authored placeholders;
 * stock's gradient mapper applies them while it sets each paint, so the
 * resource itself stays resident and unmodified. A mod that assembles its
 * own artwork may instead point the resource at its copy. */
int x70_vectors_stock_draw_with(const struct x70_vector *entries,
                                unsigned int count, unsigned int page,
                                x70_vectors_stock_prepare_fn prepare);
/* A batch may draw independent caches with different page sizes and lifetimes.
 * Texture slots concatenate their pages; entries retain cache-local page numbers. */
#define X70_VECTOR_ATLASES 2u
struct x70_vector_atlases {
    const struct x70_vectors *cache[X70_VECTOR_ATLASES];
};
static inline const struct x70_vectors *x70_vector_atlas(
    const struct x70_vector_atlases *atlases, unsigned int texture)
{
    unsigned int index = texture / X70_VECTORS_PAGES;
    return atlases && index < X70_VECTOR_ATLASES ? atlases->cache[index] : 0;
}
static inline const struct x70_vector *x70_vector_atlases_find_painted(
    const struct x70_vector_atlases *atlases, unsigned int id,
    unsigned int height, unsigned int width, unsigned int paint_set,
    unsigned int *texture)
{
    unsigned int i;
    if (!atlases) return 0;
    for (i = 0; i < X70_VECTOR_ATLASES; ++i) {
        const struct x70_vector *entry = x70_vectors_find_painted(
            atlases->cache[i], id, height, width, paint_set);
        if (entry) {
            *texture = i * X70_VECTORS_PAGES + entry->page;
            return entry;
        }
    }
    return 0;
}
static inline const struct x70_vector *x70_vector_atlases_find(
    const struct x70_vector_atlases *atlases, unsigned int id,
    unsigned int height, unsigned int *texture)
{
    return x70_vector_atlases_find_painted(atlases, id, height, 0, 0, texture);
}

/* Blurred silhouettes use registered 0xfd IDs and ordinary atlas image draws.
 * Height includes the transparent Gaussian padding on both sides. IDs are
 * stable for each source/radius pair for the process lifetime. */
unsigned int x70_vectors_shadow_id(unsigned int source, float radius);
unsigned int x70_vectors_shadow_source(unsigned int id);
float x70_vectors_shadow_radius(unsigned int id);
unsigned int x70_vectors_shadow_padding(unsigned int id);
int x70_vectors_ensure_shadow_with(struct x70_vectors *v, const unsigned int *ids,
                                    unsigned int count, unsigned int height,
                                    x70_vectors_measure_fn measure,
                                    x70_vectors_draw_fn draw);

/* Call destroy from the lib/gl view's destroy callback. */
void x70_vectors_destroy(struct x70_vectors *v);

#endif
