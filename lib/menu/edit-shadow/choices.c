#include "fm_menu_shadow_choices.h"

int FM_MenuShadow_choice(struct fm_menu_shadow_choice *choice,
                         const struct fm_menu_node *layout, struct fm_menu_node *parent,
                         int setting, uint32_t title, const uint32_t *labels,
                         struct fm_menu_row *rows, uint32_t (*records)[FM_MENU_RECORD_BYTES / 4])
{
    if (!choice->current || !choice->apply || !choice->count || choice->count > FM_MENU_MAX_ROWS)
        return -1;
    choice->node = *layout;
    choice->node.parent = parent;
    choice->node.setting = setting;
    choice->node.children = rows;
    choice->node.records = (unsigned char *)records;
    for (unsigned int value = 0; value < choice->count; ++value) {
        rows[value] = (struct fm_menu_row){.key = (int)value};
        for (unsigned int word = 0; word < FM_MENU_RECORD_BYTES / 4; ++word)
            records[value][word] = 0;
        records[value][0] = title;
        records[value][2] = labels[value];
        records[value][4] = labels[value];
    }
    rows[choice->count] = (struct fm_menu_row){.key = FM_MENU_END_KEY};
    for (unsigned int word = 0; word < FM_MENU_RECORD_BYTES / 4; ++word)
        records[choice->count][word] = UINT32_MAX;
    return 0;
}

int FM_MenuShadow_choiceCommit(const struct fm_menu_shadow_choice *choice, unsigned int value)
{
    return value < choice->count && choice->apply(choice->context, value);
}
