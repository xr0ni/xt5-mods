/* Choice-label lookup over the generated xc_choices table (sorted by setting, then key). Lets the menu show
 * a LIST setting's current value as text and fill the edit picker with real choice names + their value keys. */
#include "ui_choices.h"

static unsigned first_of(unsigned setting)   /* index of the first choice of `setting` (lower bound) */
{
    unsigned lo = 0, hi = xc_choices_n;
    while (lo < hi) {
        unsigned m = (lo + hi) / 2;
        if (xc_choices[m].setting < (uint16_t)setting)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

unsigned fm_choice_count(unsigned setting)
{
    unsigned i = first_of(setting), n = 0;
    while (i + n < xc_choices_n && xc_choices[i + n].setting == (uint16_t)setting)
        ++n;
    return n;
}

const char *fm_choice_label(unsigned setting, unsigned value)
{
    for (unsigned i = first_of(setting); i < xc_choices_n && xc_choices[i].setting == (uint16_t)setting; ++i)
        if (xc_choices[i].key == (uint16_t)value)
            return xc_choices[i].label;
    return 0;
}

const char *fm_choice_at(unsigned setting, unsigned idx, unsigned *key)
{
    unsigned i = first_of(setting), n = 0;
    for (; i < xc_choices_n && xc_choices[i].setting == (uint16_t)setting; ++i, ++n)
        if (n == idx) {
            if (key)
                *key = xc_choices[i].key;
            return xc_choices[i].label;
        }
    return 0;
}
