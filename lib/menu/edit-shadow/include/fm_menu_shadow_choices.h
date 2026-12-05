#ifndef FM_MENU_SHADOW_CHOICES_H
#define FM_MENU_SHADOW_CHOICES_H

#include "fm_menu_xp5.h"

struct fm_menu_shadow_choice {
    struct fm_menu_node node;
    unsigned int count;
    unsigned int context;
    int (*current)(unsigned int context);
    int (*apply)(unsigned int context, unsigned int value);
};

/* The caller owns count + 1 child rows and caption records. */
int FM_MenuShadow_choice(struct fm_menu_shadow_choice *choice,
                         const struct fm_menu_node *layout, struct fm_menu_node *parent,
                         int setting, uint32_t title, const uint32_t *labels,
                         struct fm_menu_row *rows, uint32_t (*records)[FM_MENU_RECORD_BYTES / 4]);
int FM_MenuShadow_choiceCommit(const struct fm_menu_shadow_choice *choice, unsigned int value);

#endif
