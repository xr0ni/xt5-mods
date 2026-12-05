/* Vendored unchanged from FujiMod decomp/mods/date-stamp (x70view), built with the mod flags. */
/* Date stamp renderer (stamp.h): the seven-segment lettering of
 * lib/seven-segment, imprinted into a packed Y Cb Cr plane with an
 * anti-aliased core and, for the LED style, a soft halo. */
#include "stamp.h"
#include "fm_seven_segment.h"
#include "fm_color.h"

#define Q FM_SEVEN_SEGMENT_Q
#define HEIGHT_PERCENT 3u

/* The digits are 3 % of the image's height; the margin to the frame's
 * edges is a digit and a quarter. */
struct metrics { struct FM_SevenSegment seg; unsigned int height, halo, margin; };

static void metrics_for(struct metrics *m, unsigned int image_height)
{
    FM_SevenSegment_init(&m->seg, image_height * HEIGHT_PERCENT / 100u);
    m->height = m->seg.height;
    m->halo = m->seg.halo;
    m->margin = m->height + m->height / 4u;
}

struct color { unsigned char y, cb, cr; };
static struct color color_of(unsigned int r, unsigned int g, unsigned int b)
{
    struct fm_color_ycbcr8 converted = fm_color_rgb_to_ycbcr601(r, g, b);
    struct color c = {converted.y, converted.cb, converted.cr};
    return c;
}

static unsigned int mix(unsigned int base, unsigned int top, unsigned int alpha)
{
    unsigned int v = base * (255u - alpha) + top * alpha + 128u;
    return (v + (v >> 8)) >> 8;
}

struct look { struct color core, halo; unsigned int glow; };

static void look_of(unsigned int style, struct look *look)
{
    switch (style) {
    case STAMP_WHITE:
        look->core = color_of(250, 250, 244);
        look->halo = look->core;
        look->glow = 0;
        break;
    case STAMP_YELLOW:
        look->core = color_of(255, 214, 36);
        look->halo = look->core;
        look->glow = 0;
        break;
    default:
        look->core = color_of(255, 132, 18);
        look->halo = color_of(255, 58, 0);
        look->glow = 1;
    }
}

unsigned int stamp_text(char *out, unsigned int format, const struct stamp_clock *clock)
{
    unsigned int n = 0, i;
    unsigned int fields[3];
    if (clock->year > 99 || clock->month < 1 || clock->month > 12 || clock->day < 1 || clock->day > 31 ||
        clock->hour > 23 || clock->minute > 59)
        return 0;
    switch (format) {
    case STAMP_YMD: fields[0] = clock->year; fields[1] = clock->month; fields[2] = clock->day; break;
    case STAMP_DMY: fields[0] = clock->day; fields[1] = clock->month; fields[2] = clock->year; break;
    case STAMP_MDY: fields[0] = clock->month; fields[1] = clock->day; fields[2] = clock->year; break;
    case STAMP_TIME: fields[0] = clock->hour; fields[1] = clock->minute; fields[2] = 0; break;
    default: return 0;
    }
    for (i = 0; i < (format == STAMP_TIME ? 2u : 3u); ++i) {
        if (i && format == STAMP_TIME)
            out[n++] = ':';
        else if (i)
            out[n++] = ' ';
        if (format == STAMP_YMD && i == 0)
            out[n++] = '\'';
        if (format != STAMP_YMD && format != STAMP_TIME && i == 2)
            out[n++] = '\'';
        out[n++] = (char)('0' + fields[i] / 10u);
        out[n++] = (char)('0' + fields[i] % 10u);
    }
    out[n] = 0;
    return n;
}

static struct color mapped(struct color c, stamp_ink_map map)
{
    unsigned int w = map((unsigned int)c.y | (unsigned int)c.y << 8 | (unsigned int)c.cb << 16 | (unsigned int)c.cr << 24);
    struct color out = {(unsigned char)(w & 255u), (unsigned char)(w >> 16 & 255u), (unsigned char)(w >> 24)};
    return out;
}

int stamp_draw(const struct stamp_target *target, const char *text, unsigned int style, unsigned int corner,
               struct stamp_box *box)
{
    return stamp_draw_mapped(target, text, style, corner, 0, box);
}

int stamp_draw_mapped(const struct stamp_target *target, const char *text, unsigned int style, unsigned int corner,
                      stamp_ink_map map, struct stamp_box *box)
{
    struct metrics m;
    struct look look;
    struct FM_SevenSegmentStroke segs[FM_SEVEN_SEGMENT_MAX];
    unsigned int length = 0, total = 0, i, left, top;
    unsigned int x0, y0, cell_left;
    if (!target || !target->base || ((unsigned int)(unsigned long)target->base & 3u) || (target->pitch & 3u) ||
        (target->width & 1u) || target->pitch < target->width * 2u || style >= STAMP_STYLES || corner >= STAMP_CORNERS)
        return -22;
    metrics_for(&m, target->height);
    for (; text[length]; ++length) {
        if (length == STAMP_TEXT_MAX || !FM_SevenSegment_cellWidth(&m.seg, text[length]))
            return -22;
        total += FM_SevenSegment_cellWidth(&m.seg, text[length]) + (length ? m.seg.gap : 0u);
    }
    if (!length || total + 2u * m.margin + target->inset_left + target->inset_right > target->width ||
        m.height + 2u * m.margin + target->inset_bottom > target->height)
        return -22;
    left = corner == STAMP_RIGHT ? target->width - target->inset_right - m.margin - total : target->inset_left + m.margin;
    top = target->height - target->inset_bottom - m.margin - m.height;
    look_of(style, &look);
    if (map) {
        look.core = mapped(look.core, map);
        look.halo = mapped(look.halo, map);
    }
    x0 = left - m.halo;
    y0 = top - m.halo;
    cell_left = left;
    for (i = 0; i < length; ++i) {
        unsigned int count = FM_SevenSegment_glyph(&m.seg, text[i], segs);
        unsigned int width = FM_SevenSegment_cellWidth(&m.seg, text[i]);
        if (count) {
            unsigned int px, py, first = (cell_left - m.halo) & ~1u, last = (cell_left + width + m.halo + 1u) & ~1u;
            int halo_q = look.glow ? (int)m.halo * Q : 0;
            for (py = top - m.halo; py < top + m.height + m.halo; ++py) {
                volatile unsigned char *row = target->base + py * target->pitch;
                for (px = first; px < last; px += 2) {
                    unsigned int core[2], halo[2], k;
                    for (k = 0; k < 2; ++k)
                        FM_SevenSegment_coverage(segs, count, ((int)(px + k) - (int)cell_left) * Q + 2,
                                                 ((int)py - (int)top) * Q + 2, halo_q, &core[k], &halo[k]);
                    if (core[0] | core[1] | halo[0] | halo[1]) {
                        volatile unsigned int *word = (volatile unsigned int *)(row + px * 2u);
                        unsigned int v = *word, y[2] = {v & 255u, v >> 8 & 255u}, cb = v >> 16 & 255u, cr = v >> 24;
                        unsigned int core_c = (core[0] + core[1] + 1u) / 2u, halo_c = (halo[0] + halo[1] + 1u) / 2u;
                        for (k = 0; k < 2; ++k) {
                            y[k] = mix(y[k], look.halo.y, halo[k]);
                            y[k] = mix(y[k], look.core.y, core[k]);
                        }
                        cb = mix(mix(cb, look.halo.cb, halo_c), look.core.cb, core_c);
                        cr = mix(mix(cr, look.halo.cr, halo_c), look.core.cr, core_c);
                        *word = y[0] | y[1] << 8 | cb << 16 | cr << 24;
                    }
                }
            }
        }
        cell_left += width + m.seg.gap;
    }
    if (box) {
        box->x = x0;
        box->y = y0;
        box->width = total + 2u * m.halo;
        box->height = m.height + 2u * m.halo;
    }
    return 0;
}
