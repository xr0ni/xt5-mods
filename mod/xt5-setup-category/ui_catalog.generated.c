#include "xcape.h"

static const struct xc_row rows_mods_0[] = {
  { "LIGHT LEAKS", 1, 7, 3586, 0 },
  { "HALATION", 1, 7, 3587, 0 },
  { "FILM BORDERS", 1, 6, 3588, 0 },
  { "DATE STAMP", 1, 7, 3589, 0 },
  { "GRAIN", 1, 5, 3590, 0 },
};
static const struct xc_row rows_mods_1[] = {
  { "VIGNETTE", 1, 4, 3599, 0 },
  { "HL ROLLOFF", 1, 3, 3600, 0 },
  { "SPLIT TONING", 1, 9, 3601, 0 },
};
static const struct xc_row rows_mods_2[] = {
  { "FRAMING", 1, 7, 3593, 0 },
  { "ASPECT RATIO", 1, 7, 3594, 0 },
  { "SURROUND VIEW", 1, 3, 3595, 0 },
  { "DIGITAL CROP", 1, 5, 3602, 0 },
  { "MATTE", 1, 7, 3598, 0 },
  { "DESQUEEZE", 1, 7, 3596, 0 },
};
static const struct xc_row rows_mods_3[] = {
  { "HIGH ISO NR BELOW -4", 1, 4, 3591, 0 },
  { "JPEG ULTRAFINE", 1, 2, 3592, 0 },
};
static const struct xc_page pages_mods[] = {
  { "FILM LOOK", rows_mods_0, 5, 0 },
  { "TONE", rows_mods_1, 3, 0 },
  { "COMPOSE", rows_mods_2, 6, 0 },
  { "IMAGE", rows_mods_3, 2, 0 },
};

static const struct xc_row rows_my_0[] = {
  { "C1", 4, 0, 0, 0 },
  { "C2", 4, 0, 0, 0 },
  { "C3", 4, 0, 0, 0 },
  { "C4", 4, 0, 0, 0 },
  { "C5", 4, 0, 0, 0 },
  { "C6", 4, 0, 0, 0 },
  { "C7", 4, 0, 0, 0 },
};
static const struct xc_page pages_my[] = {
  { "RECIPES", rows_my_0, 7, 0 },
};

static const struct xc_row rows_rec_0[] = {
  { "MOVIE MODE", 1, 7, 1558, 0 },
  { "FRAME RATE", 1, 6, 1570, 0 },
  { "HIGH SPEED REC", 0, 0, 1560, 0 },
};
static const struct xc_row rows_rec_1[] = {
  { "FILE FORMAT", 1, 4, 2184, 0 },
  { "BIT RATE", 6, 7, 2188, 0 },
  { "REC FRAME IND.", 0, 0, 3547, 0 },
};
static const struct xc_page pages_rec[] = {
  { "MOVIE MODE", rows_rec_0, 3, 0 },
  { "REC SETTING", rows_rec_1, 3, 0 },
};

static const struct xc_row rows_expose_0[] = {
  { "BKT SELECT", 1, 6, 2062, 0 },
  { "AE BKT", 7, 8, 1914, 1915 },
  { "ISO BKT", 7, 3, 2235, 0 },
  { "WB BKT", 7, 3, 2237, 0 },
  { "FOCUS BKT", 0, 0, 1920, 0 },
  { "HDR", 1, 5, 2247, 0 },
};
static const struct xc_row rows_expose_1[] = {
  { "SPORTS FINDER", 0, 0, 1930, 0 },
  { "PRE-SHOT ES", 0, 0, 1931, 0 },
  { "METERING", 1, 4, 1551, 0 },
  { "ISO AUTO", 1, 3, 1940, 0 },
  { "CROP / ZOOM", 1, 3, 31, 0 },
  { "MULTI EXPOSURE", 0, 0, 1935, 0 },
  { "PIXEL SHIFT", 1, 6, 2252, 0 },
};
static const struct xc_row rows_expose_2[] = {
  { "INTERVAL TIMER", 1, 25, 1513, 0 },
  { "INTERVAL SMOOTH", 0, 0, 1510, 0 },
  { "HF FLICKER", 0, 0, 2166, 0 },
};
static const struct xc_page pages_expose[] = {
  { "BRACKETING", rows_expose_0, 6, 0 },
  { "DRIVE / ISO", rows_expose_1, 7, 0 },
  { "INTERVAL", rows_expose_2, 3, 0 },
};

static const struct xc_row rows_look_0[] = {
  { "IMAGE SIZE", 1, 20, 1663, 0 },
  { "IMAGE QUALITY", 1, 5, 1669, 0 },
  { "RAW COMPRESS", 1, 3, 2170, 0 },
  { "JPEG / HEIF", 1, 0, 2172, 0 },
  { "COLOR SPACE", 1, 0, 264, 0 },
  { "CUSTOM SETTING", 1, 8, 222, 0 },
};
static const struct xc_row rows_look_1[] = {
  { "FILM SIMULATION", 1, 14, 1699, 0 },
  { "GRAIN EFFECT", 1, 3, 266, 0 },
  { "COLOR CHROME FX", 6, 3, 269, 0 },
  { "COLOR FX BLUE", 6, 3, 270, 0 },
  { "SMOOTH SKIN", 6, 3, 271, 0 },
};
static const struct xc_row rows_look_2[] = {
  { "WHITE BALANCE", 1, 14, 1485, 0 },
  { "WB SHIFT", 5, 0, 1758, 0 },
  { "COLOR TEMP", 5, 0, 1488, 0 },
};
static const struct xc_row rows_look_3[] = {
  { "DYNAMIC RANGE", 6, 4, 1728, 0 },
  { "DR PRIORITY", 6, 4, 1739, 0 },
  { "HIGHLIGHT TONE", 6, 13, 1750, 0 },
  { "SHADOW TONE", 6, 13, 1753, 0 },
  { "COLOR", 6, 9, 1742, 0 },
  { "SHARPNESS", 6, 9, 1745, 0 },
};
static const struct xc_row rows_look_4[] = {
  { "HIGH ISO NR", 6, 9, 1501, 0 },
  { "LONG EXP. NR", 0, 0, 221, 0 },
  { "LENS MOD OPT.", 0, 0, 1523, 0 },
};
static const struct xc_row rows_look_5[] = {
  { "SELF-TIMER", 1, 3, 1932, 0 },
  { "S-TIMER MEMORY", 0, 0, 1933, 0 },
};
static const struct xc_row rows_look_6[] = {
  { "RED EYE REMOVAL", 0, 0, 2755, 0 },
  { "TTL-LOCK", 0, 0, 1939, 0 },
  { "FLASH FUNCTION", 1, 4, 2734, 0 },
  { "LED LIGHT", 1, 4, 2790, 0 },
  { "CH SETTING", 1, 4, 2788, 0 },
};
static const struct xc_page pages_look[] = {
  { "IMAGE QUALITY", rows_look_0, 6, 0 },
  { "FILM SIM", rows_look_1, 5, 0 },
  { "WB", rows_look_2, 3, 0 },
  { "COLOR / TONE", rows_look_3, 6, 0 },
  { "NR / DETAIL", rows_look_4, 3, 0 },
  { "SELF-TIMER", rows_look_5, 2, 0 },
  { "FLASH", rows_look_6, 5, 0 },
};

static const struct xc_row rows_focus_0[] = {
  { "AF MODE", 1, 4, 1848, 0 },
  { "AF-S PRIORITY", 0, 0, 2080, 0 },
  { "AF-C PRIORITY", 0, 0, 2081, 0 },
  { "AF RANGE LIMIT", 0, 0, 2067, 0 },
};
static const struct xc_row rows_focus_1[] = {
  { "FACE/EYE AF", 1, 4, 1533, 0 },
  { "SUBJECT DETECT", 1, 6, 1539, 0 },
  { "PRE-AF", 0, 0, 489, 0 },
  { "AF+MF", 0, 0, 2083, 0 },
  { "AF ILLUMINATOR", 0, 0, 205, 0 },
  { "INSTANT AF", 0, 0, 2082, 0 },
};
static const struct xc_row rows_focus_2[] = {
  { "MF ASSIST", 1, 8, 2018, 0 },
  { "FOCUS CHECK", 0, 0, 216, 0 },
  { "SPOT AE / AF", 0, 0, 1554, 0 },
};
static const struct xc_page pages_focus[] = {
  { "AF MODE", rows_focus_0, 4, 0 },
  { "FACE / AF", rows_focus_1, 6, 0 },
  { "MF ASSIST", rows_focus_2, 3, 0 },
};

static const struct xc_row rows_monitor_0[] = {
  { "COLOR", 6, 0, 313, 314 },
  { "BRIGHTNESS", 6, 0, 302, 0 },
  { "IMAGE DISP", 1, 4, 11, 0 },
  { "AUTO ROTATE", 0, 0, 1202, 0 },
  { "EVF/LCD BOOST", 1, 0, 1429, 0 },
};
static const struct xc_row rows_monitor_1[] = {
  { "PREVIEW EXP/WB", 1, 3, 297, 0 },
  { "NATURAL LV", 0, 0, 300, 0 },
  { "ELEC LEVEL", 1, 3, 1110, 0 },
  { "FRAMING GRID", 1, 3, 1112, 0 },
  { "AUTO ROTATE PB", 0, 0, 296, 0 },
  { "DUAL DISPLAY", 0, 0, 1200, 0 },
  { "APERTURE UNIT", 0, 0, 1199, 0 },
};
static const struct xc_page pages_monitor[] = {
  { "EVF / LCD", rows_monitor_0, 5, 2 },
  { "DISPLAY SET", rows_monitor_1, 7, 0 },
};

static const struct xc_row rows_setup_0[] = {
  { "FORMAT", 0, 0, 325, 0 },
  { "SENSOR CLEAN", 0, 0, 1104, 0 },
};
static const struct xc_row rows_setup_1[] = {
  { "AUTO POWER OFF", 1, 6, 328, 0 },
  { "PERFORMANCE", 1, 3, 1426, 0 },
  { "AUTO OFF TEMP", 0, 0, 331, 0 },
  { "SHOOT NO LENS", 0, 0, 487, 0 },
  { "SHOOT NO CARD", 0, 0, 488, 0 },
};
static const struct xc_row rows_setup_2[] = {
  { "FRAME NO.", 0, 0, 13, 0 },
  { "SELECT FOLDER", 0, 0, 1911, 0 },
  { "CARD SLOT", 1, 0, 273, 0 },
  { "GEOTAGGING", 0, 0, 368, 0 },
};
static const struct xc_row rows_setup_3[] = {
  { "AE/AF LOCK", 0, 0, 212, 0 },
  { "AWB LOCK", 0, 0, 213, 0 },
  { "SELECTOR BTN", 0, 0, 1315, 0 },
  { "LOCK", 1, 3, 1206, 0 },
  { "PLAY FN1 BTN", 1, 3, 3000, 0 },
};
static const struct xc_row rows_setup_4[] = {
  { "SHUTTER AF-S", 0, 0, 482, 0 },
  { "SHUTTER AF-C", 0, 0, 483, 0 },
  { "SHUTTER AE-S", 0, 0, 485, 0 },
  { "SHUTTER AE-C", 0, 0, 486, 0 },
};
static const struct xc_row rows_setup_5[] = {
  { "CMD DIAL FRONT", 0, 0, 1311, 0 },
  { "CMD DIAL REAR", 0, 0, 1312, 0 },
  { "SS OPERATION", 0, 0, 1301, 0 },
  { "APERTURE RING", 0, 0, 2044, 0 },
  { "APERTURE SET", 1, 3, 2039, 0 },
  { "FOCUS RING", 0, 0, 1172, 0 },
};
static const struct xc_row rows_setup_6[] = {
  { "TOUCH SHOOT", 0, 0, 2047, 0 },
  { "DOUBLE TAP", 0, 0, 2048, 0 },
  { "TOUCH FUNC", 0, 0, 2049, 0 },
  { "TOUCH ZOOM", 0, 0, 2050, 0 },
  { "TOUCH PLAY", 0, 0, 2051, 0 },
  { "TOUCH PAD", 1, 8, 2052, 0 },
};
static const struct xc_row rows_setup_7[] = {
  { "BLUETOOTH", 0, 0, 1060, 0 },
  { "AIRPLANE MODE", 0, 0, 3043, 0 },
  { "CONNECTION", 1, 6, 493, 0 },
  { "PHONE SYNC", 0, 0, 1068, 0 },
};
static const struct xc_page pages_setup[] = {
  { "SET-UP", rows_setup_0, 2, 0 },
  { "POWER MGMT", rows_setup_1, 5, 0 },
  { "SAVE DATA", rows_setup_2, 4, 1 },
  { "BTN / LOCK", rows_setup_3, 5, 1 },
  { "SHUTTER AF", rows_setup_4, 4, 1 },
  { "DIAL / RING", rows_setup_5, 6, 1 },
  { "TOUCH", rows_setup_6, 6, 1 },
  { "CONNECTION", rows_setup_7, 4, 1 },
};

const struct xc_tab xc_tabs[] = {
  { "MODS", pages_mods, 4 },
  { "MY", pages_my, 1 },
  { "REC", pages_rec, 2 },
  { "EXPOSE", pages_expose, 3 },
  { "LOOK", pages_look, 7 },
  { "FOCUS", pages_focus, 3 },
  { "MONITOR", pages_monitor, 2 },
  { "SETUP", pages_setup, 8 },
};
const uint8_t xc_tabs_n = 8;
