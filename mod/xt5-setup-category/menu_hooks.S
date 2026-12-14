#include "x70mod.h"
#include "menu_ids.h"

#ifndef FM_DIAG
#define FM_DIAG 0
#endif

.text
.balign 4

/* The MOD MENU items' virtual settings (FIRST_SETTING + i, i < ITEMS) never reach the stock
 * setting owners; every other id replays the original entry instruction. No report gate: on X-T5
 * ui_menu_uses_cached_report's structural fallback already classifies the SD card image's page and leaves
 * (a report gate made the leaf a page). x16 is free at a function entry. */

.macro ours reg
    sub w16, \reg, #SETUP_CATEGORY_FIRST_SETTING
    cmp w16, #SETUP_CATEGORY_ITEMS
.endm

fm_setup_category_apply_gate:
    ours w0
    b.lo fm_setup_category_apply
    stp x29, x30, [sp, #-0x80]!
    b ui_apply_property_option + 4
x70_hook_insn_replay ui_apply_property_option, fm_setup_category_apply_gate, stp x29, x30, [sp, #-0x80]!

fm_setup_category_value_gate:
    ours w0
    b.lo fm_setup_category_value
    cmp w0, #0x6a3                  /* stills FILM SIMULATION: lutfilm.c answers a LUT FILMS row */
    b.eq fm_film_current_key
.global fm_current_option_stock
fm_current_option_stock:            /* the stock function, for fm_film_current_key */
    stp x29, x30, [sp, #-0x90]!
    b ui_property_current_option + 4
x70_hook_insn_replay ui_property_current_option, fm_setup_category_value_gate, stp x29, x30, [sp, #-0x90]!

fm_setup_category_valid_gate:
    ours w1
    b.lo fm_setup_category_valid
    stp x29, x30, [sp, #-0x20]!
    b ui_classify_shooting_property_update + 4
x70_hook_insn_replay ui_classify_shooting_property_update, fm_setup_category_valid_gate, stp x29, x30, [sp, #-0x20]!

/* (setting, key) -> 0 selectable for the items' choices. */
fm_setup_category_availability_gate:
    ours w0
    b.lo fm_setup_category_available
    sub sp, sp, #0x440
    b ui_setting_availability + 4
x70_hook_insn_replay ui_setting_availability, fm_setup_category_availability_gate, sub sp, sp, #0x440

#if FM_DIAG
/* RECIPE PROBE (temporary): observe every fuji_native_property_write(id, value, flags) and continue.
 * Logs (id, value) to fm_prop_log's ring (menu.c), then replays the stock prologue and runs the real
 * function unchanged. Preserves x0-x8 and x29/x30 across the C call (x30 holds the caller's return
 * address, which the replayed stp must still save). Read-only: it never alters the write.
 * DIAGNOSTIC ONLY: compiled out of release builds (FM_DIAG=0) so no hook is installed on every property write. */
fm_prop_log_gate:
    stp x29, x30, [sp, #-0x60]!
    stp x0, x1, [sp, #0x10]
    stp x2, x3, [sp, #0x20]
    stp x4, x5, [sp, #0x30]
    stp x6, x7, [sp, #0x40]
    str x8, [sp, #0x50]
    bl fm_prop_log                 /* w0 = id, w1 = value already in place */
    ldp x0, x1, [sp, #0x10]
    ldp x2, x3, [sp, #0x20]
    ldp x4, x5, [sp, #0x30]
    ldp x6, x7, [sp, #0x40]
    ldr x8, [sp, #0x50]
    ldp x29, x30, [sp], #0x60
    stp x29, x30, [sp, #-0x10]!     /* replayed stock first instruction */
    b fuji_native_property_write + 4
x70_hook_insn_replay fuji_native_property_write, fm_prop_log_gate, stp x29, x30, [sp, #-0x10]!
#endif  /* FM_DIAG */

/* Physical input: on every menu-navigation dispatch, read ui_current_event (0x25E3760) and drive the Xcape
 * menu, consuming handled events (menu.c fm_input_hook zeroes the code). Then replay the stock prologue and
 * run the dispatch unchanged (a consumed event makes its switch no-op). Preserves x0-x8 + x29/x30. */
fm_input_gate:
    stp x29, x30, [sp, #-0x60]!
    stp x0, x1, [sp, #0x10]
    stp x2, x3, [sp, #0x20]
    stp x4, x5, [sp, #0x30]
    stp x6, x7, [sp, #0x40]
    str x8, [sp, #0x50]
    bl fm_input_hook
    ldp x0, x1, [sp, #0x10]
    ldp x2, x3, [sp, #0x20]
    ldp x4, x5, [sp, #0x30]
    ldp x6, x7, [sp, #0x40]
    ldr x8, [sp, #0x50]
    ldp x29, x30, [sp], #0x60
    stp x29, x30, [sp, #-0x20]!     /* replayed stock first instruction */
    b fuji_native_menu_dispatch + 4
x70_hook_insn_replay fuji_native_menu_dispatch, fm_input_gate, stp x29, x30, [sp, #-0x20]!

/* Second input hook: front/rear command dials and Q route through the button dispatch, not the menu one.
 * Same fm_input_hook (handles those codes, passes everything else). */
fm_input_gate2:
    stp x29, x30, [sp, #-0x60]!
    stp x0, x1, [sp, #0x10]
    stp x2, x3, [sp, #0x20]
    stp x4, x5, [sp, #0x30]
    stp x6, x7, [sp, #0x40]
    str x8, [sp, #0x50]
    bl fm_input_hook
    ldp x0, x1, [sp, #0x10]
    ldp x2, x3, [sp, #0x20]
    ldp x4, x5, [sp, #0x30]
    ldp x6, x7, [sp, #0x40]
    ldr x8, [sp, #0x50]
    ldp x29, x30, [sp], #0x60
    stp x29, x30, [sp, #-0x20]!     /* replayed stock first instruction */
    b fuji_native_button_dispatch + 4
x70_hook_insn_replay fuji_native_button_dispatch, fm_input_gate2, stp x29, x30, [sp, #-0x20]!
