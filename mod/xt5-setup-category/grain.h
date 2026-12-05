#ifndef FM_GRAIN_H
#define FM_GRAIN_H
#include <stdint.h>

/* GRAIN, factored so the single-pass merge (tone.c fm_grain_tone_merged) reuses the exact same per-row
 * math as the standalone fm_grain_apply. fm_grain_begin computes the frame-wide config once (roughness,
 * cell size, seed); fm_grain_row applies it to one developed row (packed Y0 Y1 Cb Cr, luma = bytes 0,1). */
struct fm_grain_cfg { int active; unsigned shift, large, seed; };
void fm_grain_begin(struct fm_grain_cfg *c);
void fm_grain_row(unsigned char *p, uint32_t bytes, unsigned y, const struct fm_grain_cfg *c);

/* Test hook: non-zero pins the grain seed (emulator equality group) so merged vs sequential compare over
 * the same noise. Zero on camera -> the per-shot timer seed (unchanged behaviour). */
extern volatile uint32_t fm_grain_seed_override;
#endif
