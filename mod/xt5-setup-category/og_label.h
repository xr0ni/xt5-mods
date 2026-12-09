#ifndef FM_OG_LABEL_H
#define FM_OG_LABEL_H

#include <stdint.h>

/* OPEN GATE 3:2 label: part of OPEN GATE 4K, not a setting of its own.
 *
 * The MOVIE shooting screen says "[4K]3:2" instead of "4K", and the top-left "CROP 1.23x" disappears
 * (port of x70view/FujiMod `open_gate_label=3x2`). It follows fm_og4k_on: turning OPEN GATE 4K on turns
 * the label on, turning it off restores the stock plate and the crop text.
 *
 * Two halves, four words:
 *   - 2 crop BLs (section 6): the LCD and EVF shooting panels ask 0x4ebb834 for a crop index and only
 *     draw "CROP" + "1.23x" when it is nonzero. We answer 0 for the 4K HQ index, so the panel takes its
 *     own no-crop path.
 *   - 2 icon-table words (main image): the GVFF pointer of ICO_4K_HQ_OL and of the Q menu's 4K HQ 16:9
 *     tile are pointed at icons we compose in RAM out of stock icon contours (the plate plus the "3" and
 *     "2" of the "23.98" frame-rate icon). No pixels are authored by us; the stock renderer draws them.
 *
 * All four words are verified against their stock values before any write, exactly like og_words.c;
 * nothing is written if one differs. */

/* 1 = the label is in force (a mirror of fm_og4k_on, for diagnostics). */
extern volatile uint32_t fm_og_label_on;
/* words currently holding their patched value (0..4). */
extern volatile uint32_t fm_og_label_applied;
/* times the table was (re)applied after being reverted. */
extern volatile uint32_t fm_og_label_reinstalls;
/* non-zero = a word held neither its stock nor its patched value, so nothing was written. */
extern volatile uint32_t fm_og_label_fault_site, fm_og_label_fault_word;
/* diagnostics: crop-index calls, times the CROP text was suppressed, the two built icon sizes. */
extern volatile uint32_t fm_og_label_calls, fm_og_label_hidden, fm_og_label_icon_bytes[3];

/* Turn the label on or off. Returns 1 if the words now hold the requested state, 0 on a stock mismatch
 * (nothing is written) or if the mapper refused a page. Called with OPEN GATE 4K's own state. */
int fm_og_label_set(int on);

/* Reconcile the four words with fm_og4k_on: applied while OPEN GATE 4K is on, stock while it is off.
 * Cheap when they are already right; does nothing when open gate is off. Call alongside fm_og4k_poll(). */
void fm_og_label_poll(void);

#endif
