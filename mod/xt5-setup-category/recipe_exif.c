/* RECIPE EXIF (FujiMod recipe-exif, X-T5 port): the loaded recipe's name and settings in each saved JPEG's
 * Exif UserComment, which the X-T5 already reserves (256 bytes, UNDEFINED, blank). xpan.c's Exif hook
 * writes it in place; nothing is resized.
 *
 * Text: "<name> | key: value, key: value, ..." from the recipe file's top-level pairs, in file order,
 * without "name" and the raw register entries ("raw_*", "opt_*"); quotes dropped. At most 248 bytes
 * (256 less the 8-byte "ASCII\0\0\0" code); cut at the last whole pair that fits.
 *
 * Set when a recipe is applied (menu.c recipe_apply_index) and again on the first MENU open after power-on
 * from the saved selection, so photos stay tagged across a power cycle. Settings changed by hand after
 * loading are not tracked: the comment names the recipe that was loaded. */
#include <stdbool.h>
#include <stdint.h>
#include "xpan.h"

enum { TEXT = 248 };
static char text[TEXT + 1];
static volatile unsigned text_length;

const char *fm_recipe_exif_text(unsigned *length)
{
    *length = text_length;
    return text_length ? text : 0;
}

static bool skip_key(const char *k, unsigned n)
{
    if (n == 4 && k[0] == 'n' && k[1] == 'a' && k[2] == 'm' && k[3] == 'e')
        return true;
    return n >= 4 && ((k[0] == 'r' && k[1] == 'a' && k[2] == 'w' && k[3] == '_') ||
                      (k[0] == 'o' && k[1] == 'p' && k[2] == 't' && k[3] == '_'));
}

/* A JSON string at j[i] == '"': its content [*s, *s + *n) and the index after the closing quote. */
static unsigned string_at(const char *j, unsigned len, unsigned i, unsigned *s, unsigned *n)
{
    unsigned k = i + 1;
    while (k < len && j[k] != '"')
        k += j[k] == '\\' ? 2 : 1;
    *s = i + 1, *n = (k < len ? k : len) - (i + 1);
    return k < len ? k + 1 : len;
}

static unsigned put(char *out, unsigned at, const char *src, unsigned n)
{
    for (unsigned i = 0; i < n && at < TEXT; ++i) {
        char c = src[i];
        out[at++] = (c >= 0x20 && c <= 0x7e) ? c : '?';
    }
    return at;
}

void fm_recipe_exif_set(const char *j, unsigned len)
{
    if (!j || !len) {                             /* no recipe: no comment */
        text_length = 0;
        return;
    }
    char out[TEXT];
    unsigned at = 0, name_s = 0, name_n = 0, pairs = 0, depth = 0;
    /* the name first */
    for (unsigned i = 0; i < len; ++i) {
        if (j[i] == '{' || j[i] == '[') { ++depth; continue; }
        if (j[i] == '}' || j[i] == ']') { --depth; continue; }
        if (j[i] != '"') continue;
        unsigned ks, kn;
        i = string_at(j, len, i, &ks, &kn);
        while (i < len && (j[i] == ' ' || j[i] == '\t' || j[i] == '\r' || j[i] == '\n')) ++i;
        if (i >= len || j[i] != ':') { --i; continue; }
        if (depth == 1 && kn == 4 && j[ks] == 'n' && j[ks + 1] == 'a' && j[ks + 2] == 'm' && j[ks + 3] == 'e') {
            ++i;
            while (i < len && (j[i] == ' ' || j[i] == '\t')) ++i;
            if (i < len && j[i] == '"')
                string_at(j, len, i, &name_s, &name_n);
            break;
        }
    }
    at = put(out, at, name_n ? j + name_s : "RECIPE", name_n ? name_n : 6);
    depth = 0;
    for (unsigned i = 0; i < len; ++i) {
        char c = j[i];
        if (c == '{' || c == '[') { ++depth; continue; }
        if (c == '}' || c == ']') { --depth; continue; }
        if (c != '"') continue;
        unsigned ks, kn;
        i = string_at(j, len, i, &ks, &kn);
        while (i < len && (j[i] == ' ' || j[i] == '\t' || j[i] == '\r' || j[i] == '\n')) ++i;
        if (i >= len || j[i] != ':') { --i; continue; }
        ++i;
        while (i < len && (j[i] == ' ' || j[i] == '\t' || j[i] == '\r' || j[i] == '\n')) ++i;
        unsigned vs = i, vn = 0;
        if (i < len && j[i] == '"') {
            i = string_at(j, len, i, &vs, &vn) - 1;
        } else if (i < len && (j[i] == '{' || j[i] == '[')) {
            --i;                                  /* nested: counted by the depth above, not printed */
            continue;
        } else {
            while (i + vn < len && j[i + vn] != ',' && j[i + vn] != '}' && j[i + vn] != '\r' && j[i + vn] != '\n')
                ++vn;
            while (vn && j[i + vn - 1] == ' ') --vn;
            i += vn ? vn - 1 : 0;
        }
        if (depth != 1 || skip_key(j + ks, kn) || !vn)
            continue;
        unsigned need = (pairs ? 2 : 3) + kn + 2 + vn;
        if (at + need > TEXT)
            break;                                /* the last whole pair that fits */
        at = put(out, at, pairs ? ", " : " | ", pairs ? 2 : 3);
        at = put(out, at, j + ks, kn);
        at = put(out, at, ": ", 2);
        at = put(out, at, j + vs, vn);
        ++pairs;
    }
    text_length = 0;                              /* the still task never sees a half-written text */
    __asm__ volatile("dmb ish" ::: "memory");
    for (unsigned i = 0; i < at; ++i)
        text[i] = out[i];
    text[at] = 0;
    __asm__ volatile("dmb ish" ::: "memory");
    text_length = at;
}
