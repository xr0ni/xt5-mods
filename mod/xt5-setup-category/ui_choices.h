#ifndef FM_UI_CHOICES_H
#define FM_UI_CHOICES_H

#include <stdint.h>

/* One selectable choice of a stock setting: its value key and display label. Generated from the atlas
 * choice dump (ui_choices.generated.c), sorted by setting then key. Used to show a LIST setting's current
 * value as text ("5600K") and to fill the edit picker. */
struct xc_choice { uint16_t setting, key; const char *label; };
extern const struct xc_choice xc_choices[];
extern const unsigned xc_choices_n;

/* Label of the choice whose key == `value` for `setting`, or 0 if unknown. */
const char *fm_choice_label(unsigned setting, unsigned value);
/* Number of labelled choices for `setting` (0 if none dumped). */
unsigned fm_choice_count(unsigned setting);
/* The idx-th choice of `setting`: returns its label and sets *key to its value key, or 0. */
const char *fm_choice_at(unsigned setting, unsigned idx, unsigned *key);

#endif
