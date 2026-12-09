#ifndef FM_OG_WORDS_H
#define FM_OG_WORDS_H

#include <stdint.h>

/* OPEN GATE 4K: 3:2 video from an enlarged sensor readout (port of x70view/FujiMod's open_gate).
 *
 * The X-T5's 4K HQ mode captures 16:9. This patches the CAPTURE side — sensor readout window heights,
 * the sensor register script's vertical window, frame timing, ISP half-resolution geometry — and shrinks
 * the encode canvas to 3264x2160 (~3:2), so the taller readout is downscaled into a 3:2 frame instead of
 * being letterboxed. 37 words plus one display-rect hook; see og_words.c for the full list.
 *
 * 36 of the 37 words are in section 5, which the firmware reloads from internal flash 21.5-25 s after
 * power-on. fm_og4k_poll() re-applies them, so callers must keep calling it (menu lookup + input hook). */

/* 1 = open gate is on; the 6.2K container cell and the 6.2K label are part of it. */
extern volatile uint32_t fm_og4k_on;
/* The same state, under the name the live-view hook and the label read: there is one switch, so this
 * always mirrors fm_og4k_on. */
extern volatile uint32_t fm_og6k_on;
/* words currently holding their patched value (0..37). */
extern volatile uint32_t fm_og4k_applied;
/* times the table was (re)applied after being reverted. */
extern volatile uint32_t fm_og4k_reinstalls;
/* non-zero = a word held neither its stock nor its patched value, so nothing was written. */
extern volatile uint32_t fm_og4k_fault_site, fm_og4k_fault_word;
/* live-view override counters (display-rect hook). */
extern volatile uint32_t fm_og4k_lv_calls, fm_og4k_lv_overrides;

/* Turn the patch on or off. Returns 1 if the words now hold the requested state, 0 on a stock mismatch
 * (nothing is written in that case) or if the mapper refused a page. */
int fm_og4k_set(int on);

/* Re-apply after a section-5 reload. Cheap when the words are already right (37 reads); does nothing
 * when open gate is off. Call from any path that runs often (menu lookup, input hook). */
void fm_og4k_poll(void);

#endif
