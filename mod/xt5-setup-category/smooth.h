/* Vendored unchanged from FujiMod decomp/mods/lib/film-border (x70view), built with the mod flags. */
#ifndef X70_FILM_BORDER_SMOOTH_H
#define X70_FILM_BORDER_SMOOTH_H
/* Anti-aliased condensed sans glyphs of the 35-to-120 conversion's edge print: 8-bit
 * coverage bitmaps of SMOOTH_ROWS rows (CAP of capital height with PAD above and below),
 * in font.c's glyph order. Data: font_smooth.generated.c (generate_font.py). */
#define X70_SMOOTH_ROWS 32u
#define X70_SMOOTH_CAP 26u
#define X70_SMOOTH_PAD 3u

extern const unsigned char x70_border_smooth_cols[];
#ifndef XPP_BORDER_FONT_INDEXED
extern const unsigned short x70_border_smooth_offset[];
#ifdef XPP_BORDER_FONT_HEAP
/* Target switch (x100f-212.h): the coverage bitmaps are packed in the build and unpacked into a heap block
 * (X70_BORDER_SMOOTH_BYTES) by their user; x70_border_smooth_data is that block, 0 while none is held. */
#define X70_BORDER_SMOOTH_BYTES 29248u
extern const unsigned char *x70_border_smooth_data;
void x70_border_smooth_unpack(unsigned char *out);
#else
extern const unsigned char x70_border_smooth_data[];
#endif
#endif
#endif
