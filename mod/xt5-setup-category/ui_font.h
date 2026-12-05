#ifndef FM_UI_FONT_H
#define FM_UI_FONT_H
#include <stdint.h>
struct fm_font { const uint64_t *rows; const uint8_t *w; unsigned h; };
extern const char ui_font_order[];
extern const struct fm_font fm_font_mich8;
extern const struct fm_font fm_font_mich10;
extern const struct fm_font fm_font_mich11;
extern const struct fm_font fm_font_mich12;
extern const struct fm_font fm_font_mich17;
extern const struct fm_font fm_font_mich19;
extern const struct fm_font fm_font_mich30;
extern const struct fm_font fm_font_mich46;
extern const struct fm_font fm_font_mono9;
extern const struct fm_font fm_font_mono10;
extern const struct fm_font fm_font_mono12;
extern const struct fm_font fm_font_mono13;
extern const struct fm_font fm_font_mono19;
#endif