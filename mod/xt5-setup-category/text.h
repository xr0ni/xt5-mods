#ifndef FM_UI_TEXT_H
#define FM_UI_TEXT_H

#include "osd.h"
#include "ui_font.h"

/* Draw a string with a UI font (ui_font.generated.c), top-left glyph pixel at (x,y), one color, `track`
 * extra pixels between glyphs (Michroma wants 0.10-0.20 em; pass a few px). Unknown chars are skipped.
 * Runs are drawn onto the line, so draw the graphite base (fm_osd_base) first on a takeover screen. */
void fm_text(const struct fm_osd *osd, const struct fm_font *f, int x, int y, const char *s,
             uint32_t color, int track);

/* Pixel width of a string in font f with tracking `track` (for right-alignment / centering). */
unsigned fm_text_width(const struct fm_font *f, const char *s, int track);

#endif
