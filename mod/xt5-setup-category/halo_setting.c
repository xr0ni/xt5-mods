/* Vendored unchanged from FujiMod decomp/mods/lib/halation (x70view), built with the mod flags. */
#include "x70_halation_setting.h"

/* Artistic values tuned on the selectivity card and Taylor's kitchen frame
 * (research/film-simulation/halation-setting.md), not film measurements. */
static const unsigned short gains[X70_HALO_COLORS][X70_HALO_STRENGTHS] = {
    {0, 58, 96, 160, 256},      /* WARM */
    {0, 29, 48, 80, 128},       /* NEUTRAL */
    {0, 58, 96, 160, 256},  /* RED: same light as WARM, a redder tint */
};

/* Glow size (config.spread, Q8): LARGE is the original glow, about 300 px of reach at 4896; REALISTIC
 * about a third of it. */
static const unsigned short spreads[X70_HALO_SIZES] = {80, 144, 256};

int x70_halo_setting_config(unsigned int strength, unsigned int color, unsigned int size, unsigned int width,
    struct x70_halo_config *output)
{
    unsigned int reduction = 4;
    if (!output || ((__UINTPTR_TYPE__)output & 3) || strength >= X70_HALO_STRENGTHS ||
        color >= X70_HALO_COLORS || size >= X70_HALO_SIZES || !width || (width & 1) || width > 8192)
        return -22;
    while (reduction < 64 && width > X70_HALO_MASK_COLUMNS * reduction)
        reduction <<= 1;
    output->threshold = 244;
    output->pool = 90;              /* excess^0.35: small cores count nearly as much as large */
    output->ring = 8;               /* darkest area within 8 cells (about 128 px at 4896) */
    output->surround_dark = 30;     /* linear luma 0.12 */
    output->surround_bright = 110;  /* 0.43 */
    output->core_radius = 1;
    output->halo_radius = 5;
    output->red_radius = 7;
    output->core_weight = 150;
    output->halo_weight = 110;
    output->red_weight = 150;
    output->gain = gains[color][strength];
    output->floor = 131;            /* 0.002 linear */
    output->tint = color == X70_HALO_NEUTRAL ? X70_HALO_TINT_NEUTRAL :
        color == X70_HALO_RED ? X70_HALO_TINT_RED : X70_HALO_TINT_WARM;
    output->reduction = reduction;
    output->dark_radius = 3;        /* areas of 7 x 7 cells (about 112 px) */
    output->scale = 0;              /* whole radii; a zoomed caller sets its spread scale */
    output->spread = spreads[size];
    return 0;
}
