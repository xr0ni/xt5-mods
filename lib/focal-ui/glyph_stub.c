/* App-provided glyph hooks. The glyphs lib declares these weak and calls them; our ledger linker does not
 * resolve undefined-weak to 0, so we define the stubs. Phase 1 draws shapes only (no text/artwork), so
 * there is no stock artwork and no font backend yet. A real rasterizer lands when Focal UI needs text. */
#include "x70_glyphs.h"

int x70_glyphs_artwork(unsigned int code, unsigned int size, struct x70_glyph_bitmap **glyph)
{
    (void)code; (void)size; (void)glyph;
    return 0;
}
