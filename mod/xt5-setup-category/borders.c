/* FILM BORDERS on X-T5 stills (FujiMod lib/film-border, vendored): 35MM NEGATIVE, 35MM SLIDE, INSTANT,
 * THIN BLACK or 35-TO-120 burned into the picture's edges at the preview-resize hook, after LIGHT
 * LEAKS and before DATE STAMP (which sits inside the border). Only border pixels are written (the
 * library's contract), so the cost follows the border area, not the 40 MP frame: the band rows and
 * the side columns are cleaned+invalidated before the draw and cleaned after it.
 * Edge printing: FujiMod's strings with the X-T5's film name unknown here, so "FUJIFILM" and a frame
 * number counting shots since boot (1..36, as a roll). */
#include <stdint.h>
#include "x70_film_border.h"
#include "leaks.h"

uint32_t fm_item_value(unsigned item);

enum { LINE = 64 };

static void range(volatile unsigned char *start, uint32_t bytes, bool clean_only)
{
    for (uintptr_t a = (uintptr_t)start & ~(uintptr_t)(LINE - 1); a < (uintptr_t)start + bytes; a += LINE) {
        if (clean_only)
            __asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
        else
            __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
    }
}

/* The byte ranges a draw may write (x70_film_border.h): the top and bottom bands, and the side
 * columns of the rows between. */
static void border_cache(unsigned char *data, uint32_t pitch, const struct x70_border_layout *l, bool clean_only)
{
    for (unsigned y = 0; y < l->height; ++y) {
        unsigned char *row = data + (uintptr_t)y * pitch;
        if (y < l->top || y >= l->height - l->bottom) {
            range(row, l->width * 2, clean_only);
        } else {
            if (l->left)
                range(row, l->left * 2, clean_only);
            if (l->right)
                range(row + (l->width - l->right) * 2, l->right * 2, clean_only);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static struct x70_border_layout layout;
static unsigned frame;
uint32_t fm_borders_status;          /* last shot: 0 drawn, 1 off, 2 geometry, 3 layout, 4 draw */

/* Border thickness of the latest frame, for DATE STAMP (0 when no border was drawn). */
void fm_borders_insets(unsigned *left, unsigned *right, unsigned *bottom)
{
    bool drawn = fm_borders_status == 0 && layout.style != X70_BORDER_CONVERSION;
    *left = drawn ? layout.left : 0;
    *right = drawn ? layout.right : 0;
    *bottom = drawn ? layout.bottom : 0;
}

void fm_borders_apply(const void *descriptor)
{
    unsigned style = fm_item_value(FM_ITEM_BORDERS);
    fm_borders_status = 1;
    if (!style || style > X70_BORDER_STYLES)
        return;
    const volatile uint32_t *d = descriptor;
    unsigned char *data = (unsigned char *)(uintptr_t)(d[2] | (uint64_t)d[3] << 32);
    uint32_t pitch = d[8], bytes = d[9], height = d[10];
    fm_borders_status = 2;
    if (!data || ((uintptr_t)data & 3) || (pitch & 3) || (bytes & 3) || pitch < bytes || height < 64)
        return;
    fm_borders_status = 3;
    if (x70_border_layout(style - 1, bytes / 2, height, &layout))
        return;
    frame = frame % 36 + 1;
    char top[16], bottom[40];
    unsigned n = 0;
    top[n++] = X70_BORDER_ARROW[0], top[n++] = ' ';
    if (frame >= 10)
        top[n++] = (char)('0' + frame / 10);
    top[n++] = (char)('0' + frame % 10), top[n] = 0;
    const char film[] = "FUJIFILM ";
    n = 0;
    for (const char *c = film; *c; ++c)
        bottom[n++] = *c;
    bottom[n++] = X70_BORDER_ARROW[0], bottom[n++] = ' ';
    if (frame >= 10)
        bottom[n++] = (char)('0' + frame / 10);
    bottom[n++] = (char)('0' + frame % 10), bottom[n++] = 'A', bottom[n] = 0;
    const struct x70_border_raster raster = {data, bytes / 2, height, pitch};
    border_cache(data, pitch, &layout, false);
    fm_borders_status = 4;
    if (x70_border_draw(&raster, &layout, top, bottom))
        return;
    border_cache(data, pitch, &layout, true);
    fm_borders_status = 0;
}
