/* X-T5 4.32 runtime addresses that are not ledger symbols (RAM words, offsets, stock helpers called by
 * address). One header per target (firmware/<target>/fm_target.h, on the include path via --target-dir),
 * so the same mod sources build for every body. Values are the ones the X-T5 code used inline. */
#ifndef FM_TARGET_H
#define FM_TARGET_H
#define FM_TARGET_XT5_432 1
/* menu_cursor + FM_MENU_OPEN_OFFSET (0x23ac1d0): nonzero while MENU is open. */
#define FM_MENU_OPEN_OFFSET    0x1ab8
/* ui_mode ring (ui_commit_pending_frame_mode rotates): current +0, previous +4, older +8, pending +0xc. */
#define FM_UI_MODE_ADDR        0x025f4f18u
#define FM_UI_MODE_REC         3u
/* The stock UI's pending screen-change request (= the ring's +0xc; 0 none): Xcape doesn't open while one is pending. */
#define FM_UI_PENDING_ADDR     0x025f4f24u
#define FM_MOVIE_FLAG_ADDR     0x04ab717cu   /* byte: 1 while the camera is in MOVIE (og_words.c, framing.c) */
/* Kernel page-table arena (allocator 0x58bc0): first page and the bump index cell. */
#define FM_TABLE_FIRST         0x000be000u
#define FM_TABLE_INDEX_ADDR    0x000a4338u
/* Stock helpers called by address: mapper(address, size, flags), whole D-cache clean, I-cache sync. */
#define FM_MAPPER_ADDR         0x014c9a20u   /* 4.31 0x014c9a18 */
#define FM_DCACHE_CLEAN_ADDR   0x014c9788u   /* 4.31 0x014c9780 */
/* The firmware heap's malloc (newlib) and its first two words, checked before it is called. */
#define FM_MALLOC_ADDR         0x015e1c60u   /* 4.31 0x015e1c58; same first words */
#define FM_MALLOC_WORD0        0xb0003282u
#define FM_MALLOC_WORD1        0xaa0003e1u
#define FM_ICACHE_SYNC_ADDR    0x0005b890u
/* GUI repaint (osd.c fm_osd_repaint): flush + its state words; 0 disables the repaint path. */
#define FM_GUI_PAUSED_ADDR     0x025b0e3cu
#define FM_GUI_BUSY_ADDR       0x025b0e40u
#define FM_GUI_PENDING_ADDR    0x025b0e54u
#define FM_GUI_FLUSH_ADDR      0x0524f0a4u
#define FM_GUI_FLUSH_WORDS     62
#define FM_GUI_FLUSH_FNV       0x0fd2ba866cda1298ull   /* same code as 4.31; four BL offsets differ (callees +8) */

/* BOOT.TXT: 1 = written once after the boot load attempt; 0 = on every UI mode commit (upstream). */
#define FM_BOOT_DIAG_ONCE 0


/* Xcape UI (xcape.c). */
#define FM_UI_PROPERTY_CURRENT_OPTION 0x2bd5cb8u
#define FM_UI_APPLY_PROPERTY_OPTION 0x2bc8618u
#define FM_UI_SET_OSD_SCREEN 0x2b7b19cu
#define FM_UI_SETTING_AVAILABILITY 0x2bdcbfcu
#define FM_UI_PANEL_PUSH 0x2AF1138u
#define FM_UI_OPERATION_NOTIFY 0x2AEE794u
#define FM_UI_TIMER_AUTO_POWER_OFF 0x2AEDF5Cu
#define FM_UI_TIMER_DISPLAY_SAVE 0x2AEE1E8u
#define FM_UI_TIMER_NO_OPERATION_FPS 0x2AEE378u
#define FM_UI_EVENT_ADDR 0x25E3760u
#define FM_MENU_OPERATION_ID_ADDR 0x3B3E896u
#define FM_UI_ACTION_DISPATCH 0x029408FCu

/* AirDrop (airdrop.c): 4.32 counterparts, each derived by masked instruction match against the 4.32
 * stock ffboot from the 4.31 value named in the comment. */
#define FM_AIR_TASK_CREATE  0x014c5dfcu  /* 4.31 0x014c5df4, +8 */
#define FM_AIR_SLEEP        0x014c6320u  /* 4.31 0x014c6318, +8; 432 ledger fuji_native_sleep */
#define FM_AIR_TICK         0x014c66b0u  /* 4.31 0x014c66a8, +8 */
#define FM_AIR_EVENT_POST   0x014c68a0u  /* 4.31 0x014c6898, +8 */
#define FM_AIR_LINUX_WAKE   0x02df3800u  /* 4.31 0x02df3750, +0xb0; only poster of event 0x10000000 on group 0xae */
#define FM_AIR_SYSTEM       0x02e23dc8u  /* 4.31 0x02e23cf8, +0xd0; SYSTEM shell request (rpmsg id 0x75) */
#define FM_AIR_LOCK         0x014c6b3cu  /* 4.31 0x014c6b34, +8; lock(id, timeout); shell wrapper uses id 0x96 */
#define FM_AIR_UNLOCK       0x014c6b9cu  /* 4.31 0x014c6b94, +8 */
#define FM_AIR_ENDPOINT     0x03a7e100u  /* u64 RPMsg endpoint; SYSTEM waits for it (same as 4.31) */
#define FM_AIR_ISGC         0x03a7f8b0u  /* u32 isgc layer up (same as 4.31) */
#define FM_AIR_TSK_POOL     0x023a94c8u  /* same as 4.31; task create's pool address */


/* Xcape keys (X-T5: as fuji-xcape upstream). */
#define FM_KEY_XCAPE_OPEN 0x44u
#define FM_KEY_STICK_PUSH 0x43
#define FM_KEY_STICK_UP 0x3b
#define FM_KEY_STICK_DOWN 0x3f
#define FM_KEY_STICK_LEFT 0x41
#define FM_KEY_STICK_RIGHT 0x3d
#define FM_KEY_REAR_LEFT 0x45    /* CMD2 dial L */
#define FM_KEY_REAR_RIGHT 0x46   /* CMD2 dial R */


/* X-T5 PERFORMANCE setting id (fuji-xcape upstream). */
#define FM_XC_PERF_SETTING 1426u

/* X-T5: open/close the stock menu through the UI action dispatch (upstream). */
#define FM_XC_MENU_BY_EVENT 0

/* LUT FILMS (lutfilm.c): the image task's job copy (dst ctx, src params: src+0x158 -> dst+0x130, the
 * processing index) and its four calls, hooked so a LUT film's jobs use index 14 (x70view film_lut). */
#define FM_FILM_COPY_FN   0x02e5832cu   /* 4.31 +0xdc; same BL words */
#define FM_FILM_COPY_BL1  0x02e58b2cu   /* bl, stock 0x97fffe00 */
#define FM_FILM_COPY_BL2  0x02e58c1cu   /* bl, stock 0x97fffdc4 */
#define FM_FILM_COPY_BL3  0x02e58cf8u   /* bl, stock 0x97fffd8d */
#define FM_FILM_COPY_BL4  0x02e58ee0u   /* bl, stock 0x97fffd13 */

#endif
