#ifndef FM_COLOR_H
#define FM_COLOR_H

/* Full-range BT.601 (JFIF) RGB and packed Y0 Y1 Cb Cr conversion.
 *
 * Still and preview rasters store two pixels per 32-bit word as Y0 Y1 Cb Cr,
 * little-endian, with the pair's chroma sampled from the first pixel. The
 * constant macro folds fixed colors to an immediate; the inline functions
 * use 16-bit fixed point with shifts and no divisions. */

#define FM_COLOR_CLAMP8(value) ((value) < 0 ? 0 : (value) > 255 ? 255 : (value))
#define FM_COLOR_CLAMP16(value) ((value) < 0 ? 0 : (value) > 65535 ? 65535 : (value))
/* An unsigned value cannot be below zero; host compilers reject that test
 * (-Werror=type-limits). */
#define FM_COLOR_CLAMP16_UNSIGNED(value) ((value) > 65535u ? 65535u : (value))

struct fm_color_rgb8 { unsigned char red, green, blue; };
struct fm_color_ycbcr8 { unsigned char y, cb, cr; };
struct fm_color_rgb16 { unsigned int red, green, blue; };
struct fm_color_ycbcr16 { unsigned int y, cb, cr; };
struct fm_color_rgb_delta { int red, green, blue; };
struct fm_color_rgb_delta_q12 { int red, green, blue; };

/* Full-range BT.601 coefficients, Q16. */
#define FM_COLOR_LUMA(red, green, blue) \
    FM_COLOR_CLAMP8((19595 * (int)(red) + 38470 * (int)(green) + 7471 * (int)(blue) + 32768) >> 16)
#define FM_COLOR_CB(red, green, blue) \
    FM_COLOR_CLAMP8(128 + ((-11058 * (int)(red) - 21710 * (int)(green) + 32768 * (int)(blue) + 32768) >> 16))
#define FM_COLOR_CR(red, green, blue) \
    FM_COLOR_CLAMP8(128 + ((32768 * (int)(red) - 27439 * (int)(green) - 5329 * (int)(blue) + 32768) >> 16))

/* The word constants use integer RGB constants; call
 * fm_color_rgb_to_yuyv601_word for variables. */
#define FM_COLOR_PACKED_WORD(y, cb, cr) \
    ((unsigned int)(y) | (unsigned int)(y) << 8 | (unsigned int)(cb) << 16 | (unsigned int)(cr) << 24)
#define FM_COLOR_RGB_TO_YUYV601_WORD(red, green, blue) \
    FM_COLOR_PACKED_WORD(FM_COLOR_LUMA(red, green, blue), \
                         FM_COLOR_CB(red, green, blue), FM_COLOR_CR(red, green, blue))

static inline struct fm_color_ycbcr8 fm_color_rgb_to_ycbcr601(unsigned int red, unsigned int green,
                                                              unsigned int blue)
{
    struct fm_color_ycbcr8 color = {(unsigned char)FM_COLOR_LUMA(red, green, blue),
                                    (unsigned char)FM_COLOR_CB(red, green, blue),
                                    (unsigned char)FM_COLOR_CR(red, green, blue)};
    return color;
}

static inline struct fm_color_ycbcr16 fm_color_rgb16_to_ycbcr601(unsigned int red, unsigned int green,
                                                                 unsigned int blue)
{
    struct fm_color_ycbcr16 color;
    color.y = (unsigned int)FM_COLOR_CLAMP16_UNSIGNED((19595u * red + 38470u * green + 7471u * blue + 32768u) >> 16);
    color.cb = (unsigned int)FM_COLOR_CLAMP16(32768 +
        ((-11058LL * red - 21710LL * green + 32768LL * blue + 32768) >> 16));
    color.cr = (unsigned int)FM_COLOR_CLAMP16(32768 +
        ((32768LL * red - 27439LL * green - 5329LL * blue + 32768) >> 16));
    return color;
}

static inline struct fm_color_rgb8 fm_color_ycbcr_to_rgb601(unsigned int y, unsigned int cb, unsigned int cr)
{
    struct fm_color_rgb8 color;
    int centered_cb = (int)cb - 128, centered_cr = (int)cr - 128;
    color.red = (unsigned char)FM_COLOR_CLAMP8((int)y + ((91881 * centered_cr + 32768) >> 16));
    color.green = (unsigned char)FM_COLOR_CLAMP8((int)y -
        ((22553 * centered_cb + 46802 * centered_cr + 32768) >> 16));
    color.blue = (unsigned char)FM_COLOR_CLAMP8((int)y + ((116130 * centered_cb + 32768) >> 16));
    return color;
}

/* Centered Cb and Cr to the signed R, G, B offsets from luma, Q8. */
static inline struct fm_color_rgb_delta fm_color_ycbcr601_chroma_to_rgb_delta(int cb, int cr)
{
    struct fm_color_rgb_delta delta;
    delta.red = (359 * cr) >> 8;
    delta.green = -((88 * cb + 183 * cr) >> 8);
    delta.blue = (454 * cb) >> 8;
    return delta;
}

/* Centered Cb and Cr to R, G, B offsets in Q12, preserving BT.601 precision. */
static inline struct fm_color_rgb_delta_q12 fm_color_ycbcr601_chroma_to_rgb_delta_q12(int cb, int cr)
{
    struct fm_color_rgb_delta_q12 delta;
    delta.red = 5743 * cr;
    delta.green = -1410 * cb - 2925 * cr;
    delta.blue = 7258 * cb;
    return delta;
}

static inline unsigned int fm_color_rgb_to_yuyv601_word(unsigned int red, unsigned int green, unsigned int blue)
{
    struct fm_color_ycbcr8 color = fm_color_rgb_to_ycbcr601(red, green, blue);
    return FM_COLOR_PACKED_WORD(color.y, color.cb, color.cr);
}

#endif
