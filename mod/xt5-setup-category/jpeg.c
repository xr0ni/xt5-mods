/* JPEG MAX (docs/research-nr-jpeg-quality.md): FINE encodes at the best quality the tables allow.
 * The lazy-stream code 0x569e4a0 builds two limits tables once (guard byte 0x4d9c7f1): 55 profiles x 3
 * slots x 20 bytes at 0x4d9d688 and 0x4d9e8e8, slot 0 = FINE, +0 the first-attempt quality scale (31 at
 * every still profile; 80 NORMAL). The quantization scaler gives all-ones tables at 16 (nothing below 16
 * is better). ON sets FINE entries still at 31 to 16 before the shot's encode; OFF restores exactly the
 * entries it changed. NORMAL, RAW and stock SUPER FINE (slot 2: the stock trap hangs) are untouched. An
 * encode over its size limit is retried by stock at a coarser scale (up to 10 attempts). */
#include <stdbool.h>
#include <stdint.h>
#include "leaks.h"

uint32_t fm_item_value(unsigned item);

enum { PROFILES = 55, SLOTS = 3, ENTRY = 20, STOCK_FINE = 31, MAX_QUALITY = 16 };
#define GUARD ((const volatile uint8_t *)0x04d9c7f1ul)
static const uintptr_t tables[2] = {0x04d9d688ul, 0x04d9e8e8ul};

static uint64_t changed[2];          /* bit p: profile p's FINE entry set to 16 by us */
uint32_t fm_jpeg_changed;            /* entries currently at MAX_QUALITY by this mod */

void fm_jpeg_apply(void)
{
    if (!*GUARD)
        return;                      /* tables not built yet (they are before an encode) */
    bool on = fm_item_value(FM_ITEM_JPEG) != 0;
    unsigned count = 0;
    for (unsigned t = 0; t < 2; ++t)
        for (unsigned p = 0; p < PROFILES; ++p) {
            volatile uint32_t *quality = (volatile uint32_t *)(tables[t] + (uintptr_t)p * SLOTS * ENTRY);
            uint64_t bit = 1ull << p;
            if (on && *quality == STOCK_FINE) {
                *quality = MAX_QUALITY;
                changed[t] |= bit;
            } else if (!on && (changed[t] & bit)) {
                if (*quality == MAX_QUALITY)
                    *quality = STOCK_FINE;
                changed[t] &= ~bit;
            }
            count += (changed[t] & bit) != 0;
        }
    fm_jpeg_changed = count;
}
