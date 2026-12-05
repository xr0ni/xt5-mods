/* x70mod.h: hook declarations for X70 1.10 firmware mods (decomp/mods/README.md).
 *
 * AArch64 uses the same names with LP64 record v2 (GENERATIONS.md); the
 * A32 records and generated code remain unchanged.
 * Every macro emits one record into the .x70mod.hooks section, which
 * tools/mod.py reads from the linked ELF. A record is five little-endian
 * words: kind, address, value, expected, name (a pointer to a NUL-terminated
 * string in .x70mod.strings). Both sections are linked outside every image
 * (0x7f000000) and never loaded.
 *
 *   kind 1  X70_HOOK_BL(address, fn)            bl at address calls fn
 *   kind 2  X70_HOOK_B(address, fn)             b at address branches to fn
 *   kind 3  X70_HOOK_WORD(address, value, expected, phase)
 *                                               data word becomes value
 *   kind 4  X70_OVERRIDE(name)                  the mod's name replaces stock;
 *                                               mod.py resolves the stock address
 *                                               from the symbol files by name
 *   kind 5  X70_HOOK_INSN(address, thunk, expected)
 *                                               instruction at address becomes
 *                                               b thunk; thunk re-executes it
 *                                               and ends with b <address + 4>
 *   kind 12 X70_HOOK_LONG_BRANCH(address, thunk, expected, expected_next)
 *                                               the two words at address become
 *                                               ldr pc, [pc, #-4] and the address of
 *                                               thunk, so the thunk is reachable from
 *                                               anywhere in the address space; the thunk
 *                                               re-executes both words and resumes at
 *                                               address + 8 (image builds of the
 *                                               A32 SD card bodies only)
 *   kind 10 X70_FINI(fn)                        void fn(void) undoes what the mod's inits
 *                                               started; runtime TEARDOWN calls every
 *                                               fini in reverse order before lib/lifetime
 *                                               stops what the helpers registered
 *
 * address is a constant expression and should use stock names, e.g.
 * (u32)&s53c_initialize_diagnostics + 0x60; the link resolves it.
 *
 * Assembly (.S) files get the same records from the x70_hook_* macros below,
 * and a thunk resumes with an ordinary branch to symbol + offset, which the
 * assembler emits as a relocation that the link resolves through the stock
 * symbol table:
 *
 *     #include "x70mod.h"
 *     x70_hook_insn operation_start_through_4002+0x288, movdc_thunk, 0xe1530002
 *     movdc_thunk:
 *         cmp r3, r2                   @ the replaced instruction
 *         b operation_start_through_4002+0x28c         @ resume after it
 */
#ifndef X70MOD_H
#define X70MOD_H
#ifdef XPP_TARGET
/* X-Processor Pro has one late-start list (lib/xpp-settings runs it on the first
 * ui_display_off_policy): the X70's early and late init macros both feed it. */
#ifndef X70_INIT
#define X70_INIT(fn) static void (*const x70_init_entry_##fn)(void) \
    __attribute__((used, section(".xpp.late_start." #fn))) = (fn)
#endif
#ifndef X70_INIT_LATE
#define X70_INIT_LATE(fn) static void (*const x70_init_late_entry_##fn)(void) \
    __attribute__((used, section(".xpp.late_start." #fn))) = (fn)
#endif
#endif

#define X70MOD_KIND_BL 1
#define X70MOD_KIND_B 2
#define X70MOD_KIND_WORD 3
#define X70MOD_KIND_OVERRIDE 4
#define X70MOD_KIND_INSN 5
#define X70MOD_KIND_INSN_CALL 11
#define X70MOD_KIND_CALL 8
#define X70MOD_KIND_PTR 9
#define X70MOD_KIND_FINI 10
#define X70MOD_KIND_LONG_BRANCH 12

/* Earliest load phase in which an event or stock reader can run. */
#define FM_PHASE_STARTUP 1
#define FM_PHASE_MAIN 2
#define FM_PHASE_OVERLAYS 3

#ifndef __ASSEMBLER__

struct x70mod_hook {
#ifdef __aarch64__
    unsigned int kind, reserved;
    unsigned long address, value, expected;
#else
    unsigned int kind;
    unsigned int address;
    unsigned int value;
    unsigned int expected;
#endif
    const char *name;
};

#ifdef __aarch64__
_Static_assert(sizeof(void *) == 8 && sizeof(long) == 8, "LP64 required");
_Static_assert(sizeof(struct x70mod_hook) == 40, "AArch64 hook record v2");
#define X70MOD_ADDRESS unsigned long
#define X70MOD_RESERVED 0,
#define X70MOD_ALIGN 8
#else
#define X70MOD_ADDRESS unsigned int
#define X70MOD_RESERVED
#define X70MOD_ALIGN 4
#endif

/* Naked XPP thunks contain ARM instructions and replay stock ARM words. */
#if defined(XPP_THUMB_MODS) && defined(__thumb__)
#define XPP_ARM_THUNK __attribute__((naked, target("arm")))
#else
#define XPP_ARM_THUNK __attribute__((naked))
#endif

#define X70MOD_CAT_(a, b) a##b
#define X70MOD_CAT(a, b) X70MOD_CAT_(a, b)
#define X70MOD_RECORD_(id, kind, address, value, expected, label)                      \
    static const char X70MOD_CAT(x70mod_name_, id)[]                                \
        __attribute__((section(".x70mod.strings"), used)) = label;                  \
    static const struct x70mod_hook X70MOD_CAT(x70mod_hook_, id)                    \
        __attribute__((section(".x70mod.hooks"), used, aligned(X70MOD_ALIGN))) = {    \
        (kind), X70MOD_RESERVED (X70MOD_ADDRESS)(address), (X70MOD_ADDRESS)(value),  \
        (X70MOD_ADDRESS)(expected), X70MOD_CAT(x70mod_name_, id)}
#define X70MOD_RECORD(kind, address, value, expected, label) \
    X70MOD_RECORD_(__COUNTER__, kind, address, value, expected, label)

/* Optional code phases defer the hook beyond its containing unit's load. */
#define X70MOD_SELECT_2(_1, _2, NAME, ...) NAME
#define X70MOD_SELECT_3(_1, _2, _3, NAME, ...) NAME
#define X70MOD_SELECT_4(_1, _2, _3, _4, NAME, ...) NAME
#define X70MOD_SELECT_5(_1, _2, _3, _4, _5, NAME, ...) NAME
#define X70MOD_CODE_(id, kind, address, value, expected, label, phase) \
    X70MOD_RECORD_(id, kind, address, value, expected, label); \
    X70MOD_PHASE_(id, 0x100u | (phase))
#define X70MOD_OVERRIDE_1(name) X70MOD_RECORD(X70MOD_KIND_OVERRIDE, 0, &(name), 0, #name)
#define X70MOD_OVERRIDE_2(name, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_OVERRIDE, 0, &(name), 0, #name, phase)
#define X70_OVERRIDE(...) X70MOD_SELECT_2(__VA_ARGS__, X70MOD_OVERRIDE_2, X70MOD_OVERRIDE_1)(__VA_ARGS__)
#define X70MOD_BL_2(address, fn) X70MOD_RECORD(X70MOD_KIND_BL, address, &(fn), 0, #fn)
#define X70MOD_BL_3(address, fn, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_BL, address, &(fn), 0, #fn, phase)
#define X70_HOOK_BL(...) X70MOD_SELECT_3(__VA_ARGS__, X70MOD_BL_3, X70MOD_BL_2)(__VA_ARGS__)
#define X70MOD_B_2(address, fn) X70MOD_RECORD(X70MOD_KIND_B, address, &(fn), 0, #fn)
#define X70MOD_B_3(address, fn, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_B, address, &(fn), 0, #fn, phase)
#define X70_HOOK_B(...) X70MOD_SELECT_3(__VA_ARGS__, X70MOD_B_3, X70MOD_B_2)(__VA_ARGS__)
/* One-based Nth direct BL from the paired caller to the paired callee. */
#define X70MOD_CALL_4(caller, callee, n, fn) \
    X70MOD_RECORD(X70MOD_KIND_CALL, (X70MOD_ADDRESS)&(caller) + (n), &(fn), &(callee), #fn)
#define X70MOD_CALL_5(caller, callee, n, fn, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_CALL, (X70MOD_ADDRESS)&(caller) + (n), &(fn), &(callee), #fn, phase)
#define X70_HOOK_CALL(...) X70MOD_SELECT_5(__VA_ARGS__, X70MOD_CALL_5, X70MOD_CALL_4)(__VA_ARGS__)
/* Phase metadata is kept outside the hook ABI and is not loaded. */
struct x70mod_hook_phase {
    const struct x70mod_hook *hook;
    unsigned int phase;
};
#define X70MOD_PHASE_(id, phase) \
    static const struct x70mod_hook_phase X70MOD_CAT(x70mod_phase_, id) \
        __attribute__((section(".x70mod.hook_phases"), used, aligned(X70MOD_ALIGN))) = { \
        &X70MOD_CAT(x70mod_hook_, id), (phase) }
#define X70MOD_WORD_(id, address, value, expected, phase) \
    X70MOD_RECORD_(id, X70MOD_KIND_WORD, address, value, expected, #address); \
    X70MOD_PHASE_(id, phase)
/* The stock word must equal expected. Phase is that of its stock reader. */
#define X70_HOOK_WORD(address, value, expected, phase) \
    X70MOD_WORD_(__COUNTER__, address, value, expected, phase)
/* A literal instruction replacement defaults to the containing unit's phase. */
#define X70MOD_CODE_WORD_3(address, value, expected) \
    X70MOD_RECORD(X70MOD_KIND_WORD, address, value, expected, #address)
#define X70MOD_CODE_WORD_4(address, value, expected, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_WORD, address, value, expected, #address, phase)
#define X70_HOOK_CODE_WORD(...) \
    X70MOD_SELECT_4(__VA_ARGS__, X70MOD_CODE_WORD_4, X70MOD_CODE_WORD_3)(__VA_ARGS__)
/* The same mapped data table can place a field at different byte offsets.
 * Both sites retain stock-symbol relocations. The builder checks the source
 * and selected target words independently; this never selects instructions. */
struct x70mod_word_site {
    const struct x70mod_hook *hook;
    X70MOD_ADDRESS target;
};
#define X70MOD_WORD_AT_(id, source, target, value, expected, phase) \
    X70MOD_RECORD_(id, X70MOD_KIND_WORD, source, value, expected, #source); \
    X70MOD_PHASE_(id, phase); \
    static const struct x70mod_word_site X70MOD_CAT(x70mod_word_site_, id) \
        __attribute__((section(".x70mod.word_sites"), used, aligned(X70MOD_ALIGN))) = { \
        &X70MOD_CAT(x70mod_hook_, id), (X70MOD_ADDRESS)(target)}
#define X70_HOOK_WORD_AT(source, target, value, expected, phase) \
    X70MOD_WORD_AT_(__COUNTER__, source, target, value, expected, phase)
#ifdef __aarch64__
#define X70MOD_PTR_(id, address, fn, expected, phase) \
    X70MOD_RECORD_(id, X70MOD_KIND_PTR, address, &(fn), expected, #fn); \
    X70MOD_PHASE_(id, phase)
#define X70_HOOK_PTR(address, fn, expected, phase) \
    X70MOD_PTR_(__COUNTER__, address, fn, expected, phase)
#else
#define X70_HOOK_PTR(address, fn, expected, phase) X70_HOOK_WORD(address, &(fn), expected, phase)
#endif
/* The word at the address of a stock symbol in the reference X70 image. The builder
 * finds each X70_STOCK_WORD(symbol) use (the symbol is a plain identifier of the
 * target's symbol table), reads the reference word there and defines
 * X70_STOCK_WORD_<symbol> before compiling. X70_TARGET_STOCK_WORD(symbol) is the same
 * symbol's word in the selected target's image. A source hook's expected word uses the
 * reference word; a thunk that replays a displaced instruction uses the target word. */
#define X70_STOCK_WORD(symbol) X70_STOCK_WORD_##symbol
/* The stock word after the one at the symbol, defined with it: the second word a long
 * branch (X70_HOOK_LONG_BRANCH) displaces. */
#define X70_STOCK_WORD_NEXT(symbol) X70_STOCK_WORD_NEXT_##symbol
/* The same symbol's first word in the selected target's image. The builder defines it
 * with X70_STOCK_WORD_<symbol> for every arm32 build; a thunk that replays a displaced
 * entry instruction uses this word, while the hook's expected word stays the source
 * word X70_STOCK_WORD(symbol). */
#define X70_TARGET_STOCK_WORD(symbol) X70_TARGET_STOCK_WORD_##symbol
/* The stock word at address must equal expected; it becomes b thunk. */
#define X70MOD_INSN_3(address, thunk, expected) \
    X70MOD_RECORD(X70MOD_KIND_INSN, address, &(thunk), expected, #thunk)
#define X70MOD_INSN_4(address, thunk, expected, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_INSN, address, &(thunk), expected, #thunk, phase)
#define X70_HOOK_INSN(...) X70MOD_SELECT_4(__VA_ARGS__, X70MOD_INSN_4, X70MOD_INSN_3)(__VA_ARGS__)
/* A whole-function-entry instruction hook whose thunk replays the target's own first
 * word. The X70 word still guards the source site; the paired record names the word
 * the target stores there, which the builder checks against the target image. */
struct x70mod_insn_target {
    const struct x70mod_hook *hook;
    unsigned int word;
};
#define X70MOD_INSN_TARGET_(id, symbol, thunk) \
    X70MOD_RECORD_(id, X70MOD_KIND_INSN, (X70MOD_ADDRESS)&(symbol), &(thunk), \
                   X70_STOCK_WORD(symbol), #thunk); \
    static const struct x70mod_insn_target X70MOD_CAT(x70mod_insn_target_, id) \
        __attribute__((section(".x70mod.insn_targets"), used, aligned(X70MOD_ALIGN))) = { \
        &X70MOD_CAT(x70mod_hook_, id), X70_TARGET_STOCK_WORD(symbol)}
#define X70_HOOK_INSN_TARGET(symbol, thunk) X70MOD_INSN_TARGET_(__COUNTER__, symbol, thunk)
/* A mapped data word hook whose stock word differs between the reference and
 * the selected image. The source addend and expected word come from X70; the
 * target addend and word are checked against the selected image. */
#define X70MOD_WORD_AT_TARGET_(id, source, target, value, expected, target_expected, phase) \
    X70MOD_WORD_AT_(id, source, target, value, expected, phase); \
    static const struct x70mod_insn_target X70MOD_CAT(x70mod_word_target_, id) \
        __attribute__((section(".x70mod.insn_targets"), used, aligned(X70MOD_ALIGN))) = { \
        &X70MOD_CAT(x70mod_hook_, id), (target_expected)}
#define X70_HOOK_WORD_AT_TARGET(source, target, value, expected, target_expected, phase) \
    X70MOD_WORD_AT_TARGET_(__COUNTER__, source, target, value, expected, target_expected, phase)
/* A BL-returning instruction hook at the caller's unique MOVW/MOVT
 * materialization of a data symbol's address. The thunk re-executes that MOVW
 * with the symbol's resolved low half and returns through its own link
 * register, so no body offset is baked into it. */
#define X70MOD_INSN_CALL_3(caller, data, thunk) \
    X70MOD_RECORD(X70MOD_KIND_INSN_CALL, (X70MOD_ADDRESS)&(caller), &(thunk), &(data), #thunk)
#define X70MOD_INSN_CALL_4(caller, data, thunk, phase) \
    X70MOD_CODE_(__COUNTER__, X70MOD_KIND_INSN_CALL, (X70MOD_ADDRESS)&(caller), &(thunk), &(data), #thunk, phase)
#define X70_HOOK_INSN_CALL(...) \
    X70MOD_SELECT_4(__VA_ARGS__, X70MOD_INSN_CALL_4, X70MOD_INSN_CALL_3)(__VA_ARGS__)

/* The two stock words at address (expected, expected_next) become `ldr pc, [pc, #-4]` and
 * the address of thunk: a branch with no range limit. The caller of the macro has
 * to put both displaced words into the thunk (or replace them) and end with a load of
 * pc from a literal holding address + 8. The record pair is planned as a kind 12
 * instruction word and a kind 3 data word, so each is verified against the image. */
#define X70_HOOK_LONG_BRANCH(address, thunk, expected, expected_next) \
    X70MOD_RECORD(X70MOD_KIND_LONG_BRANCH, address, &(thunk), expected, #thunk); \
    X70MOD_RECORD(X70MOD_KIND_WORD, (X70MOD_ADDRESS)(address) + 4, &(thunk), expected_next, #thunk)

/* fn (void fn(void)) undoes what the mod started outside lib/lifetime's
 * helpers (which TEARDOWN stops by itself): the runtime stub's TEARDOWN
 * operation calls every X70_FINI in reverse declaration order, once, before
 * the installer rolls the hooks back and frees the region. Image builds never
 * tear down. See README "Teardown". */
#define X70_FINI(fn) X70MOD_RECORD(X70MOD_KIND_FINI, 0, &(fn), __COUNTER__, #fn)

/* A variable both cores or a DMA engine touch: linked at the uncached alias
 * (0x40000000 | address), loaded in the region. Each use names its own input
 * section, as the compiler does for ordinary variables: the builder moves
 * zero-filled shared storage out of the mod region one section at a time, so
 * an initialized shared variable must not hold a file's zeroed ones back.
 * Only a definition carries it; an extern declaration stays plain. */
#if defined(__APPLE__)
/* Host checks use Mach-O's segment,section spelling. */
#define X70_SHARED __attribute__((section("__DATA,__x70_shared")))
#else
#define X70_SHARED_SECTION_(counter) ".x70mod.shared." #counter
#define X70_SHARED_SECTION(counter) X70_SHARED_SECTION_(counter)
#define X70_SHARED __attribute__((section(X70_SHARED_SECTION(__COUNTER__))))
#endif

/* Read-only data (icon pixels, records) for the target's data-only region: a
 * const object, never code or writable data. `name` gives it its own section
 * (.x70mod.data_region.name), so an unreferenced object is dropped. The SD
 * card builder links it into the data region its target names, else into
 * .rodata; other builders refuse the section. See README "Data region". */
#define X70_DATA_REGION(name) __attribute__((section(".x70mod.data_region." #name)))

/* A zero-initialized writable buffer for the same data region (static or global, no
 * initializer): too large for the executable region, never code. The region file stores
 * it as zeros, so every boot starts it zeroed. A target without a data region links it
 * into .bss. Only SD card builders accept the section. */
#define X70_DATA_REGION_ZERO(name) __attribute__((section(".x70mod.data_region_zero." #name)))

/* A large zero-initialized writable buffer for the target's bulk region (static or global, no
 * initializer), when it declares one: DRAM the SD card does not carry, so the buffer costs no
 * card space or load time. The `bulk-zero` library clears the linked extent in its late-start
 * hook, so a mod that uses this lists the library and reads the buffer only after that hook
 * (the late-start list runs in section-name order; the clear sorts first). A target without a
 * bulk region links it into .bss. Only SD card builders accept the section. */
#ifdef __APPLE__
/* Host checks link Mach-O, which has no such section; the buffer is ordinary .bss. */
#define X70_DATA_REGION_BULK(name)
#else
#define X70_DATA_REGION_BULK(name) __attribute__((section(".x70mod.data_region_bulk." #name)))
#endif

/* A zero-initialized writable buffer that must keep its contents while stock runs (static or
 * global, no initializer), for a target with a bulk region: stock reuses bulk DRAM after boot, so
 * the buffer links into the card-loaded data region (stored as zeros on the card) instead. A target
 * without a bulk region links it exactly as X70_DATA_REGION_BULK. Only SD card builders accept the
 * section. */
#define X70_DATA_REGION_PERSIST(name) __attribute__((section(".x70mod.data_region_persist." #name)))

/* fn is called only by tools (tests, walkthroughs, USB trial tools), never
 * by the image: the link keeps it and its symbol. */
#define X70_TOOL_ENTRY(fn) \
    static const void *const x70mod_tool_entry_##fn \
    __attribute__((used, section(".x70mod.tool_entries"))) = (const void *)&(fn)

#else /* __ASSEMBLER__ */

/* Stock-word literals are C preprocessor tokens in assembly too; the builder
 * defines the per-symbol names from the reference and target images. */
#define X70_STOCK_WORD(symbol) X70_STOCK_WORD_##symbol
#define X70_STOCK_WORD_NEXT(symbol) X70_STOCK_WORD_NEXT_##symbol
#define X70_TARGET_STOCK_WORD(symbol) X70_TARGET_STOCK_WORD_##symbol

.macro x70mod_record kind, address, value, expected, label, phase=0
    .pushsection .x70mod.strings, "a"
.Lx70mod_name\@:
    .asciz "\label"
    .popsection
    .pushsection .x70mod.hooks, "a"
.Lx70mod_hook\@:
#ifdef __aarch64__
    .balign 8
    .word \kind, 0
    .quad \address, \value, \expected, .Lx70mod_name\@
#else
    .balign 4
    .word \kind, \address, \value, \expected, .Lx70mod_name\@
#endif
    .popsection
    .if \phase
    .pushsection .x70mod.hook_phases, "a"
#ifdef __aarch64__
    .balign 8
    .quad .Lx70mod_hook\@
    .word \phase, 0
#else
    .balign 4
    .word .Lx70mod_hook\@, \phase
#endif
    .popsection
    .endif
.endm
.macro x70mod_code_record kind, address, value, expected, label, phase=0
    .if \phase
    x70mod_record \kind, \address, \value, \expected, \label, (0x100 | \phase)
    .else
    x70mod_record \kind, \address, \value, \expected, \label
    .endif
.endm
.macro x70_override name, phase=0
    x70mod_code_record X70MOD_KIND_OVERRIDE, 0, \name, 0, \name, \phase
.endm
.macro x70_hook_bl address, fn, phase=0
    x70mod_code_record X70MOD_KIND_BL, \address, \fn, 0, \fn, \phase
.endm
.macro x70_hook_call caller, callee, n, fn, phase=0
    x70mod_code_record X70MOD_KIND_CALL, \caller + \n, \fn, \callee, \fn, \phase
.endm
.macro x70_hook_b address, fn, phase=0
    x70mod_code_record X70MOD_KIND_B, \address, \fn, 0, \fn, \phase
.endm
.macro x70_hook_word address, value, expected, phase:req
    x70mod_record X70MOD_KIND_WORD, \address, \value, \expected, \address, \phase
.endm
.macro x70_hook_code_word address, value, expected, phase=0
    x70mod_code_record X70MOD_KIND_WORD, \address, \value, \expected, \address, \phase
.endm
.macro x70_hook_ptr address, fn, expected, phase:req
#ifdef __aarch64__
    x70mod_record X70MOD_KIND_PTR, \address, \fn, \expected, \fn, \phase
#else
    x70_hook_word \address, \fn, \expected, \phase
#endif
.endm
.macro x70_hook_insn address, thunk, expected, phase=0
    x70mod_code_record X70MOD_KIND_INSN, \address, \thunk, \expected, \thunk, \phase
.endm
#ifdef __aarch64__
/* Assemble the replay instruction into the expected field of the hook record.
 * Use a single location-independent instruction. */
.macro x70_hook_insn_replay address, thunk, instruction:vararg
    .pushsection .x70mod.strings, "a"
.Lx70mod_replay_name\@:
    .asciz "\thunk"
    .popsection
    .pushsection .x70mod.hooks, "a"
    .balign 8
    .word X70MOD_KIND_INSN, 0
    .quad \address, \thunk
    \instruction
    .word 0
    .quad .Lx70mod_replay_name\@
    .popsection
.endm
#endif
/* X70_HOOK_LONG_BRANCH: the two stock words at address (expected, expected_next) become
 * `ldr pc, [pc, #-4]` and the address of thunk. */
.macro x70_hook_long_branch address, thunk, expected, expected_next
    x70mod_record X70MOD_KIND_LONG_BRANCH, \address, \thunk, \expected, \thunk
    x70mod_record X70MOD_KIND_WORD, (\address + 4), \thunk, \expected_next, \thunk
.endm
.macro x70_hook_insn_target symbol, thunk, expected, target_word, phase=0
    .pushsection .x70mod.strings, "a"
.Lx70mod_insn_name\@:
    .asciz "\thunk"
    .popsection
    .pushsection .x70mod.hooks, "a"
    .balign 4
.Lx70mod_insn_hook\@:
    .word X70MOD_KIND_INSN, \symbol, \thunk, \expected, .Lx70mod_insn_name\@
    .popsection
    .if \phase
    .pushsection .x70mod.hook_phases, "a"
    .balign 4
    .word .Lx70mod_insn_hook\@, (0x100 | \phase)
    .popsection
    .endif
    .pushsection .x70mod.insn_targets, "a"
    .balign 4
.word .Lx70mod_insn_hook\@, \target_word
    .popsection
.endm
.macro x70_fini fn
    x70mod_record X70MOD_KIND_FINI, 0, \fn, \@, \fn
.endm

#endif /* __ASSEMBLER__ */
#endif /* X70MOD_H */
