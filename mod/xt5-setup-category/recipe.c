/* Recipe JSON -> X-T5 property writes. See recipe.h. The map is the on-camera read-back
 * (recipes-re/NOTES.md, 2026-11-29). Build the host test:  cc -DRECIPE_TEST recipe.c -o t && ./t  */
#include "recipe.h"

/* ---- tiny string helpers (no libc in the mod) ---- */

static int lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int is_alnum(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

/* Match two strings after normalising: lowercase, keep only [a-z0-9] (so "Classic Chrome",
 * "classic_chrome", "CLASSICCHROME" all compare equal; "PRO Neg. Hi" -> "proneghi"). */
static int norm_eq(const char *a, const char *b)
{
    for (;;) {
        while (*a && !is_alnum(*a)) ++a;
        while (*b && !is_alnum(*b)) ++b;
        if (!*a || !*b) return !*a && !*b;
        if (lc(*a) != lc(*b)) return 0;
        ++a, ++b;
    }
}

/* ---- JSON field extraction (flat object; known keys only) ---- */

/* Find the value text for "key" within [json, json+len). Sets *vs to the first value char (after the
 * colon and spaces) and returns 1, or returns 0 if the key is absent. Matches "key" exactly (the
 * closing quote guards against prefixes, e.g. "white_balance" vs "white_balance_red"). */
static int find_value(const char *json, unsigned len, const char *key, const char **vs)
{
    for (unsigned i = 0; i + 1 < len; ++i) {
        if (json[i] != '"') continue;
        const char *k = key;
        unsigned j = i + 1;
        while (j < len && *k && json[j] == *k) ++j, ++k;
        if (*k || j >= len || json[j] != '"') continue;     /* full key then closing quote */
        ++j;
        while (j < len && (json[j] == ' ' || json[j] == '\t')) ++j;
        if (j >= len || json[j] != ':') continue;
        ++j;
        while (j < len && (json[j] == ' ' || json[j] == '\t' || json[j] == '\n' || json[j] == '\r')) ++j;
        if (j >= len) return 0;
        *vs = &json[j];
        return 1;
    }
    return 0;
}

/* Parse a signed integer at p (JSON number). Returns 1 and sets *out on success. */
static int parse_int(const char *p, const char *end, int *out)
{
    int sign = 1, got = 0, v = 0;
    if (p < end && (*p == '-' || *p == '+')) { sign = (*p == '-') ? -1 : 1; ++p; }
    while (p < end && *p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); ++p; got = 1; }
    if (!got) return 0;
    *out = v * sign;
    return 1;
}

/* Copy a JSON string value (p points at the opening quote) into dst[cap], NUL-terminated. */
static void copy_string(const char *p, const char *end, char *dst, unsigned cap)
{
    unsigned n = 0;
    if (p < end && *p == '"') ++p;
    while (p < end && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && p + 1 < end) ++p;             /* keep the escaped char literally */
        dst[n++] = *p++;
    }
    dst[n] = 0;
}

/* ---- the field map (recipes-re/NOTES.md) ---- */

/* Numeric slider: internal = scale*displayed + base, clamped to [lo, hi] displayed. On-camera dry-run
 * calibrated (2026-11-29): sharpness/color/clarity are REVERSED (scale -1); highlight/shadow are stored
 * at half-step (scale 2); NR is forward. WB shift (1811/1766) commits via apply-by-key (kind 1),
 * like color: a raw write to its register does not take. */
/* kind 0 = raw write (value = scale*displayed + base); kind 1 = apply-by-key (the same expression is
 * the menu KEY, applied with ui_apply_property_option). Color must use apply-by-key: its raw register
 * is double-scaled so a direct write can't hit the odd steps (confirmed on camera: apply key 2 = +2,
 * so key = 4 - displayed). The other sliders commit correctly on a raw write. */
struct num_field { const char *key; unsigned id; int scale, base, lo, hi; unsigned kind; };
static const struct num_field num_fields[] = {
    { "sharpness",   1745, -1, 4, -4, 4, 0 },   /* raw = 4 - displayed */
    { "color",       1742, -1, 4, -4, 4, 1 },   /* apply-by-key: key = 4 - displayed */
    { "clarity",     1504, -1, 6, -5, 5, 0 },   /* raw = 6 - displayed */
    { "highlight",   1750,  2, 4, -2, 4, 0 },   /* raw = (displayed+2)*2 */
    { "shadow",      1753,  2, 4, -2, 4, 0 },
    { "high_iso_nr", 1501,  1, 4, -4, 4, 0 },   /* raw = displayed + 4 */
    /* WB shift: RAW write (kind 0). id 1766 = RED, id 1811 = BLUE (swapped vs first guess), and the
     * register is INVERTED: value = 9 - display (neutral 9, range 0..18). Pinned on-camera 2026-12-01:
     * wrote 1766=10 -> R-1, 1811=6 -> B+3; sweep neutral = 9 both. So scale -1, base 9.
     * (1804/1759 were a wholly wrong register; 1811/1766 is the fine-tune store.) */
    { "white_balance_red",  1766, -1, 9, -9, 9, 0 },
    { "white_balance_blue", 1811, -1, 9, -9, 9, 0 },
};

struct enum_opt { const char *name; int code; };
/* kind 1 = ui_apply_property_option(id, code) where code is the menu KEY; kind 0 =
 * fuji_native_property_write(id, code) raw. On-camera confirmed (2026-11-29): the picture enums
 * (film/WB/DR/chrome/fx) commit through apply-by-key with the menu key; grain SIZE commits with a raw
 * write. Grain ROUGHNESS (266) is intentionally absent: it has a separate committed store that an
 * apply from our menu context does not update, so it cannot be set from here yet (recipes-re/NOTES.md). */
struct enum_field { const char *key; unsigned id; const struct enum_opt *opts; unsigned n; unsigned kind; };

/* Film simulation = apply-by-key on the 14-row grouped node 1699. Keys from the menu tree, spot-checked
 * on camera: Classic Chrome=14, Velvia=3, Sepia=5. */
static const struct enum_opt film_opts[] = {
    { "provia", 0 }, { "standard", 0 }, { "velvia", 3 }, { "vivid", 3 }, { "astia", 1 }, { "soft", 1 },
    { "classic chrome", 14 }, { "reala ace", 17 }, { "pro neg hi", 13 }, { "pro neg std", 12 },
    { "classic neg", 15 }, { "classic negative", 15 }, { "nostalgic neg", 16 }, { "nostalgic negative", 16 },
    { "eterna", 18 }, { "cinema", 18 }, { "eterna bleach bypass", 19 }, { "bleach bypass", 19 },
    { "acros", 20 }, { "acros red", 20 }, { "acros yellow", 20 }, { "acros green", 20 },
    { "monochrome", 7 }, { "monochrome red", 7 }, { "monochrome yellow", 7 }, { "monochrome green", 7 },
    { "mono", 7 }, { "sepia", 5 },
};
static const struct enum_opt dr_opts[] = {   /* apply-by-key on 1728; DR400=3 confirmed */
    { "auto", 0 }, { "dr100", 1 }, { "100", 1 }, { "dr200", 2 }, { "200", 2 }, { "dr400", 3 }, { "400", 3 },
};
static const struct enum_opt wb_opts[] = {   /* apply-by-key on 1485; Daylight=7 confirmed */
    { "white priority", 1 }, { "auto white priority", 1 }, { "auto", 0 }, { "ambience priority", 2 },
    { "custom1", 3 }, { "custom2", 4 }, { "custom3", 5 }, { "color temperature", 6 }, { "kelvin", 6 },
    { "daylight", 7 }, { "fine", 7 }, { "shade", 8 },
    { "fluorescent1", 9 }, { "fluorescent light1", 9 }, { "fluorescent2", 10 }, { "fluorescent light2", 10 },
    { "fluorescent3", 11 }, { "fluorescent light3", 11 }, { "incandescent", 12 }, { "underwater", 13 },
};
/* Color Chrome / FX Blue = apply-by-key, forward keys (269 key2=Strong, 270 key1=Weak confirmed). */
static const struct enum_opt off_weak_strong[] = { { "off", 0 }, { "weak", 1 }, { "strong", 2 } };
static const struct enum_field enum_fields[] = {
    { "film_simulation",      1699, film_opts,       sizeof film_opts / sizeof film_opts[0], 1 },
    { "dynamic_range",        1728, dr_opts,         sizeof dr_opts / sizeof dr_opts[0],     1 },
    { "white_balance",        1485, wb_opts,         sizeof wb_opts / sizeof wb_opts[0],     1 },
    { "color_chrome_effect",  269,  off_weak_strong, 3, 1 },
    { "color_chrome_fx_blue", 270,  off_weak_strong, 3, 1 },
};

static void add_kind(struct recipe *out, unsigned id, int value, unsigned kind)
{
    if (out->count < RECIPE_MAX_WRITES) {
        out->writes[out->count].id = id;
        out->writes[out->count].value = value;
        out->writes[out->count].kind = kind;
        ++out->count;
    }
}
static void add(struct recipe *out, unsigned id, int value) { add_kind(out, id, value, 0); }

/* Scan the whole buffer for "<prefix><id>": <int> and add a write of kind `kind`. */
static void scan_raw(const char *json, unsigned len, struct recipe *out, const char *prefix, unsigned kind)
{
    unsigned pl = 0;
    while (prefix[pl]) ++pl;
    const char *end = json + len;
    for (unsigned i = 0; i + pl + 1 < len; ++i) {
        if (json[i] != '"') continue;
        unsigned j = i + 1, p = 0;
        while (p < pl && json[j] == prefix[p]) ++j, ++p;
        if (p < pl) continue;
        unsigned id = 0, gotid = 0;
        while (j < len && json[j] >= '0' && json[j] <= '9') { id = id * 10 + (json[j] - '0'); ++j; gotid = 1; }
        if (!gotid || j >= len || json[j] != '"') continue;
        ++j;
        while (j < len && (json[j] == ' ' || json[j] == '\t')) ++j;
        if (j >= len || json[j] != ':') continue;
        ++j;
        while (j < len && (json[j] == ' ' || json[j] == '\t')) ++j;
        int v;
        if (parse_int(&json[j], end, &v)) add_kind(out, id, v, kind);
    }
}

/* Grain goes to OUR grain drawer, not a stock property: the stock grain apply is a no-op from our menu
 * context (x70view's recipes found the same). roughness + size collapse to one grain level, emitted as
 * kind 2 (menu.c writes the GRAIN mod item). OFF or absent roughness emits nothing. */
static void scan_grain(const char *json, unsigned len, struct recipe *out)
{
    const char *vs, *end = json + len;
    char rough[16] = {0}, size[16] = {0};
    if (find_value(json, len, "grain_roughness", &vs) && *vs == '"') copy_string(vs, end, rough, sizeof rough);
    if (!rough[0] || norm_eq(rough, "off"))
        return;
    if (find_value(json, len, "grain_size", &vs) && *vs == '"') copy_string(vs, end, size, sizeof size);
    int level = (norm_eq(rough, "strong") ? 2 : 0) + (norm_eq(size, "large") ? 1 : 0) + 1;  /* 1..4 */
    add_kind(out, 0, level, 2);
}

int recipe_parse(const char *json, unsigned len, struct recipe *out)
{
    if (!json || !out) return -1;
    out->count = 0;
    out->name[0] = 0;
    const char *end = json + len, *vs;

    if (find_value(json, len, "name", &vs))
        copy_string(vs, end, out->name, RECIPE_NAME_MAX);

    for (unsigned f = 0; f < sizeof num_fields / sizeof num_fields[0]; ++f) {
        const struct num_field *nf = &num_fields[f];
        int d;
        if (!find_value(json, len, nf->key, &vs) || !parse_int(vs, end, &d)) continue;
        if (d < nf->lo) d = nf->lo;
        if (d > nf->hi) d = nf->hi;
        add_kind(out, nf->id, nf->scale * d + nf->base, nf->kind);
    }

    for (unsigned f = 0; f < sizeof enum_fields / sizeof enum_fields[0]; ++f) {
        const struct enum_field *ef = &enum_fields[f];
        if (!find_value(json, len, ef->key, &vs) || *vs != '"') continue;
        char val[32];
        copy_string(vs, end, val, sizeof val);
        for (unsigned o = 0; o < ef->n; ++o)
            if (norm_eq(val, ef->opts[o].name)) { add_kind(out, ef->id, ef->opts[o].code, ef->kind); break; }
    }

    /* Calibration passthroughs: "raw_<id>": <v> writes <v> to property <id> (fuji_native_property_write);
     * "opt_<id>": <row> applies menu row <row> of setting <id> (ui_apply_property_option). Both scan the
     * whole buffer so several keys work in one recipe. Used to pin unknown encodings on a dry-run. */
    scan_grain(json, len, out);
    scan_raw(json, len, out, "raw_", 0);
    scan_raw(json, len, out, "opt_", 1);
    return (int)out->count;
}

#ifdef RECIPE_TEST
#include <stdio.h>
#include <string.h>
static const char PORTRA[] =
    "{\"protected\":true,\"v\":1,\"name\":\"Kodak Portra 800 v2\","
    "\"film_simulation\":\"Classic Chrome\",\"dynamic_range\":\"dr400\","
    "\"white_balance\":\"daylight\",\"white_balance_red\":3,\"white_balance_blue\":-6,"
    "\"highlight\":0,\"shadow\":-2,\"color\":-2,\"sharpness\":-2,\"high_iso_nr\":-2,"
    "\"grain_roughness\":\"strong\",\"grain_size\":\"small\","
    "\"color_chrome_effect\":\"strong\",\"color_chrome_fx_blue\":\"strong\"}";

struct expect { unsigned id; int value; };
static const struct expect WANT[] = {   /* calibrated sliders (raw) + enums (apply-by-key / raw grain size) */
    {1745,6},{1742,6},{1750,4},{1753,0},{1501,2},   /* sharp-2->6, color-2->key6, hi0->4, sh-2->0, nr-2->2 */
    {1699,14},{1485,7},{1728,3},                     /* film Classic Chrome=14, WB daylight=7, DR400=3 */
    {269,2},{270,2},{0,3},                           /* chrome strong=2, fx strong=2, grain(kind2) strong+small=3 */
    {1766,6},{1811,15},                              /* WB shift red 3 -> 6 (9-3), blue -6 -> 15 (9+6), raw inverted */
};

int main(void)
{
    struct recipe r;
    int n = recipe_parse(PORTRA, (unsigned)strlen(PORTRA), &r);
    printf("name=\"%s\" writes=%d\n", r.name, n);
    for (unsigned i = 0; i < r.count; ++i)
        printf("  id %u val %d\n", r.writes[i].id, r.writes[i].value);

    int fail = 0;
    if (strcmp(r.name, "Kodak Portra 800 v2")) { printf("FAIL name\n"); fail = 1; }
    for (unsigned w = 0; w < sizeof WANT / sizeof WANT[0]; ++w) {
        int found = 0;
        for (unsigned i = 0; i < r.count; ++i)
            if (r.writes[i].id == WANT[w].id) {
                found = 1;
                if (r.writes[i].value != WANT[w].value)
                    printf("FAIL id %u: got %d want %d\n", WANT[w].id, r.writes[i].value, WANT[w].value), fail = 1;
            }
        if (!found) printf("FAIL id %u missing\n", WANT[w].id), fail = 1;
    }
    printf(fail ? "TEST FAILED\n" : "TEST PASSED\n");
    return fail;
}
#endif
