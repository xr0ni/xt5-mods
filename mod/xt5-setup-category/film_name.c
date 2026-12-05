/* Vendored unchanged from FujiMod decomp/mods/lib/film-border (x70view), built with the mod flags. */
/* Base film names for edge printing (lib/film-border/include/x70_film_border.h). */
#include "x70_film_border.h"

/* Films whose variants print as one simple name: a name starting with the
 * left column (whole words, any case) prints the right column. */
static const struct { const char *prefix, *base; } bases[] = {
    {"ACROS", "ACROS"},             /* ACROS + Ye / R / G */
    {"MONOCHROME", "MONOCHROME"},   /* MONOCHROME + Ye / R / G FILTER, Monochrome STD / Yellow / Red / Green */
    {"ETERNA", "ETERNA"},           /* Eterna Bleach Bypass */
    {"PRO NEG", "PRO NEG."},        /* PRO Neg. Hi / Std */
    {"CLASSIC NEG", "CLASSIC NEGATIVE"},
    {"NOSTALGIC NEG", "NOSTALGIC NEGATIVE"},
};

/* Words that name a filter or a variant, dropped from the end of any other name. */
static const char *const suffixes[] = {"STD", "STANDARD", "HI", "LO", "Y", "YE", "R", "G", "O", "YELLOW", "RED",
                                       "GREEN", "ORANGE", "FILTER", "APPROX.", "VIVID", "SOFT"};

static unsigned int upper(unsigned int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int word_char(unsigned int c)
{
    c = upper(c);
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* name starts with prefix, ending on a word boundary. */
static int starts(const char *name, const char *prefix)
{
    while (*prefix)
        if (upper((unsigned char)*name++) != (unsigned char)*prefix++)
            return 0;
    return !word_char((unsigned char)*name);
}

static unsigned int copy(char *out, unsigned int size, const char *text, unsigned int length)
{
    unsigned int n = 0;
    if (!size)
        return 0;
    for (; n < length && n + 1 < size; ++n)
        out[n] = (char)upper((unsigned char)text[n]);
    out[n] = 0;
    return n;
}

unsigned int x70_border_film_base(const char *name, char *out, unsigned int size)
{
    unsigned int i, length = 0, end, k;
    if (!name)
        return copy(out, size, "", 0);
    for (i = 0; i < sizeof bases / sizeof bases[0]; ++i)
        if (starts(name, bases[i].prefix)) {
            while (bases[i].base[length])
                ++length;
            return copy(out, size, bases[i].base, length);
        }
    /* Otherwise cut at the first '+', '(' or '/', then drop trailing variant words. */
    while (name[length] && name[length] != '+' && name[length] != '(' && name[length] != '/')
        ++length;
    for (;;) {
        while (length && name[length - 1] == ' ')
            --length;
        for (end = length; end && name[end - 1] != ' '; --end);
        if (!end)
            break;                      /* a single word is the name */
        for (i = 0; i < sizeof suffixes / sizeof suffixes[0]; ++i) {
            for (k = 0; suffixes[i][k] && end + k < length && upper((unsigned char)name[end + k]) == (unsigned char)suffixes[i][k]; ++k);
            if (!suffixes[i][k] && end + k == length)
                break;
        }
        if (i == sizeof suffixes / sizeof suffixes[0])
            break;
        length = end;
    }
    return copy(out, size, name, length);
}
