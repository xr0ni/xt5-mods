#ifndef FOCAL_LAYER_GL_H
#define FOCAL_LAYER_GL_H

#include "../../layer/include/focal_layer_tree.h"
struct FM_GLDamage;
struct FM_GLRectangle;
struct Focal_LayerGLWorkload {
    unsigned int draw_calls, filled_pixels, blended_pixels, texture_bytes, glyph_bytes;
};
/* Last VGLIB draw's submitted pixel area per draw call (overdraw within the
 * submitted parts counted), not hardware fragment counters. Glyph uploads
 * count transferred alpha bytes. */
extern struct Focal_LayerGLWorkload Focal_LayerGLWorkload;

/* Fuji Xcape phase-1 size cap: the stock values make struct Focal_LayerGL ~100 KB+ (vertices[QUADS*4]),
 * which does not fit the mod's .bss region. jacintosalz keeps the batch in a separate 256 KiB runtime
 * arena; until we wire that up, shrink the capacities (a marker/basic screen needs few quads). Overflow is
 * graceful (a frame needing more draws in batch order). Restore these when the batch moves to a runtime arena. */
#define FOCAL_LAYER_GL_QUADS 128
#define FOCAL_LAYER_GL_SPANS 64
#define FOCAL_LAYER_GL_BLANK_LAYERS 32
#define FOCAL_LAYER_GL_SHAPES 32
#define FOCAL_LAYER_GL_ATLAS 64
#define FOCAL_LAYER_GL_RADIUS 64
/* Draw calls a frame's plan can hold; a frame that needs more draws its quads
 * in batch order instead. */
#define FOCAL_LAYER_GL_DRAWS 64
/* Opaque layers whose boxes one batch records as covers. */
#define FOCAL_LAYER_GL_LAYER_COVERS 8
#define FOCAL_LAYER_GL_CUSTOMS 16
#define FOCAL_LAYER_GL_CUSTOM_TEXTURE 0xffffu

struct Focal_LayerGLCustomFrame {
    short box[4], scissor[4];
    float opacity;
    uint32_t value, param;
    int width, height;
};
struct Focal_LayerGLCustom {
    unsigned int depth_bits;
    int (*create)(void *context);
    void (*draw)(void *context, const struct Focal_LayerGLCustomFrame *frame);
    void (*destroy)(void *context);
    void *context;
};
/* Boot registration; drawers start disabled. Enable may be called from any context. */
int Focal_LayerGL_registerCustom(const struct Focal_LayerGLCustom *custom);
void Focal_LayerGL_customEnable(int id, int enabled);
/* Observer runs in the enabling caller's context; NULL removes it. */
void Focal_LayerGL_setCustomChanged(void (*notify)(void));
unsigned int Focal_LayerGL_customDepthBits(void);

/* Straight-alpha A,B,G,R images (image.c): `pitch` pixels per row (0 repeats
 * the first row); the revision changes whenever the pixels do. */
#define FOCAL_LAYER_GL_IMAGES 8
struct Focal_LayerGLImage {
    const uint32_t *pixels;
    unsigned int width, height, pitch, revision;
};
/* The image drawer's custom id, registered on first use; 0 when there is none. */
int Focal_LayerGL_imageDrawer(void);
/* The image a slot draws until it is set again; -1 for an image it cannot draw. */
int Focal_LayerGL_setImage(unsigned int slot, const struct Focal_LayerGLImage *image);

/* Font weights: X70_FONT_WEIGHT of a text's font (x70_glyphs.h). */
enum Focal_LayerGLFontID {
    FOCAL_LAYER_GL_FONT_REGULAR,
    FOCAL_LAYER_GL_FONT_BOLD,
    FOCAL_LAYER_GL_FONT_HEAVY, /* two pixels of horizontal emboldening */
};

#include "../../../glyphs/include/x70_glyphs.h"
#include "../../../vectors/include/x70_vectors.h"

#define FOCAL_LAYER_GL_VECTOR_TEXTURE (1 + X70_GLYPHS_PAGES) /* Base of vector pages. */

struct Focal_LayerGLVertex {
    short x, y, u, v; /* 12 bytes; u,v are atlas texels. */
    unsigned char rgba[4];
};

struct Focal_LayerGLSpan {
    unsigned short first, count, texture; /* 0 shape, glyph pages, then vector pages. */
    short clip[4]; /* x0,y0,x1,y1; top-left origin, exclusive. */
};

/* The screen box of an opaque layer whose composed opacity is 1, clipped as
 * its own commands are; it hides every quad before `quad`. x0,y0,x1,y1. */
struct Focal_LayerGLCover {
    short bounds[4];
    unsigned short quad;
};

/* A frame's draw plan: each draw call lists the quads (batch quads or their
 * cut parts in the vertex slots after them) it submits, in order. */
struct Focal_LayerGLItem {
    unsigned short quad, next;
};
struct Focal_LayerGLDraw {
    unsigned short texture, first, last, count, offset;
    unsigned char solid, uniform, rgba[4];
    short bounds[4], scissor[4]; /* x0,y0,x1,y1 */
    unsigned int pixels;
};

struct Focal_LayerGL {
    /* Axis-aligned quads: opposite corners at 0/2, including negative scale.
     * After `quads`, the last draw wrote the parts it cut from them, then the
     * quads it submitted, in draw-call order. The GL index buffer lists every
     * quad slot in order. */
    struct Focal_LayerGLVertex vertices[FOCAL_LAYER_GL_QUADS * 4];
    struct Focal_LayerGLSpan spans[FOCAL_LAYER_GL_SPANS];
    unsigned int quads, span_count;
    struct { struct Focal_LayerGLCustomFrame frame; uint32_t id; } custom[FOCAL_LAYER_GL_SPANS];
    unsigned int custom_count;
    unsigned char custom_state[FOCAL_LAYER_GL_CUSTOMS];
    unsigned int view_depth_bits;
    unsigned short viewport_width, viewport_height;
    /* Optional band view: layout rows [view_band_top, view_band_bottom) are
     * mapped across the viewport, the layout width (view_scale_width) across
     * its width. Zero selects the native viewport. */
    unsigned short view_scale_width, view_band_height;
    short view_band_top, view_band_bottom;
    /* Optional physical GL scissor limits inside the band projection. */
    unsigned short view_scissor_bottom, view_scissor_top;
    short viewport_y;
    /* Image quads built without atlases, resolved after asset preparation.
     * paint_set is the stock place's colors (0 when the ID supplies them). */
    struct { unsigned int id, height, width, paint_set; unsigned short quad, span, layer; }
        images[FOCAL_LAYER_GL_SPANS];
    unsigned int image_count;
    struct Focal_LayerGLCover covers[FOCAL_LAYER_GL_LAYER_COVERS];
    unsigned int cover_count;
    struct Focal_LayerGLItem items[FOCAL_LAYER_GL_QUADS];
    struct Focal_LayerGLDraw draws[FOCAL_LAYER_GL_DRAWS];
    unsigned int draw_count;
    unsigned char atlas[FOCAL_LAYER_GL_ATLAS * FOCAL_LAYER_GL_ATLAS];
    /* Cells are square, radius texels on a side. Corner cells are keyed by
     * (radius, width); shadow cells by (radius = tile size, width = falloff). */
    struct { unsigned char radius, width, x, y, kind; } shapes[FOCAL_LAYER_GL_SHAPES];
    unsigned int shape_count, shelf_x, shelf_y, shelf_height;
    unsigned int shapes_uploaded; /* Immutable cells already copied to GL. */
    unsigned int glyph_allocated, glyph_uploaded;
    unsigned int textures[1 + X70_GLYPHS_PAGES]; /* Shape atlas followed by glyph pages. */
    unsigned int buffers[2]; /* Streamed vertices and immutable quad indices. */
    /* Packed new-cell pixels, kept off the VGLIB task's render stack. */
    unsigned char shape_pixels[(FOCAL_LAYER_GL_RADIUS + 2) * (FOCAL_LAYER_GL_RADIUS + 2)];
    /* Set before a build, or NULL: text whose glyph is missing draws blank
     * space and adds the glyph here. */
    struct x70_glyph_wants *glyph_wants;
    /* After a build: the glyph pages its quads draw from (a bit per page),
     * and the glyphs it drew blank. */
    unsigned int glyph_pages, blank_glyphs;
    /* Fitting texts (X70_FONT_FIT) drawn past their clip with every glyph
     * present: labels too long even fully condensed. */
    unsigned int unfit_texts;
    /* The layers that drew a blank glyph or a missing image, to draw again
     * when those arrive; overflow when more drew blanks than fit. */
    uint16_t blank_layers[FOCAL_LAYER_GL_BLANK_LAYERS];
    unsigned int blank_layer_count;
    uint8_t blank_layer_overflow;
};

/* The depth allocated to this renderer's currently open view. Set before
 * submitting its first frame; drawers needing more depth wait for reopening. */
static inline void Focal_LayerGL_setViewDepthBits(struct Focal_LayerGL *r, unsigned int bits)
{ r->view_depth_bits = bits; }

/* Reset the batch and initialize its solid tile and shape atlas. */
void Focal_LayerGL_init(struct Focal_LayerGL *r);
/* Batch the tree from its root: each layer's items in order, an inline sublayer
 * at the FOCAL_DL_SUBLAYER item naming it, and hosted children after their
 * parent's items, in child order, each through its own maps, clip and opacity.
 * Hidden layers and their descendants are skipped. Return -1 on capacity
 * exhaustion. */
int Focal_LayerGL_build(struct Focal_LayerGL *r, const struct Focal_LayerTree *tree,
                       int width, int height, const struct x70_glyphs *glyphs,
                       const struct x70_vector_atlases *vectors);
/* With vectors == NULL, build records image descriptors instead of atlas
 * coordinates. Resolve them after preparing vectors, without reading the tree.
 * An image missing from the atlases draws nothing; returns how many did. */
int Focal_LayerGL_resolveImages(struct Focal_LayerGL *, const struct x70_vector_atlases *);
/* Create and initialize the GL alpha texture; return 0 on success. */
int Focal_LayerGL_create(struct Focal_LayerGL *r);
/* Upload prepared atlas content without submitting a visible frame. */
void Focal_LayerGL_prepare(struct Focal_LayerGL *r, struct x70_glyphs *glyphs);
/* Rasterize every retained shape, including transparent/offscreen layers. */
int Focal_LayerGL_prepareShapes(struct Focal_LayerGL *r, const struct Focal_LayerTree *tree);
/* Submit the current batch using the active GL context and the requested viewport. */
void Focal_LayerGLDraw(struct Focal_LayerGL *r, struct x70_glyphs *glyphs,
                       const struct x70_vector_atlases *vectors, int width, int height,
                       const struct FM_GLDamage *damage);
/* Repaint a retained target, clearing only its uncovered damage first. */
void Focal_LayerGLRepaint(struct Focal_LayerGL *r, struct x70_glyphs *glyphs,
                          const struct x70_vector_atlases *vectors, int width, int height,
                          struct FM_GLDamage *damage);
/* Delete the GL texture and clear its name. */
/* Destroy every created custom drawer; the next frame that shows one
 * creates it again. Runs with the batch's GL context current. */
void Focal_LayerGL_releaseCustom(struct Focal_LayerGL *r);
void Focal_LayerGL_destroy(struct Focal_LayerGL *r);

#endif
