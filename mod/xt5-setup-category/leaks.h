#ifndef FM_XT5_LEAKS_H
#define FM_XT5_LEAKS_H

#include <stdbool.h>

/* MOD MENU items, grouped by sub-category (items.c / fm_categories):
 *   FILM LOOK: LIGHT LEAKS, HALATION, FILM BORDERS, DATE STAMP
 *   IMAGE:     HIGH ISO NR BELOW -4, JPEG MAX
 *   COMPOSE:   FRAMING GUIDELINE */
enum { FM_ITEM_LEAKS, FM_ITEM_HALO, FM_ITEM_BORDERS, FM_ITEM_STAMP, FM_ITEM_GRAIN, FM_ITEM_NR, FM_ITEM_JPEG, FM_ITEM_FRAMING };
/* x70 ports appended after our existing items (ASPECT=8/SURROUND=9/DESQUEEZE=10 in xpan.h, RECIPE picker=11):
 * FRAME: MATTE; TONE: VIGNETTE, HIGHLIGHT ROLLOFF, SPLIT TONING; IMAGE: DIGITAL CROP (xpan.h). */
enum { FM_ITEM_MATTE = 12, FM_ITEM_VIGNETTE = 13, FM_ITEM_ROLLOFF = 14, FM_ITEM_SPLIT = 15, FM_ITEM_DCROP = 16 };
/* LUT: a 3D colour look-up table from FUJIMOD\LUTS (lut.c), item 17 (TONE page in Xcape). */
enum { FM_ITEM_LUT = 17 };
/* LUT FILM: a LUT in the camera's own colour pipeline on NOSTALGIC NEG's slot (lutfilm.c), item 18 (TONE). */
enum { FM_ITEM_LUTFILM = 18 };
/* Input task, ~10 times a second (xcape.c): follows the LUT FILM row, keeps its words after the reload. */
void fm_lutfilm_poll(void);
/* OPEN GATE (og_words.c): 4K HQ and 6.2K, both 3:2. One item (19, IMAGE tab): the capture patch is shared. */
enum { FM_ITEM_OG4K = 19 };

/* TONE: VIGNETTE, HIGHLIGHT ROLLOFF, SPLIT TONING on the picture rectangle (tone.c). */
void fm_tone_apply(const void *descriptor);
/* Single-pass GRAIN+TONE (tone.c): read each frame row once, grain it, tone the picture rect, write once.
 * 1 if it ran (both active, clean geometry); 0 if the caller should fall back to the separate passes. */
int fm_grain_tone_merged(const void *frame_desc, const void *picture_desc);
/* MATTE: the picture scaled inside an even border, on the main plane (matte.c). */
void fm_matte_apply(const void *plane);

/* LIGHT LEAKS on one still's developed main plane (leaks.c); `descriptor` as at the preview-resize
 * hook: +8 address, +0x20 pitch, +0x24 width bytes, +0x28 height. */
void fm_leaks_apply(const void *descriptor);

/* HALATION: a glow from clipped highlights, after LIGHT LEAKS and before FILM BORDERS (halo.c). */
void fm_halation_apply(const void *descriptor);

/* FILM BORDERS, after HALATION and before DATE STAMP (borders.c); the latest border's thickness. */
void fm_borders_apply(const void *descriptor);
void fm_borders_insets(unsigned *left, unsigned *right, unsigned *bottom);

/* DATE STAMP on the same plane, drawn last (datestamp.c). */
void fm_stamp_apply(const void *descriptor);

/* GRAIN: our own film grain (luma noise) over the whole frame, after HALATION/LEAKS (grain.c). */
void fm_grain_apply(const void *descriptor);

/* LUT: grade the main plane through FUJIMOD\LUTS\LUT<n>.BIN, first of the hook-B effects (lut.c). */
void fm_lut_apply(const void *descriptor);
/* Load LUT<slot>.BIN now (menu.c, when the row is set); slot 0 drops the table. */
void fm_lut_select(unsigned slot);

/* JPEG MAX: FINE at the best quality scale, before the shot's encode (jpeg.c). */
void fm_jpeg_apply(void);

#endif
