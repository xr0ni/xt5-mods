/* Vendored unchanged from FujiMod decomp/mods/lib/film-border/include (x70view). */
#ifndef X70_FILM_BORDER_H
#define X70_FILM_BORDER_H
/* Film borders burned into a packed Y0 Y1 Cb Cr raster (full-range BT.601),
 * camera-independent. The frame overlays the picture's edges: only border
 * pixels are written, so the cost follows the border area and no picture
 * pixel is resampled. Everything is drawn procedurally from the raster's
 * size: any width, height and aspect ratio, nothing is stored as a bitmap.
 *
 * Every rectangle starts and ends on an even pixel, so each write is a whole
 * Y0 Y1 Cb Cr word and no chroma pair is shared with the picture. */

enum x70_border_style {
    X70_BORDER_NEGATIVE,    /* 35 mm negative: orange-brown rebate, sprocket holes, edge printing */
    X70_BORDER_SLIDE,       /* 35 mm slide: black rebate, sprocket holes, white edge printing */
    X70_BORDER_INSTANT,     /* white instant-film border, thicker at the bottom */
    X70_BORDER_THIN,        /* thin black frame */
    X70_BORDER_CONVERSION,  /* 35-to-120 conversion: 35 mm film shot on a 120 camera. The picture runs to every edge, black sprocket holes are punched into it, light-struck edge printing lies over it */
    X70_BORDER_STYLES
};

struct x70_border_raster {
    unsigned char *data;            /* word-aligned; Y0 Y1 Cb Cr per pixel pair */
    unsigned int width, height, stride;   /* width even; stride in bytes */
};

struct x70_border_layout {
    unsigned int style, width, height;
    unsigned int top, bottom, left, right;   /* border thickness, even pixels */
    unsigned int holes;                      /* 1: sprocket holes in the top and bottom bands */
    unsigned int hole_w, hole_h, hole_pitch, hole_x, hole_y, hole_radius, hole_count;
    unsigned int text_scale;                 /* font pixel size, even; 0: no edge printing */
    unsigned int text_x, text_top, text_bottom;   /* left edge; top row of the printing in each band */
    unsigned int text_limit;                 /* characters that fit between text_x and the right border */
    unsigned int ground, ink, hole_color;    /* packed Y Y Cb Cr words */
    /* Conversion: nothing is a border. top and bottom are the rows the draw may touch
     * (the rebate and the holes), left and right are 0, and the printing is blended
     * over the picture with ink_alpha (0..256; 0 in the other styles: opaque ink).
     * A nonzero `barcode` (set by the caller, e.g. the frame number) draws a DX-style
     * bar strip from barcode_x, bars of barcode_unit pixels, barcode_bars of them. */
    unsigned int bleed, ink_alpha;
    unsigned int barcode, barcode_x, barcode_y, barcode_unit, barcode_bars;
    /* Conversion printing is in smooth glyphs (smooth.c): smooth_h is the capital height, text_x
     * and text_gap the margin and the least space between repeats, text_top and text_bottom the
     * capitals' top row from the top edge and baseline row from the bottom edge. */
    unsigned int smooth_h, text_gap;
};

/* The raster is smaller than a frame can be drawn on: -22. */
int x70_border_layout(unsigned int style, unsigned int width, unsigned int height,
                      struct x70_border_layout *out);

/* In a conversion's smooth printing a string holds items separated by X70_BORDER_ITEM_SEP;
 * the items alternate and repeat along the edge, evenly spaced, as edge printing does. */
#define X70_BORDER_ITEM_SEP "|"

/* The simple base name of a film for edge printing: uppercase, without filter or
 * variant suffixes (ACROS + Ye (approx.) -> ACROS, Monochrome Yellow -> MONOCHROME,
 * PRO Neg. Hi -> PRO NEG.). Writes at most size - 1 characters and returns the length. */
unsigned int x70_border_film_base(const char *name, char *out, unsigned int size);

/* The arrow in edge printing. */
#define X70_BORDER_ARROW "\x01"

/* Pixels the printing takes (7 rows, 5 columns and a 1-column gap per glyph,
 * each scaled), for a string of `length` characters. */
unsigned int x70_border_text_width(const struct x70_border_layout *, unsigned int length);

/* Draws the frame. top_text prints in the top band, bottom_text in the
 * bottom band (either may be null); both are uppercased, characters the
 * font lacks print as blanks, and text longer than text_limit is cut.
 * Returns 0 or -22. Writes nothing outside the border. */
int x70_border_draw(const struct x70_border_raster *, const struct x70_border_layout *,
                    const char *top_text, const char *bottom_text);

/* A perforation's color on a scanned negative: no film at all, so the scanner's light passes, near
 * white (252, 250, 246) and brighter than the film base in every channel; it inverts to black. */
#define X70_BORDER_CLEAR_HOLE 0x817efafau

/* The rows and columns a draw may have written, as byte ranges for cache
 * maintenance: the top band is rows [0, top), the bottom band rows
 * [height - bottom, height); in the rows between, [0, left * 2) and
 * [(width - right) * 2, width * 2) of each. */
#endif
