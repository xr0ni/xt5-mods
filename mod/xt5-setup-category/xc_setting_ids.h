/* Stock setting ids (and stock screen ids) that xcape.c names in code, as opposed to the generated catalog rows.
 * The values below are the X-T5 4.31 ids (UI_SETP_* names in the comments); a target whose ids differ sets every
 * one of them in its fm_target.h (firmware/xe5-112/fm_target.h). Setting ids differ between bodies even where the
 * UI_SETP_* name and the value keys match (e.g. X-E5 1742 is UI_SETP_WB_KELVIN_SET, X-T5 1742 is STILLCOLOR), so
 * no id here may fall back to the X-T5 value on another target. */
#ifndef FM_XC_SETTING_IDS_H
#define FM_XC_SETTING_IDS_H
#include "fm_target.h"

#ifndef FM_XC_SET_FILM_SIM
#define FM_XC_SET_FILM_SIM          1699   /* UI_SETP_FILM_SIM */
#define FM_XC_SET_WB                1485   /* UI_SETP_WB (key 6 = KELVIN) */
#define FM_XC_SET_DRANGE            1728   /* UI_SETP_DRANGE */
#define FM_XC_SET_WIDEDRANGE        1739   /* UI_SETP_WIDEDRANGE (DR priority) */
#define FM_XC_SET_FOCUS             1848   /* UI_SETP_FOCUS (AF mode) */
#define FM_XC_SET_EYE_AF            1533   /* UI_SETP_EYE_AF */
#define FM_XC_SET_FOCUS_AREA        1865   /* UI_SETP_FOCUS_MENUAL */
#define FM_XC_SET_PIXELSHIFT        2252   /* UI_SETP_PIXELSHIFT */
#define FM_XC_SET_HIGHLIGHT         1750   /* UI_SETP_HIGHLIGHT */
#define FM_XC_SET_SHADOW            1753   /* UI_SETP_SHADOW */
#define FM_XC_SET_STILLCOLOR        1742   /* UI_SETP_STILLCOLOR */
#define FM_XC_SET_SHARPNESS         1745   /* UI_SETP_SHARPNESS */
#define FM_XC_SET_NR                1501   /* UI_SETP_NR */
#define FM_XC_SET_LCD_BRIGHTNESS    302    /* UI_SETP_LCD_BRIGHTNESS */
#define FM_XC_SET_LCD_CHROMA        313    /* UI_SETP_LCD_CHROMA */
#define FM_XC_SET_EVF_CHROMA        314    /* UI_SETP_EVF_CHROMA */
#define FM_XC_SET_SHADOWING         269    /* UI_SETP_SHADOWING (color chrome effect) */
#define FM_XC_SET_BLUE_EFFECT       270    /* UI_SETP_BLUE_EFFECT */
#define FM_XC_SET_SMOOTH_SKIN       271    /* UI_SETP_SMOOTH_SKIN */
#define FM_XC_SET_MOVIE_COMPRESS    2188   /* UI_SETP_MOVIE_RECORED_COMPRESS (X-T5 catalog: BIT RATE) */
#define FM_XC_SET_WB_KELVIN         1488   /* UI_SETP_WB_KELVIN (full kelvin integer) */
#define FM_XC_SET_WB_KELVIN_10000   1493   /* UI_SETP_WB_KELVIN_10000_PLACE */
#define FM_XC_SET_WB_KELVIN_1000    1495   /* UI_SETP_WB_KELVIN_1000_PLACE */
#define FM_XC_SET_WB_KELVIN_100     1497   /* UI_SETP_WB_KELVIN_100_PLACE */
#define FM_XC_SET_WB_KELVIN_10      1499   /* UI_SETP_WB_KELVIN_10_PLACE */
#define FM_XC_SET_WB_TUNING_R       1758   /* UI_SETP_WB_TUNING_R */
#define FM_XC_SET_WB_TUNING_B       1803   /* UI_SETP_WB_TUNING_B */
#define FM_XC_SET_BLACK_TONE        1722   /* UI_SETP_BLACK_TONE (mono color x) */
#define FM_XC_SET_BLACK_TONE_RG     1725   /* UI_SETP_BLACK_TONE_RG (mono color y) */
#define FM_XC_SET_LCD_WHITE_TUNE    318    /* UI_SETP_LCD_WHITE_TUNE */
#define FM_XC_SET_EVF_WHITE_TUNE    317    /* UI_SETP_EVF_WHITE_TUNE */
#define FM_XC_SET_LCD_WHITE_TUNE_B  322    /* UI_SETP_LCD_WHITE_TUNE_B */
#define FM_XC_SET_LCD_WHITE_TUNE_R  323    /* UI_SETP_LCD_WHITE_TUNE_R */
#define FM_XC_SET_EVF_WHITE_TUNE_B  320    /* UI_SETP_EVF_WHITE_TUNE_B */
#define FM_XC_SET_EVF_WHITE_TUNE_R  321    /* UI_SETP_EVF_WHITE_TUNE_R */
#define FM_XC_SET_AFC_SET           1868   /* UI_SETP_AFC_SET */
#define FM_XC_SET_CUSTOM_SET_CALL   222    /* UI_SETP_CUSTOM_SET_CALL (active C bank) */
#define FM_XC_SET_FORMAT            325    /* UI_SETP_FORMAT */
#define FM_XC_SET_DUST_REDUCTION    1104   /* UI_SETP_DUST_REDUCTION_PON (sensor clean) */
#define FM_XC_SET_PIXELMAPPING      272    /* UI_SETP_PIXELMAPPING */
#endif

#ifndef FM_XC_WB_KELVIN_KEY
#define FM_XC_WB_KELVIN_KEY         6      /* FM_XC_SET_WB value key of KELVIN */
#endif

/* Stock confirm screens opened through FM_UI_SET_OSD_SCREEN (X-T5 ids). 0 = not known on this target: the row
 * does nothing (the catalog should not carry it). */
#ifndef FM_XC_SCREEN_FORMAT
#define FM_XC_SCREEN_FORMAT         0x42d
#define FM_XC_SCREEN_DUST_REDUCTION 0x45c
#define FM_XC_SCREEN_PIXELMAPPING   0x147
#endif

#endif
