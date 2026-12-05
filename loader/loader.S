/* X-T5 4.31 SD-card mod loader, linked at the p4 cave 0x15ed2b0 (APP_A, the only executable free
 * space an SD card carries).
 *
 * A mod is built by x70view's `mod.py build --target xt5-431 --mode card`: its code links at the
 * target's card_region (APP_A zero run 0x1b98000, 16 KiB) and its writable state at card_bss
 * (0x199e000); the card carries both as data (APP_A survives an SD boot, but is mapped RW-NX), plus
 * a table of the hook words that fall outside APP_A (APP_B and the lazy stream are reloaded from
 * flash, so those are written at runtime). The mod overrides menu_registry_lookup; the card branches
 * that function's entry (0x12e4b88) here.
 *
 * Until the menu is open the stub runs the stock lookup (boot stays stock). On the first lookup
 * with the menu open it loads the mod: every table word must hold its old or new value (else
 * nothing is written); the cave page, the region and every word's page are mapped RWX with the
 * stock mapper (0x14c9a18; flags 1 read, 2 write, 4 execute) before any write; the still-old words
 * are written; data cache clean (0x14c97ac), I-cache invalidate (0x5b890). Then, and on every later
 * call, it tail-calls the mod's lookup. Word table: {u32 count, u32 pad}, then {u64 address,
 * u32 old, u32 new} per word. */

.equ MAPPER,          0x014c9a18
.equ DCACHE_CLEAN,    0x014c97ac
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
.global REGION, REGION_SIZE, WORDS, CARD_BSS, CARD_BSS_MAP, ARENA, ARENA_SIZE
.global mode_entry

.text
.balign 4
.global lookup_entry
lookup_entry:                          /* replaces `mov w4, w0` at menu_registry_lookup */
    ldr x16, =CURSOR_ACTIVE
    ldr w16, [x16]
    cbz w16, 7f                        /* menu closed: no loading or checking */
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    stp x0, x19, [sp, #16]
    /* Flags for the mod (x1, logged in FUJIMOD\DIAG.TXT): 8 install ran. No AT probe: AT S1E1W
     * overwrites PAR_EL1, which stock address translation reads after its own AT. */
    mov w19, #0
    ldr w16, loaded
    cbz w16, 3f
    /* The stock code holding the hook words can be restored behind us: reinstall when any word
     * reads stock again (v4 reinstalled while its site read stock). */
    ldr x16, =WORDS
    ldr w17, [x16], #8
    cbz w17, 4f
2:  ldr x9, [x16], #8
    ldr w10, [x16], #8                 /* old; new is not needed here */
    ldr w9, [x9]
    cmp w9, w10
    b.eq 3f
    subs w17, w17, #1
    b.ne 2b
    b 4f
3:  bl load
    orr w19, w19, #8
4:  mov w1, w19
    ldp x0, x19, [sp, #16]
    ldp x29, x30, [sp], #48
    ldr w16, loaded
    cbnz w16, 9f
    b 8f
7:  ldr w16, loaded                    /* menu closed: the mod if loaded, else stock */
    mov w1, #0
    cbnz w16, 9f
8:  mov w4, w0                         /* stock path */
    b stock_lookup_body
9:  ldr x16, =mod_lookup               /* --defsym: the mod's menu_registry_lookup(id, flags) */
    br x16

/* Boot auto-load hook: replaces the entry instruction of ui_commit_pending_frame_mode (0x1307940), the UI
 * mode-commit called when the camera changes mode -- including the settle into REC at boot, and again on
 * every REC/PLAY/MENU transition (so it self-retries). It runs on the UI mode task, which handles UI file
 * I/O (unlike the orientation sensor task, whose 611 KB read froze) -- and this hook never froze in earlier
 * tests. Until the mod is loaded, run the load path: stage 1 (map card_region RWX + install the core word
 * table), then stage 2 (core.c -1 sentinel: if ui_mode current-or-pending == REC, read XCAPE.BIN + install).
 * No args to preserve (void function), no lock, no spin. Then replay the stock STP prologue and continue. */
mode_entry:                            /* replaces `stp x29, x30, [sp, #-0x20]!` at ui_commit_pending_frame_mode */
    stp x29, x30, [sp, #-0x20]!        /* our frame (holds the firmware return address across the load calls) */
    mov x29, sp
    ldr w16, loaded
    cbnz w16, 1f                       /* stage 1 already done -> go to the stage-2 load */
    bl load                            /* stage 1: map card_region RWX + install the core word table */
    ldr w16, loaded
    cbz w16, 2f                        /* stage 1 not ready: retry on the next mode commit */
1:  mov w0, #-1                        /* stage 2: core.c loads XCAPE.BIN if REC (current||pending); returns fast once done */
    mov w1, #0
    ldr x16, =mod_lookup
    blr x16
2:  ldp x29, x30, [sp], #0x20          /* restore the firmware return address */
    stp x29, x30, [sp, #-0x20]!        /* replay the stock prologue */
    ldr x16, =MODE_FUNC_NEXT
    br x16

/* x0 = any address in the page(s), x1 = size -> w0 = mapper status (tail call) */
map_rwx:
    and x0, x0, #~0xfff
    mov w2, #FLAGS_RWX
    ldr x16, =MAPPER
    br x16

load:
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    ldr x21, =WORDS
    ldr w22, [x21], #8                 /* count */
    /* Pass 1: every word holds its old or new value. */
    cbz w22, 6f
    mov x19, x21
    mov w20, w22
1:  ldr x0, [x19], #8
    ldp w1, w2, [x19], #8
    ldr w3, [x0]
    cmp w3, w1
    ccmp w3, w2, #4, ne                /* old: Z set; else Z from comparing with new */
    b.ne 14f
    subs w20, w20, #1
    b.ne 1b
    /* Pass 2: map the cave page, the region and every word's page RWX. */
6:  ldr x0, =CAVE_PAGE
    mov x1, #0x1000
    bl map_rwx
    cbnz w0, 14f
    ldr x0, =REGION
    mov x1, #REGION_SIZE
    bl map_rwx
    cbnz w0, 14f
    ldr x0, =CARD_BSS                  /* the mod's variables: APP_A data is read-only (v5 froze on the first store) */
    mov x1, #CARD_BSS_MAP
    bl map_rwx
    cbnz w0, 14f
    ldr x0, =ARENA                     /* the mod's data arena (effect working memory) */
    mov x1, #ARENA_SIZE
    bl map_rwx
    cbnz w0, 14f
    cbz w22, 7f
    mov x19, x21
    mov w20, w22
2:  ldr x0, [x19], #16
    mov x1, #0x1000
    bl map_rwx
    cbnz w0, 14f
    subs w20, w20, #1
    b.ne 2b
    /* Pass 3: write every still-old word. */
    mov x19, x21
    mov w20, w22
3:  ldr x0, [x19], #8
    ldp w1, w2, [x19], #8
    ldr w3, [x0]
    cmp w3, w1
    b.ne 4f
    str w2, [x0]
4:  subs w20, w20, #1
    b.ne 3b
7:  ldr x16, =DCACHE_CLEAN
    blr x16
    ldr x16, =ICACHE_SYNC
    blr x16
    mov w0, #1                         /* the cave page is RWX from pass 2 */
    adr x16, loaded
    str w0, [x16]
14: ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret

.ltorg
.balign 4
loaded:         .word 0
.global loader_end
loader_end:
