#include "focal_software_renderer.h"

#include <string.h>

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

static float clamp_texel(float value, unsigned int size)
{
    if (value < 0.0f) return 0.0f;
    if (value > size - 1u) return (float)(size - 1u);
    return value;
}

static unsigned int read_channel(const struct Focal_BatchTexture *page,
                                 unsigned int texel, unsigned int channel)
{
    switch (page->format) {
    case FOCAL_TEXTURE_ALPHA8:
        return channel == 3 ? page->pixels[texel] : 255;
    case FOCAL_TEXTURE_RGBA8:
        return page->pixels[texel * 4u + channel];
    case FOCAL_TEXTURE_RGBA4: {
        unsigned short rgba;
        memcpy(&rgba, page->pixels + texel * sizeof rgba, sizeof rgba);
        return ((rgba >> (12u - channel * 4u)) & 15u) * 17u;
    }
    }
    return 0;
}

/* GL_LINEAR with CLAMP_TO_EDGE, at texel centers n + 0.5. */
static unsigned int sample(const struct Focal_BatchTexture *page,
                           float u, float v, unsigned int channel)
{
    float x = clamp_texel(u - (page->linear ? 0.5f : 0.0f), page->size);
    float y = clamp_texel(v - (page->linear ? 0.5f : 0.0f), page->size);
    unsigned int x0 = (unsigned int)x, y0 = (unsigned int)y;
    unsigned int first = y0 * page->size + x0;
    if (!page->linear) return read_channel(page, first, channel);
    unsigned int next_x = x0 + 1u < page->size;
    unsigned int next_y = y0 + 1u < page->size ? page->size : 0;
    float dx = x - x0, dy = y - y0;
    float top = read_channel(page, first, channel) * (1.0f - dx)
        + read_channel(page, first + next_x, channel) * dx;
    float bottom = read_channel(page, first + next_y, channel) * (1.0f - dx)
        + read_channel(page, first + next_y + next_x, channel) * dx;
    return (unsigned int)(top * (1.0f - dy) + bottom * dy + 0.5f);
}

static unsigned int rounded_byte(unsigned int product) { return (product + 127u) / 255u; }

static void draw_quad(const struct Focal_LayerGLVertex *v, const short clip[4],
                       const struct Focal_BatchTexture *page,
                       unsigned char *pixels, int width, int height)
{
    int x0 = v[0].x, x1 = v[2].x, y0 = v[0].y, y1 = v[2].y;
    int left = maximum(0, maximum(clip[0], minimum(x0, x1)));
    int top = maximum(0, maximum(clip[1], minimum(y0, y1)));
    int right = minimum(width, minimum(clip[2], maximum(x0, x1)));
    int bottom = minimum(height, minimum(clip[3], maximum(y0, y1)));
    if (right <= left || bottom <= top) return;

    float du = (float)(v[1].u - v[0].u) / (x1 - x0);
    float dv = (float)(v[3].v - v[0].v) / (y1 - y0);
    /* Paint blends between the four corners' colors, as GL shades them:
     * top-left, top-right, bottom-right, bottom-left. */
    for (int y = top; y < bottom; ++y) {
        float tex_y = v[0].v + (y + 0.5f - y0) * dv;
        const float fy = (y + 0.5f - y0) / (float)(y1 - y0);
        unsigned char *dst = pixels + ((size_t)y * width + left) * 4u;
        for (int x = left; x < right; ++x, dst += 4) {
            float tex_x = v[0].u + (x + 0.5f - x0) * du;
            const float fx = (x + 0.5f - x0) / (float)(x1 - x0);
            unsigned int paint[4];
            for (unsigned int channel = 0; channel < 4; ++channel) {
                const float upper = v[0].rgba[channel] +
                    (v[1].rgba[channel] - v[0].rgba[channel]) * fx;
                const float lower = v[3].rgba[channel] +
                    (v[2].rgba[channel] - v[3].rgba[channel]) * fx;
                paint[channel] = (unsigned int)(upper + (lower - upper) * fy + 0.5f);
            }
            unsigned int alpha = rounded_byte(sample(page, tex_x, tex_y, 3) * paint[3]);
            unsigned int inverse = 255u - alpha;
            for (unsigned int channel = 0; channel < 3; ++channel) {
                unsigned int color = paint[channel];
                if (page->format != FOCAL_TEXTURE_ALPHA8)
                    color = rounded_byte(color * sample(page, tex_x, tex_y, channel));
                dst[channel] = (unsigned char)rounded_byte(color * alpha + dst[channel] * inverse);
            }
            dst[3] = (unsigned char)(alpha + rounded_byte(dst[3] * inverse));
        }
    }
}

int Focal_Software_draw(const struct Focal_LayerGL *batch,
                        const struct x70_glyphs *glyphs,
                        const struct x70_vector_atlases *vectors,
                        Focal_VectorPixels vector_pixels,
                        unsigned char *pixels, int width, int height,
                        const unsigned char clear[4])
{
    if (!batch || !pixels || width <= 0 || height <= 0 ||
        (size_t)width > SIZE_MAX / 4u / (size_t)height) return -1;
    size_t length = (size_t)width * height * 4u;
    if (clear) {
        unsigned char premultiplied[4] = {
            rounded_byte(clear[0] * clear[3]), rounded_byte(clear[1] * clear[3]),
            rounded_byte(clear[2] * clear[3]), clear[3],
        };
        for (size_t i = 0; i < length; i += 4)
            memcpy(pixels + i, premultiplied, sizeof premultiplied);
    } else {
        memset(pixels, 0, length);
    }
    for (unsigned int i = 0; i < batch->span_count; ++i) {
        const struct Focal_LayerGLSpan *span = &batch->spans[i];
        struct Focal_BatchTexture page = Focal_Batch_texture(batch, glyphs, vectors,
                                                            vector_pixels, span->texture);
        if (!page.pixels) return -2;
        for (unsigned int quad = span->first; quad < (unsigned int)span->first + span->count; ++quad)
            draw_quad(&batch->vertices[quad * 4u], span->clip, &page, pixels, width, height);
    }
    /* Blend in framebuffer representation, then convert to PNG's straight alpha. */
    for (size_t i = 0; i < length; i += 4) {
        unsigned int alpha = pixels[i + 3];
        if (!alpha || alpha == 255) continue;
        for (unsigned int channel = 0; channel < 3; ++channel) {
            unsigned int value = (pixels[i + channel] * 255u + alpha / 2u) / alpha;
            pixels[i + channel] = (unsigned char)minimum((int)value, 255);
        }
    }
    return 0;
}
