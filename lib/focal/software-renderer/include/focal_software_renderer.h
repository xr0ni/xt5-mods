#ifndef FOCAL_SOFTWARE_RENDERER_H
#define FOCAL_SOFTWARE_RENDERER_H

#include "focal_batch_textures.h"

/* Render into tightly packed, straight RGBA8, with an optional clear color
 * in RGBA byte order (NULL for transparent). Custom spans are unsupported. */
int Focal_Software_draw(const struct Focal_LayerGL *batch,
                        const struct x70_glyphs *glyphs,
                        const struct x70_vector_atlases *vectors,
                        Focal_VectorPixels vector_pixels,
                        unsigned char *pixels, int width, int height,
                        const unsigned char clear[4]);

#endif
