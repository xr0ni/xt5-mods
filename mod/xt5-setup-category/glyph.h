#ifndef FM_GLYPH_H
#define FM_GLYPH_H
#include <stdint.h>
#include "osd.h"

enum xc_glyph { XG_MY, XG_REC, XG_EXPOSE, XG_LOOK, XG_FOCUS, XG_AUDIO, XG_MONITOR, XG_SETUP, XG_XCAPE, XG_STILLS, XG_MOVIE, XG_STILL, XG_CARD, XG_BT, XG_TEMP, XG_WARN, XG_MIC, XG_LOCK, XG_ON, XG_OFF, XG_LIST, XG_SUB, XG_ACTION, XG_DIAL };
extern const uint16_t fm_glyph_rows[][12];
void fm_glyph(const struct fm_osd *o, enum xc_glyph g, int x, int y, uint32_t c);
void fm_glyph_scaled(const struct fm_osd *o, enum xc_glyph g, int x, int y, uint32_t c, int num, int den);
#endif
