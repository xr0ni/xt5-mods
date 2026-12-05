/* Recipe loader: parse a Fuji X Weekly-style JSON recipe (flat object, as shared on fujixweekly.com)
 * and encode each field into an X-T5 native property write (id, value). Pure logic, no device deps,
 * so it is unit-tested on the host (recipe.c, RECIPE_TEST). The id/encoding map is the on-camera
 * read-back result recorded in recipes-re/NOTES.md (2026-11-29). The actual property writes + SAVE to
 * a C-slot are done elsewhere, with the user present, behind a dry-run. */
#ifndef FM_RECIPE_H
#define FM_RECIPE_H

enum { RECIPE_MAX_WRITES = 24, RECIPE_NAME_MAX = 48 };

/* kind 0 = fuji_native_property_write(id, value); kind 1 = ui_apply_property_option(id, value) (value
 * is the menu row index) — used to test the camera's own apply-by-row path for enum settings. */
struct prop_write { unsigned id; int value; unsigned kind; };

struct recipe {
    struct prop_write writes[RECIPE_MAX_WRITES];
    unsigned count;
    char name[RECIPE_NAME_MAX];   /* UTF-8 recipe name (for the C-slot label); empty if none */
};

/* Parse `len` bytes of JSON at `json` into `out`. Returns the number of fields encoded (>=0), or a
 * negative value on a hard error (bad buffer). Unknown keys and unmappable enum values are skipped
 * (counted via out->skipped is not kept; they just do not appear in writes) so a recipe with extra
 * fields still loads its known ones. */
int recipe_parse(const char *json, unsigned len, struct recipe *out);

#endif
