/* Recipe catalog: the recipe files on the card and their display names, from one manifest file.
 * fs_dir enumeration hit a drive/handle snag and reading each recipe for its name exhausts the fs
 * handle pool after ~4 opens (recipes-re/NOTES.md). So the card builder writes the whole list into
 * FUJIMOD\RECIPES.IDX -- one "FILENAME<TAB>Display Name" line per recipe -- and the mod reads just that
 * one file (via read_file, the proven A:\FUJIMOD\<name> path). A recipe file itself is read only when
 * a slot is applied (one open, well within the pool). */
#include <stdint.h>
#include "recipe.h"
#include "recipe_cat.h"

unsigned read_file(const char *name, void *buf, unsigned cap);   /* menu.c: reads A:\FUJIMOD\<name> */

volatile int recipe_cat_dbg[8];                                  /* 0 idx_bytes, 7 count (debug) */

static void copy_str(char *dst, const char *src, unsigned cap)
{
    unsigned i = 0;
    for (; src[i] && i + 1 < cap; ++i) dst[i] = src[i];
    dst[i] = 0;
}

/* 1 if display name a sorts before b (case-insensitive ASCII). */
static int name_before(const char *a, const char *b)
{
    for (unsigned i = 0;; ++i) {
        int ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return ca < cb;
        if (!ca) return 0;
    }
}

/* Fill `cat` from FUJIMOD\RECIPES.IDX ("file<TAB>name" per line). Returns count (>=0), or -1 if absent. */
int recipe_catalog(struct recipe_catalog *cat)
{
    static char idx[8192];
    cat->count = 0;
    for (int i = 0; i < 8; ++i) recipe_cat_dbg[i] = 0;

    /* Row 0 is NONE (no file): picking it clears the loaded recipe + its Exif comment (menu.c
     * recipe_apply_index). An empty slot also shows as row 0, so a slot always opens on a real row. */
    cat->files[0].file[0] = 0;
    copy_str(cat->files[0].display, "NONE", sizeof cat->files[0].display);
    cat->count = 1;

    unsigned idxlen = read_file("RECIPES.IDX", idx, sizeof idx);
    recipe_cat_dbg[0] = (int)idxlen;
    if (!idxlen)
        return 1;                                   /* just NONE */

    unsigned p = 0;
    while (p < idxlen && cat->count < RECIPE_SLOT_FILES) {
        struct recipe_file *rf = &cat->files[cat->count];
        unsigned fl = 0;
        while (p < idxlen && idx[p] != '\t' && idx[p] != '\n' && idx[p] != '\r') {
            if (fl + 1 < sizeof rf->file) rf->file[fl++] = idx[p];
            ++p;
        }
        rf->file[fl] = 0;
        unsigned dl = 0;
        if (p < idxlen && idx[p] == '\t') {
            ++p;
            while (p < idxlen && idx[p] != '\n' && idx[p] != '\r') {
                if (dl + 1 < sizeof rf->display) rf->display[dl++] = idx[p];
                ++p;
            }
        }
        rf->display[dl] = 0;
        while (p < idxlen && (idx[p] == '\n' || idx[p] == '\r')) ++p;
        if (fl == 0)
            continue;
        if (!rf->display[0])
            copy_str(rf->display, rf->file, sizeof rf->display);
        ++cat->count;
    }
    /* Alphabetical by display name (case-insensitive), keeping row 0 (NONE) first, so the picker is
     * always ordered regardless of RECIPES.IDX line order. Selection and highlight resolve by filename
     * (slot_file), never catalog index, so re-sorting is safe. Insertion sort, <= RECIPE_SLOT_FILES rows. */
    for (unsigned i = 2; i < (unsigned)cat->count; ++i) {
        struct recipe_file key = cat->files[i];
        unsigned j = i;
        while (j > 1 && name_before(key.display, cat->files[j - 1].display)) {
            cat->files[j] = cat->files[j - 1];
            --j;
        }
        cat->files[j] = key;
    }

    recipe_cat_dbg[7] = (int)cat->count;
    return (int)cat->count;
}
