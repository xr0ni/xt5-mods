/* Focal UI (X-T5) -- phase 1: bring up jacintosalz's XP5 software-OSD render pipeline
 * (justjake/x70view#1993, "Focal target with interim software OSD") on the X-T5 4.31.
 *
 * The Focal toolkit is architecture-neutral C: a retained-mode layer tree -> display list -> portable quad
 * batch -> CPU rasterizer (Focal_Software_draw), with NO OpenGL backend. We vendored its core render libs
 * into lib/focal + lib/glyphs + lib/vectors. This lib drives that pipeline. The Focal API takes float
 * coordinates, so all of it lives here (this lib compiles with FP); the entry point below is FP-free
 * (pointer + ints) so the mod's -mgeneral-regs-only hook code can call it and composite the result. */
#include <stdint.h>
#include "focal_software_renderer.h"   /* Focal_Software_draw */
#include "focal_layer_gl.h"            /* Focal_LayerGL*, pulls layer_tree + glyphs + vectors */
#include "focal_display_list.h"        /* Focal_DL* */

/* Build a single filled marker sized w x h and rasterize it into `rgba` (straight RGBA8, w*h*4 bytes).
 * Returns 1 on success. Mirrors focal-xh2s-target/hello.c::build_marker minus the X-H2S xp5-osd hook. */
int fm_focal_render_marker(uint8_t *rgba, int w, int h)
{
    struct Focal_DLItem item;
    struct Focal_DLArena arena;
    struct Focal_DLWriter writer;
    struct Focal_DLSpan span, *compact;
    struct Focal_Layer layer;
    struct Focal_LayerTree tree;
    static struct Focal_LayerGL batch;

    Focal_DLArena_init(&arena, &item, 1, 0, 0);
    Focal_LayerTree_init(&tree, &layer, 1, &arena, &compact);
    uint16_t root = Focal_Layer_add(&tree, FOCAL_LAYER_NONE, 1, 0);
    Focal_Layer_setFrame(&tree, root, 0, 0, w, h);

    Focal_DLWriter_begin(&writer, &arena);
    struct Focal_DLItem *rect = Focal_DL_write(&writer, FOCAL_DL_RECT);
    if (!rect)
        return 0;
    rect->w = w * 8;
    rect->h = h * 8;
    rect->rgba = 0xffedeae8u;           /* opaque near-white test fill (Cine TEXT) */
    if (Focal_DLWriter_end(&writer, &span) != 0)
        return 0;
    Focal_Layer_setContent(&tree, root, span);

    Focal_LayerGL_init(&batch);
    return Focal_LayerGL_build(&batch, &tree, w, h, 0, 0) == 0 &&
           Focal_Software_draw(&batch, 0, 0, 0, rgba, w, h, 0) == 0;
}
