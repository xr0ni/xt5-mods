#ifndef FM_XT5_XPAN_H
#define FM_XT5_XPAN_H

#include <stdint.h>
#include <stdbool.h>

/* ASPECT RATIO (xpan.c) and SURROUND VIEW (framing.c): the COMPOSE rows' item indexes (items.c; after
 * FRAMING GUIDELINE, before the RECIPE picker). ASPECT RATIO values: 0 OFF, 1 17:6, 2 65:24 XPAN, 3 2.39:1, 4 2.35:1,
 * 5 1.85:1, 6 7:6, 7 CUSTOM (fm_aspect_custom). SURROUND VIEW values: 0 LINE, 1 50%, 2 BLACK. */
enum { FM_ITEM_ASPECT = 8, FM_ITEM_SURROUND = 9, FM_ITEM_DESQUEEZE = 10, FM_ASPECT_CUSTOM = 7, FM_ASPECT_VALUES = 8 };
/* CUSTOM ratio, width : height in hundredths (2.39:1 = {239, 100}), each 1..9999. Kept in FUJIMOD\RATIO.TXT
 * as text ("2.39:1"), loaded with the settings (menu.c). */
extern volatile uint16_t fm_aspect_custom[2];
/* "W:H" (each up to 2 decimals, 0.01..99.99) -> hundredths; 1 if valid. Spaces, CR/LF and a trailing note ignored. */
int fm_ratio_parse(const char *s, unsigned n, uint16_t out[2]);
/* Hundredths -> "2.39:1" (trailing zeros dropped); returns the length (at most 11), NUL-terminated. */
unsigned fm_ratio_format(char *out, unsigned w, unsigned h);
enum { FM_SURROUND_LINE, FM_SURROUND_HALF, FM_SURROUND_BLACK, FM_SURROUND_VALUES };
/* DESQUEEZE (desqueeze.c): correct an anamorphic shot by compressing the JPEG height. value 0 OFF,
 * else ratio*100 by row: 1 1.25x, 2 1.33x, 3 1.5x, 4 1.6x, 5 1.8x, 6 2.0x (desqueeze.c fm_desqueeze_ratio). */
enum { FM_DESQUEEZE_VALUES = 7 };

/* The part of a w x h frame that ASPECT RATIO `value` keeps: [left, left + width) x [top, top + height).
 * Full planes (h >= 1000): rows a multiple of 8, a 7:6 left edge a multiple of 64 px. Smaller (thumbnail
 * or preview picture): even values. OFF or the frame's own shape keeps everything. */
struct fm_aspect_rect { unsigned left, top, width, height; };
struct fm_aspect_rect fm_aspect_rect(unsigned value, unsigned width, unsigned height);

/* DIGITAL CROP (xpan.c): 0 OFF, 1 1.25x, 2 1.4x, 3 1.6x, 4 2.0x; FM_ITEM_DCROP in leaks.h. */
enum { FM_DCROP_VALUES = 5 };
unsigned fm_dcrop_factor(unsigned value);

/* The picture a shot keeps of a w x h frame: DIGITAL CROP's centered 3:2 window, then ASPECT RATIO. */
struct fm_aspect_rect fm_picture_rect(unsigned aspect, unsigned dcrop, unsigned width, unsigned height);

/* One shot's geometry on a stock 3:2 plane, from the current settings. picture = what was framed;
 * window = what the encoder saves (picture, or MATTE's canvas inside it); photo = where MATTE scales the
 * picture inside the window. Returns false when every setting is OFF or out of range. */
struct fm_shot_geometry {
    struct fm_aspect_rect picture, window, photo;
    unsigned aspect, dcrop, matte;
};
bool fm_shot_geometry(unsigned width, unsigned height, struct fm_shot_geometry *out);

/* fm_xpan_picture_plane: the picture rectangle (TONE runs there, before MATTE). */
const void *fm_xpan_picture_plane(const void *plane);
/* A stock 3:2 L/M/S main plane the crop may use (also MATTE's gate). */
bool fm_xpan_plane_ok(const void *plane);
extern volatile uint32_t fm_xpan_focal_patched, fm_xpan_comments;

/* RAW crop sidecars (sidecar.c): the shot's name and picture, noted by the Exif hook; written at MENU open. */
void fm_sidecar_note(const void *shot, unsigned width, unsigned height, struct fm_aspect_rect picture);
void fm_sidecar_name_pending(void);
void fm_sidecars_flush(void);
bool fm_sidecars_idle(void);
unsigned fm_sidecar_queue_length(void);
const char *fm_sidecar_queue_name(unsigned i);
extern volatile uint32_t fm_sidecar_counts[5];
extern char fm_sidecar_last[64];

/* Recipe UserComment (recipe_exif.c): the loaded recipe's text, or empty. */
void fm_recipe_exif_set(const char *json, unsigned length);
const char *fm_recipe_exif_text(unsigned *length);

/* Hook A (still_probe.c): before stock encodes one JPEG component. Returns the plane descriptor to
 * pass to stock: a cropped private copy for the primary of a stock 3:2 L/M/S still, else `plane`.
 * For the 160x120 thumbnail and 640x480 preview of such a shot it blacks the parts outside the crop.
 * fm_xpan_after() ends the primary's crop (the lookup hook passes the stock size only in between). */
const void *fm_xpan_before(const void *shot, uint32_t component, uint32_t index, const void *plane);
void fm_xpan_after(void);
/* Hook B: the plane FILM BORDERS and DATE STAMP draw on: the crop rectangle (a descriptor copy) for a
 * shot the primary crop will take, else `plane`. */
const void *fm_xpan_band_plane(const void *plane);

/* Diagnostics (menu.c DIAG.TXT): crops done, lookups given the stock size, letterboxes painted, the last
 * refusal reason, and the last crop {stock width, stock height, left, top, width, height}. */
extern volatile uint32_t fm_xpan_crops, fm_xpan_lookups, fm_xpan_letterboxes, fm_xpan_refused;
extern volatile uint32_t fm_xpan_dsq;       /* DESQUEEZE: primary planes resampled */
extern volatile uint32_t fm_xpan_last[6];
/* Exif PixelX/YDimension patches done; last {result (1 patched, 2 no Exif, 3 bad TIFF, 4 no PixelX/Y,
 * 5 PixelX/Y not the stock size, 6 bad buffer), buffer address, PixelX, PixelY as found}. */
extern volatile uint32_t fm_xpan_exif_patched, fm_xpan_exif[4];

#endif
