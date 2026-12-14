/* X-T5 4.32 loader constants: 4.31's, with the mapper and the D-cache clean at their 4.32 addresses (+8).
 * The caves are still all zero in 4.32 and the other addresses are unchanged (checked against the 4.32 image). */
.equ MAPPER,          0x014c9a20
.equ DCACHE_CLEAN,    0x014c97b4
.equ ICACHE_SYNC,     0x0005b890
.equ CURSOR_ACTIVE,   0x023ac1d0      /* menu_cursor 0x23aa718 + 0x1ab8 */
.equ CAVE_PAGE,       0x015ed000
.equ FLAGS_RWX,       7
.equ REGION,          0x01b98000      /* target card_region */
.equ REGION_SIZE,     0x7000
.equ WORDS,           0x0199df40      /* card builder; after the menu tables (v7) */
.equ CARD_BSS,        0x0199e000      /* target card_bss 0x199e000..0x199fbc0: two pages */
.equ CARD_BSS_MAP,    0x2000
.equ ARENA,           0x01b76000      /* mod data arena: APP_A zero run, unreferenced (checked) */
.equ ARENA_SIZE,      0x3000
.equ MODE_FUNC_NEXT,  0x01307944      /* ui_commit_pending_frame_mode + 4 (after the replayed STP prologue) */
/* No gate on the X-T5 (its loader runs from APP_A text from the first instruction). */
.macro MODE_GATE skip
.endm
/* ui_commit_pending_frame_mode's stock first instruction, replayed by mode_entry. */
.macro MODE_PROLOGUE
    stp x29, x30, [sp, #-0x20]!
.endm
