#ifndef FM_XCAPE_H
#define FM_XCAPE_H

#include <stdint.h>
#include "osd.h"

/* Xcape UI catalog: tabs -> pages (<=7 rows) -> rows. Generated from the settings atlas (ui_catalog.generated.c),
 * laid out per research/xt5-431/design/. The engine (xcape.c) draws and navigates it. */
enum { XC_TOGGLE, XC_LIST, XC_SUBMENU, XC_ACTION, XC_BANK, XC_EDITOR, XC_FADER, XC_AEBKT };   /* AEBKT = dual mini-slider (frames+step) */

enum { XP_NORMAL, XP_TWOCOL, XP_SEGMENT };   /* page layout flavors */

struct xc_row {
    const char *label;     /* readable name (from atlas-decoded) */
    uint8_t type;          /* XC_* */
    uint8_t choices;       /* LIST choice count */
    uint16_t setting;      /* stock menu setting id (node+0x08): read/write link. 0 = none (mod/nav row) */
    uint16_t setting2;     /* segmented page: the alternate segment's setting (0 = use `setting`) */
};
struct xc_page {
    const char *name;      /* <=12 chars, breadcrumb + page strip */
    const struct xc_row *rows;
    uint8_t rows_n;
    uint8_t flavor;        /* XP_NORMAL / XP_TWOCOL / XP_SEGMENT */
};
struct xc_tab {
    const char *name;
    const struct xc_page *pages;
    uint8_t pages_n;
};

extern const struct xc_tab xc_tabs[];
extern const uint8_t xc_tabs_n;

/* Takeover gate + navigation state (xcape.c). */
extern volatile uint32_t fm_xcape_on;          /* menu drawn + owns the screen */
extern volatile uint32_t fm_xc_tab, fm_xc_page, fm_xc_row;   /* cursor */
extern volatile uint32_t fm_xc_live;           /* read live setting values (0 in the emulator) */

void fm_xcape_draw(const struct fm_osd *osd);

/* Navigation keys (xcape.c), fed by the input hook (Phase 2). */
enum { XCK_UP, XCK_DOWN, XCK_LEFT, XCK_RIGHT, XCK_OK, XCK_BACK, XCK_TABPREV, XCK_TABNEXT, XCK_Q,
       XCK_RDEC, XCK_RINC };   /* rear dial L/R: plain up/down everywhere except the kelvin editor (+/-10) */
void fm_xcape_input(unsigned key);

/* Takeover layer, called by the input hook: open the menu (MENU press), close it (BACK at top / shutter /
 * Record). */
void fm_xcape_open(void);
void fm_xcape_close(void);

#endif
