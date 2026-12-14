#ifndef FM_XCAPE_H
#define FM_XCAPE_H

#include <stdint.h>
#include "osd.h"

/* XMOD menu (xcape.c): our own features only, opened by the front-dial push. */
extern volatile uint32_t fm_xcape_on;          /* menu drawn + owns the screen */
extern volatile uint32_t fm_xc_tab, fm_xc_row; /* cursor */
extern volatile uint32_t fm_xc_live;           /* 1 on the camera, 0 in the emulator */

void fm_xcape_draw(const struct fm_osd *osd);

/* Navigation keys, fed by the input hook. */
enum { XCK_UP, XCK_DOWN, XCK_LEFT, XCK_RIGHT, XCK_OK, XCK_BACK, XCK_TABPREV, XCK_TABNEXT, XCK_Q,
       XCK_RDEC, XCK_RINC };   /* rear dial L/R = up/down */
void fm_xcape_input(unsigned key);

void fm_xcape_open(void);
void fm_xcape_close(void);

#endif
