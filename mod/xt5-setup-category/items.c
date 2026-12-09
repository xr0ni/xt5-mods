/* MOD MENU items and sub-categories. Add a row: append an item to its category's contiguous range,
 * raise SETUP_CATEGORY_ITEMS, adjust fm_categories, rebuild the mod and the SD card image. Choices
 * with a stock text id cost no text slot; custom texts share the runtime slots (menu.c). The order of
 * an item's choices is its drawer's value order. Items are grouped by category (fm_categories reads
 * contiguous ranges), so the order here must match the leaks.h FM_ITEM_* enum. */
#include "items.h"
#include "xpan.h"

enum { STOCK_ON = 0xcf, STOCK_OFF = 0xd0 };

/* --- FILM LOOK --- */
/* LIGHT LEAKS and its COLOR in one row: value = (level - 1) * 3 + color + 1 (leaks.c). */
static const struct fm_choice leaks[] = {{.stock = STOCK_OFF}, {.text = u"SUBTLE WARM"}, {.text = u"SUBTLE RED"},
                                         {.text = u"SUBTLE RAINBOW"}, {.text = u"STRONG WARM"}, {.text = u"STRONG RED"},
                                         {.text = u"STRONG RAINBOW"}};
/* HALATION (halo.c): OFF, three warm glows, RED LIGHT/MEDIUM/STRONG (cine.c) and two white mists
 * (FM_MAX_CHOICES is 9: the X-E5 port's MIST LIGHT is left out). */
static const struct fm_choice halation[] = {{.stock = STOCK_OFF}, {.text = u"SUBTLE"}, {.text = u"MEDIUM"},
                                            {.text = u"STRONG"}, {.text = u"RED LIGHT"}, {.text = u"RED MEDIUM"},
                                            {.text = u"RED STRONG"}, {.text = u"MIST"},
                                            {.text = u"MIST STRONG"}};
/* FILM BORDERS (borders.c; FujiMod film-borders' STYLE, OFF first). */
static const struct fm_choice borders[] = {{.stock = STOCK_OFF}, {.text = u"35MM NEGATIVE"}, {.text = u"35MM SLIDE"},
                                           {.text = u"INSTANT"}, {.text = u"THIN BLACK"}, {.text = u"35-TO-120"}};
/* DATE STAMP (datestamp.c): STYLE with the 'YY MM DD or TIME format in one row; value = format * 3 +
 * style + 1, format 0 date, 1 time. The corner stays BOTTOM RIGHT. */
static const struct fm_choice stamp_styles[] = {{.stock = STOCK_OFF}, {.text = u"ORANGE DATE"}, {.text = u"WHITE DATE"},
                                                {.text = u"YELLOW DATE"}, {.text = u"ORANGE TIME"}, {.text = u"WHITE TIME"},
                                                {.text = u"YELLOW TIME"}};
/* GRAIN (grain.c): our own film grain. value = roughness*2 + size + 1 (roughness weak/strong, size small/large). */
static const struct fm_choice grain_opts[] = {{.stock = STOCK_OFF}, {.text = u"WEAK SMALL"}, {.text = u"WEAK LARGE"},
                                              {.text = u"STRONG SMALL"}, {.text = u"STRONG LARGE"}};

/* --- MOVIE --- */
/* OPEN GATE (og_words.c): 3:2 video from an enlarged sensor readout. OFF = stock 16:9. */
static const struct fm_choice og_onoff[] = {{.stock = STOCK_OFF}, {.stock = STOCK_ON}};
/* --- IMAGE --- */
/* HIGH ISO NR BELOW -4 (nr.c): acts while the stock HIGH ISO NR is -4. */
static const struct fm_choice nr_levels[] = {{.stock = STOCK_OFF}, {.text = u"-5"}, {.text = u"-6"}, {.text = u"-7"}};
/* JPEG MAX (jpeg.c): stock OFF/ON texts. */
static const struct fm_choice off_on[] = {{.stock = STOCK_OFF}, {.stock = STOCK_ON}};
/* --- COMPOSE --- */
static const struct fm_choice framing[] = {
    {.stock = STOCK_OFF},
    {.text = u"GOLDEN RATIO"},
    {.text = u"GOLDEN SPIRAL TOP LEFT"},
    {.text = u"GOLDEN SPIRAL TOP RIGHT"},
    {.text = u"GOLDEN SPIRAL BOTTOM LEFT"},
    {.text = u"GOLDEN SPIRAL BOTTOM RIGHT"},
    {.text = u"DYNAMIC SYMMETRY"},
};

/* ASPECT RATIO (xpan.c crop): x70view's ratios the X-T5 lacks natively (its own 16:9, 1:1, 4:3 and 5:4
 * stay in IMAGE SIZE), widest first; value order = xpan.c ratios[]. Every value but OFF crops the JPEG. */
static const struct fm_choice aspect[] = {{.stock = STOCK_OFF}, {.text = u"17:6"}, {.text = u"65:24 XPAN"},
                                          {.text = u"2.39:1 ANAMORPHIC"}, {.text = u"2.35:1 CINEMASCOPE"},
                                          {.text = u"1.85:1 CINEMA"}, {.text = u"7:6"}, {.text = u"CUSTOM"}};
/* SURROUND VIEW (framing.c, as x70view's): how live view marks the crop. LINE: its edges; SEMI-TRANSPARENT /
 * BLACK: the 3:2 area outside it shaded under the stock info. */
static const struct fm_choice surround_view[] = {{.text = u"LINE"}, {.text = u"SEMI-TRANSPARENT"}, {.text = u"BLACK"}};
/* DESQUEEZE (xpan.c): compress the JPEG height by the anamorphic squeeze factor so the output file
 * is correctly proportioned. value = ratio*100, widest first; value order = xpan.c desqueeze_ratio. */
static const struct fm_choice desqueeze_opts[] = {{.stock = STOCK_OFF}, {.text = u"1.25X"}, {.text = u"1.33X"},
                                                  {.text = u"1.50X"}, {.text = u"1.60X"}, {.text = u"1.80X"},
                                                  {.text = u"2.00X"}};

/* RECIPE picker slot: the label shows the loaded recipe name at runtime (menu.c); its row opens the
 * catalog picker (builder shared_leaf). These placeholder choices are not used for the picker. */
static const struct fm_choice slot_choices[] = {{.stock = STOCK_OFF}, {.text = u"SELECT RECIPE"}};

/* --- x70 ports (appended items; leaks.h FM_ITEM_MATTE..DCROP) --- */
/* MATTE (matte.c): picture scaled inside an even solid border. value = color*3 + size + 1 (white/black, thin/medium/thick). */
static const struct fm_choice matte_opts[] = {{.stock = STOCK_OFF}, {.text = u"WHITE THIN"}, {.text = u"WHITE MEDIUM"},
                                              {.text = u"WHITE THICK"}, {.text = u"BLACK THIN"}, {.text = u"BLACK MEDIUM"},
                                              {.text = u"BLACK THICK"}};
/* TONE (tone.c; FujiMod tone-effects grades). */
static const struct fm_choice vignette_opts[] = {{.stock = STOCK_OFF}, {.text = u"WEAK"}, {.text = u"MEDIUM"}, {.text = u"STRONG"}};
static const struct fm_choice rolloff_opts[] = {{.stock = STOCK_OFF}, {.text = u"WEAK"}, {.text = u"STRONG"}};
static const struct fm_choice split_opts[] = {{.stock = STOCK_OFF}, {.text = u"TEAL/ORANGE WEAK"}, {.text = u"TEAL/ORANGE STRONG"},
                                              {.text = u"BLUE/YELLOW WEAK"}, {.text = u"BLUE/YELLOW STRONG"},
                                              {.text = u"GREEN/MAGENTA"}, {.text = u"PURPLE/ORANGE"},
                                              {.text = u"PARTY FLASH WEAK"}, {.text = u"PARTY FLASH STRONG"}};   /* green blacks (tone.c) */
/* DIGITAL CROP (xpan.c): centered 3:2 window of 1/factor, saved at its own size; ASPECT RATIO applies inside it. */
/* LUT (lut.c): FUJIMOD\LUTS\LUT1.BIN .. LUT7.BIN, made from .cube files by tools/lut/cube_to_xlut.py. */
static const struct fm_choice lut_opts[] = {{.stock = STOCK_OFF}, {.text = u"LUT 1"}, {.text = u"LUT 2"}, {.text = u"LUT 3"},
                                            {.text = u"LUT 4"}, {.text = u"LUT 5"}, {.text = u"LUT 6"}, {.text = u"LUT 7"}};
/* LUT FILM (lutfilm.c): FUJIMOD\LUTS\FILM0.BIN (REC.709) .. FILM7.BIN, made by tools/lut/film.py. */
static const struct fm_choice lutfilm_opts[] = {{.stock = STOCK_OFF}, {.text = u"REC.709"}, {.text = u"LUT 1"},
                                                {.text = u"LUT 2"}, {.text = u"LUT 3"}, {.text = u"LUT 4"},
                                                {.text = u"LUT 5"}, {.text = u"LUT 6"}, {.text = u"LUT 7"}};
static const struct fm_choice dcrop_opts[] = {{.stock = STOCK_OFF}, {.text = u"1.25x"}, {.text = u"1.4x"},
                                              {.text = u"1.6x"}, {.text = u"2.0x"}};

/* Order: leaks.h FM_ITEM_*, grouped by category (below). */
const struct fm_item fm_items[SETUP_CATEGORY_ITEMS] = {
    {.label = u"LIGHT LEAKS", .count = 7, .initial = 0, .choices = leaks},
    {.label = u"HALATION", .count = 9, .initial = 0, .choices = halation},
    {.label = u"FILM BORDERS", .count = 6, .initial = 0, .choices = borders},
    {.label = u"DATE STAMP", .count = 7, .initial = 0, .choices = stamp_styles},
    {.label = u"GRAIN", .count = 5, .initial = 0, .choices = grain_opts},
    {.label = u"HIGH ISO NR BELOW -4", .count = 4, .initial = 0, .choices = nr_levels},
    {.label = u"JPEG ULTRAFINE", .count = 2, .initial = 0, .choices = off_on},
    {.label = u"FRAMING GUIDELINE", .count = 7, .initial = 0, .choices = framing},
    /* ASPECT RATIO (xpan.c) and SURROUND VIEW (framing.c). Indexes FM_ITEM_ASPECT / FM_ITEM_SURROUND (xpan.h). */
    {.label = u"ASPECT RATIO", .count = 8, .initial = 0, .choices = aspect},
    {.label = u"SURROUND VIEW", .count = 3, .initial = 0, .choices = surround_view},
    /* DESQUEEZE (xpan.c). Index FM_ITEM_DESQUEEZE (xpan.h). */
    {.label = u"DESQUEEZE", .count = 7, .initial = 0, .choices = desqueeze_opts},
    /* RECIPE: the single picker slot. Its row opens the catalog picker (RECIPES.IDX + RECIPES\*.JSN) and
     * applies the chosen recipe live; the row label shows the loaded recipe name (menu.c). To then keep it
     * as a native C1-C7 bank, the user saves it via the camera's own Edit/Save Custom Setting. */
    {.label = u"LOAD RECIPE", .count = 2, .initial = 0, .choices = slot_choices},
    /* x70 ports (leaks.h FM_ITEM_MATTE 12 .. DCROP 16). Surfaced via the Xcape catalog (ui_catalog), not the
     * native MOD MENU categories (kept at 4); effects apply from the capture pipeline (xpan.c / still_probe.c). */
    {.label = u"MATTE", .count = 7, .initial = 0, .choices = matte_opts},
    {.label = u"VIGNETTE", .count = 4, .initial = 0, .choices = vignette_opts},
    {.label = u"HIGHLIGHT ROLLOFF", .count = 3, .initial = 0, .choices = rolloff_opts},
    {.label = u"SPLIT TONING", .count = 9, .initial = 0, .choices = split_opts},
    {.label = u"DIGITAL CROP", .count = 5, .initial = 0, .choices = dcrop_opts},
    /* LUT (leaks.h FM_ITEM_LUT 17): Xcape catalog TONE page only, like the x70 ports. */
    {.label = u"LUT", .count = 8, .initial = 0, .choices = lut_opts},
    /* LUT FILM (leaks.h FM_ITEM_LUTFILM 18): Xcape catalog TONE page only. */
    {.label = u"LUT FILM", .count = 9, .initial = 0, .choices = lutfilm_opts},
    /* OPEN GATE: 4K HQ and 6.2K, both 3:2, plus the "[4K]3:2" / "[6.2K]3:2" labels. Item 19
     * (leaks.h FM_ITEM_OG4K). One row: the capture patch is shared, only the output cells differ. */
    {.label = u"OPEN GATE", .count = 2, .initial = 0, .choices = og_onoff},
};

/* Contiguous ranges into fm_items, in page order. */
const struct fm_category fm_categories[SETUP_CATEGORY_CATEGORIES] = {
    {.name = u"FILM LOOK", .first = 0, .count = 4},   /* LIGHT LEAKS, HALATION, FILM BORDERS, DATE STAMP */
    {.name = u"IMAGE", .first = 4, .count = 3},       /* GRAIN, HIGH ISO NR BELOW -4, JPEG MAX */
    {.name = u"COMPOSE", .first = 7, .count = 4},     /* FRAMING GUIDELINE, ASPECT RATIO, SURROUND VIEW, DESQUEEZE */
    {.name = u"RECIPE", .first = 11, .count = 1, .shared_leaf = 1},   /* one picker slot */
};
_Static_assert(FM_ITEM_ASPECT == 8 && FM_ITEM_SURROUND == 9 && FM_ITEM_DESQUEEZE == 10 && RECIPE_SLOT_FIRST == 11,
               "COMPOSE rows 7..10 (FRAMING, ASPECT, SURROUND, DESQUEEZE), RECIPE picker at 11");
