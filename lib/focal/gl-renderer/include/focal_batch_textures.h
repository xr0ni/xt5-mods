#ifndef FOCAL_BATCH_TEXTURES_H
#define FOCAL_BATCH_TEXTURES_H

#include "focal_layer_gl.h"

/* Shapes and vectors use linear filtering. Glyph texels stay sharp at the
 * integer positions chosen by the batch builder. */
enum Focal_TextureFormat {
    FOCAL_TEXTURE_ALPHA8,
    FOCAL_TEXTURE_RGBA8,
    FOCAL_TEXTURE_RGBA4,
};

struct Focal_BatchTexture {
    const unsigned char *pixels;
    unsigned int size;
    enum Focal_TextureFormat format;
    int linear;
};

typedef const unsigned char *(*Focal_VectorPixels)(const struct x70_vectors *cache,
                                                    unsigned int page);

/* Resolve the same texture slots used by the camera, whose vector pixels
 * already live on the GPU. CPU-backed atlases supply their own page lookup. */
static inline unsigned int Focal_Batch_textureSize(
    unsigned int texture, const struct x70_vector_atlases *vectors)
{
    if (!texture) return FOCAL_LAYER_GL_ATLAS;
    if (texture < FOCAL_LAYER_GL_VECTOR_TEXTURE) return X70_GLYPHS_PAGE;
    const struct x70_vectors *cache = x70_vector_atlas(
        vectors, texture - FOCAL_LAYER_GL_VECTOR_TEXTURE);
    return cache ? cache->page_size : 0;
}

static inline struct Focal_BatchTexture Focal_Batch_texture(
    const struct Focal_LayerGL *batch, const struct x70_glyphs *glyphs,
    const struct x70_vector_atlases *vectors, Focal_VectorPixels vector_pixels,
    unsigned int texture)
{
    struct Focal_BatchTexture page = {
        .size = Focal_Batch_textureSize(texture, vectors),
        .format = FOCAL_TEXTURE_ALPHA8,
        .linear = texture == 0 || texture >= FOCAL_LAYER_GL_VECTOR_TEXTURE,
    };
    if (!texture) page.pixels = batch->atlas;
    else if (texture < FOCAL_LAYER_GL_VECTOR_TEXTURE) {
        if (glyphs) page.pixels = glyphs->pages[texture - 1];
    } else if (page.size && vector_pixels) {
        unsigned int slot = texture - FOCAL_LAYER_GL_VECTOR_TEXTURE;
        const struct x70_vectors *cache = x70_vector_atlas(vectors, slot);
        page.pixels = vector_pixels(cache, slot % X70_VECTORS_PAGES);
        if (cache->format == X70_VECTORS_RGBA8) page.format = FOCAL_TEXTURE_RGBA8;
        if (cache->format == X70_VECTORS_RGBA4) page.format = FOCAL_TEXTURE_RGBA4;
    }
    return page;
}

/* Both GL backends submit the same two triangles per quad. */
static inline void Focal_Batch_quadIndices(unsigned short *indices, unsigned int quad)
{
    unsigned int first = quad * 4u;
    indices[0] = indices[3] = (unsigned short)first;
    indices[1] = (unsigned short)(first + 1u);
    indices[2] = indices[4] = (unsigned short)(first + 2u);
    indices[5] = (unsigned short)(first + 3u);
}

#endif
