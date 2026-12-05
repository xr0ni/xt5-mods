/* Recipe catalog + C1-C7 slots: the recipe files on the SD card and the slot->file assignments.
 * Recipes live in A:\FUJIMOD\RECIPES\*.JSN (recipe_cat.c). Selecting a slot applies that recipe via
 * the recipe.c engine; "saving to C1" is assigning a file to the slot, not a native C-slot write. */
#ifndef FM_RECIPE_CAT_H
#define FM_RECIPE_CAT_H

enum {
    RECIPE_SLOT_FILES = 72,      /* most recipe files the catalog lists (FujiMod ships ~54) */
    RECIPE_FILE_MAX = 2048,      /* biggest recipe file we read */
    RECIPE_FNAME_MAX = 16,       /* 8.3 filename + headroom */
    RECIPE_DISP_MAX = 48,        /* display name (matches recipe.name) */
};

#define RECIPE_DIR    "A:\\FUJIMOD\\RECIPES"   /* fs_dir_open / fs_path_volume path */
#define RECIPE_SUBDIR "RECIPES\\"              /* prefix for read_file (it prepends A:\FUJIMOD\) */

struct recipe_file { char file[RECIPE_FNAME_MAX]; char display[RECIPE_DISP_MAX]; };
struct recipe_catalog { unsigned count; struct recipe_file files[RECIPE_SLOT_FILES]; };

/* Enumerate RECIPE_DIR into `cat`. Returns file count (>=0) or a negative fs error. */
int recipe_catalog(struct recipe_catalog *cat);

#endif
