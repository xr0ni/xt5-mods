/* Vendored from FujiMod lib/halation/include (x70view). */
#ifndef X70_HALATION_SETTING_H
#define X70_HALATION_SETTING_H
#include "x70_halation.h"

/* HALATION as a user setting: strength OFF / WEAK / MEDIUM / STRONG / ULTRA,
 * color WARM / NEUTRAL / RED and size REALISTIC / MEDIUM / LARGE, resolved to an engine configuration for a raster of
 * the given width. OFF resolves to gain 0 (no light added); a caller may
 * skip processing entirely for OFF. Strength sets only the gain and size only
 * the three spreads (config.spread): REALISTIC is a tight glow, LARGE the
 * original wide one; which lights glow does not change with either. NEUTRAL uses lower gains than WARM: white
 * light reads stronger than red at the same energy. The reduction factor is
 * the smallest power of two from 4 to 64 that brings the width to at most
 * X70_HALO_MASK_COLUMNS cells (16 at 4896 px).
 * Returns 0, or -22 for an unknown strength, color or size, a width that is zero,
 * odd or wider than 8192, or a null or misaligned output. */
enum x70_halo_strength {
    X70_HALO_OFF, X70_HALO_WEAK, X70_HALO_MEDIUM, X70_HALO_STRONG, X70_HALO_ULTRA, X70_HALO_STRENGTHS
};
enum x70_halo_color { X70_HALO_WARM, X70_HALO_NEUTRAL, X70_HALO_RED, X70_HALO_COLORS };
enum x70_halo_size { X70_HALO_SIZE_REALISTIC, X70_HALO_SIZE_MEDIUM, X70_HALO_SIZE_LARGE, X70_HALO_SIZES };

#define X70_HALO_MASK_COLUMNS 360u

int x70_halo_setting_config(unsigned int strength, unsigned int color, unsigned int size, unsigned int width,
    struct x70_halo_config *output);
#endif
