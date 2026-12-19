#ifndef FM_XT5_AIRDROP_H
#define FM_XT5_AIRDROP_H
#include "osd.h"

/* AirDrop port (x70view PR #3235) for xt5-mods / X-T5 4.32. */
void fm_airdrop_boot(void);                      /* create the worker task once (display hook, no card I/O) */
void fm_airdrop_open(void);                      /* open from the XMOD menu (input task: mapping only) */
void fm_airdrop_close(void);
int fm_airdrop_active(void);                     /* open or between open and first ready frame */
int fm_airdrop_ready(void);                      /* frame encoded in shadow and ready to present */
void fm_airdrop_button(int button);              /* B_A..B_DOWN as airdrop_app.c enumerates them */
void fm_airdrop_present_owed(void);              /* input hook: request a GUI present for a new frame */
void fm_airdrop_draw(const struct fm_osd *osd);  /* display hook: copy the worker's shadow rows into the plane */

#endif
