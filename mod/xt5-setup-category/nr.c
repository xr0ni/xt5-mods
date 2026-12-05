/* HIGH ISO NR BELOW -4 (docs/research-nr-jpeg-quality.md). The engine's group-1 NR reader
 * (still_nr_group1 0x2e689f0) reads its gain from cfgdata key keys[row * 9 + nr] (table 0x3370690)
 * through cfg_read 0x149519c; for the normal row those keys are 0x9621..0x9629 for stock HIGH ISO NR
 * -4..+4 (factory gains 16 28 40 52 64 72 80 88 96). The gain scales the stage's curve (slope * gain /
 * 64); 0 makes it flat. We replace whichever of these the engine reads with our absolute gain, so the
 * reduction applies at ANY stock HIGH ISO NR setting (not only -4): the user no longer has to set the
 * stock slider to -4 first. The other NR stages (group 2 etc.) still follow the stock slider.
 *   OFF: stock.  -5: 8.  -6: 4.  -7: 0 (group 1 off; group 2 and the rest still run). */
#include <stdint.h>
#include "x70mod.h"
#include "leaks.h"

uint32_t fm_item_value(unsigned item);
extern int still_nr_group1(void *context);
extern uint64_t cfg_read(uint64_t key);

enum { KEY_NR_NORMAL_FIRST = 0x9621, KEY_NR_NORMAL_LAST = 0x9629 };   /* stock -4..+4, normal row */

uint64_t fm_nr_cfg_read(uint64_t key)
{
    static const uint8_t gain[] = {16, 8, 4, 0};      /* OFF (stock factory value, unused), -5, -6, -7 */
    unsigned level = fm_item_value(FM_ITEM_NR);
    if ((uint32_t)key >= KEY_NR_NORMAL_FIRST && (uint32_t)key <= KEY_NR_NORMAL_LAST && level && level < sizeof gain)
        return gain[level];
    return cfg_read(key);
}
X70_HOOK_CALL(still_nr_group1, cfg_read, 13, fm_nr_cfg_read);
