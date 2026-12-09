/* OPEN GATE 4K -- the runtime capture-window patch.
 *
 * Ported from x70view/FujiMod (`decomp/mods/xt5-431-payload-runtime/modules/open_gate/`, facts in
 * `firmware/x-t5/4.31/open-gate-facts.json`, schema xp5-open-gate-facts-v1). Every stock word below was
 * re-verified against this repo's xt5-431.elf: 37 of 37 match, 0 mismatched. Their facts file pins
 * firmware_sha256 790d6dee..., the same FWUP0030.DAT this repo targets.
 *
 * WHY THIS WORKS WHEN EVERYTHING ELSE FAILED. Earlier attempts here edited only the ENCODER CANVAS (the
 * geometry tables), which produced a 3:2 container holding 16:9 content -- measured twice, from two
 * directions. The canvas is not the problem; the CAPTURE is 16:9. This patch enlarges the capture:
 *
 *   readout 20 window/active heights  3512/3548/3612/3614 -> +648 (4160 active, 4262 full)
 *   sensor template 8 regs 0x08..0x0b  V start 1690 -> 1042, V count 3560 -> 4208
 *   capture window height              3614 -> 4262
 *   frame timing mode 0x3f (2 tables)  TG active 4048 -> 4560, V blank 1036 -> 388, readout 26010 -> 30600
 *   ISP mode-13 half-res geometry      2*center_y-1 1837 -> 2161, size (3120,1755) -> (3120,2080)
 *   CCDRW 6.2K descriptor movz heights 3510/3512/3548/3612/3614/3629 -> +648
 *   MOVDC lens-distortion call         bl -> mov w0,#0 (identity fallback; fixes the live-view freeze)
 *
 * and shrinks the OUTPUT to a 3:2 that fits:
 *
 *   movie output width [class 9][col 2]  3840 -> 3264   (3264x2160 is ~3:2 after 16-alignment)
 *
 * That decoupling is the whole trick, and it is why the buffer wall that stopped the 6K attempt does not
 * apply here: the capture grows, the encode canvas SHRINKS (9.9 MiB), so no channel has to grow.
 *
 * THE ONE TECHNIQUE WORTH REMEMBERING. `sub_2C384D0` is the function this repo hooked as og_geom.c and
 * measured GA0 -- never called during recording. Six of the words below patch the movz immediates INSIDE
 * that same function. Both observations are true: it runs at mode establishment, before a mod can install
 * a hook, so hooking it is useless -- but patching its immediates works, because those are the values it
 * writes whenever it does run. For code that runs before your hook can install, patch its immediates.
 *
 * SECTION 5. 36 of the 37 words live in 0x028eb000..0x037a6000, which the firmware reloads from internal
 * flash 21.5-25 s after power-on. They are therefore re-checked and re-applied by fm_og4k_poll(), not
 * written once. The display-rect hook is a normal X70 hook (installed by the loader) and only reads a
 * flag, so it survives the reload by itself.
 *
 * SAFETY. Fail-closed in the way this repo requires: every word must hold its stock value (or already be
 * patched) before a single write happens; if any word holds something else, nothing is written and the
 * offending address is recorded. Pages are mapped RWX through the stock mapper before writing. Off means
 * the stock values are written back, so the camera returns to stock behaviour without a power cycle.
 * Nothing touches internal flash. */
#include <stdint.h>
#include <stdbool.h>
#include "x70mod.h"
#include "fm_target.h"
#include "og_words.h"

#define OG_MAPPER ((og_mapper_fn)(uintptr_t)FM_MAPPER_ADDR)
#define OG_DCACHE ((og_cache_fn)(uintptr_t)FM_DCACHE_CLEAN_ADDR)
#define OG_ICACHE ((og_cache_fn)(uintptr_t)FM_ICACHE_SYNC_ADDR)

typedef int (*og_mapper_fn)(uintptr_t address, uint64_t size, unsigned flags);
typedef void (*og_cache_fn)(void);

enum { OG_PAGE = 0x1000, OG_RWX = 7, OG_MAX_PAGES = 16 };

/* movz w<rd>, #<imm16> */
#define MOVZ_W(rd, imm) (0x52800000u | ((uint32_t)(imm) << 5) | (uint32_t)(rd))

struct og_word { uint32_t addr, stock, patched; };

static const struct og_word og4k[] = {
    /* readout 20 full / window / active heights (+648) */
    {0x03381f70u, 0x0e1e1e60u, 0x10a61e60u},   /* full    3614 -> 4262 */
    {0x03381f78u, 0x0e1c1890u, 0x10a41890u},   /* window1 3612 -> 4260 */
    {0x03381f80u, 0x0e1c1878u, 0x10a41878u},   /* window2 3612 -> 4260 */
    {0x03381f88u, 0x0ddc1e48u, 0x10641e48u},   /* window3 3548 -> 4196 */
    {0x03381f90u, 0x0db81860u, 0x10401860u},   /* active  3512 -> 4160 */
    /* sensor template 8 registers 0x08..0x0b: vertical start 1690 -> 1042, row count 3560 -> 4208 */
    {0x037958f4u, 0x0000009au, 0x00000012u},
    {0x037958fcu, 0x00000006u, 0x00000004u},
    {0x03795904u, 0x000000e8u, 0x00000070u},
    {0x0379590cu, 0x0000000du, 0x00000010u},
    /* movie output width [class 9][col 2] (4K HQ 16:9): 3840 -> 3264, i.e. 3:2 at 2160 tall */
    {0x01acef50u, 0x00000f00u, 0x00000cc0u},
    /* CCDRW 6.2K descriptor movz heights, +648 each */
    {0x02c38878u, MOVZ_W(1, 3510), MOVZ_W(1, 4158)},
    {0x02c38898u, MOVZ_W(0, 3512), MOVZ_W(0, 4160)},
    {0x02c388c4u, MOVZ_W(3, 3548), MOVZ_W(3, 4196)},
    {0x02c388ecu, MOVZ_W(6, 3612), MOVZ_W(6, 4260)},
    {0x02c3892cu, MOVZ_W(0, 3614), MOVZ_W(0, 4262)},
    {0x02c38ce4u, MOVZ_W(0, 3510), MOVZ_W(0, 4158)},
    {0x02c38e90u, MOVZ_W(0, 3548), MOVZ_W(0, 4196)},
    {0x02c39010u, MOVZ_W(0, 3510), MOVZ_W(0, 4158)},
    {0x02c39040u, MOVZ_W(0, 3629), MOVZ_W(0, 4277)},
    {0x02c392f8u, MOVZ_W(0, 3510), MOVZ_W(0, 4158)},
    /* MOVDC lens-distortion check: bl -> mov w0,#0 so a non-16:9 frame passes */
    {0x02e83388u, 0x97980023u, MOVZ_W(0, 0)},
    /* readout-20 capture height */
    {0x03381ae8u, 0x00000e1eu, 0x000010a6u},
    /* frame timing, mode 0x3f, both tables: TG active lines / V blanking / readout time */
    {0x036da7a8u, 0x00000fd0u, 0x000011d0u},
    {0x036da7b0u, 0x0000040cu, 0x00000184u},
    {0x036da7b4u, 0x0000659au, 0x00007788u},
    {0x036db428u, 0x00000fd0u, 0x000011d0u},
    {0x036db430u, 0x0000040cu, 0x00000184u},
    {0x036db434u, 0x0000659au, 0x00007788u},
    /* live-view: readout-20 aspect (16,9) -> (3,2) and the 16:9 override's bounds */
    {0x03381f94u, 0x00090010u, 0x00020003u},
    {0x02ec06e4u, 0x51003400u, 0x51003800u},   /* sub w0, w0, #0xd -> #0xe */
    /* The 16:9 override. Stock is `cmp w0, #3` + `b.hi`, so after our `sub #0xe` the forced set is
     * 0xe..0x10 -- which includes 0xf (6.2K), so 6.2K live view was letterboxed by this code no matter
     * what the rect hook answered. `tst w0, #0xfffffffd` + `b.ne` forces only (w0 - 0xe) == 0 or 2, i.e.
     * codes 0xe (4K) and 0x10, freeing 0xd (4K HQ) and 0xf (6.2K). x70view dca8c2f3 (open_gate_6k_lv),
     * on yannickpulver's 4K HQ pattern. */
    {0x02ec06e8u, 0x71000c1fu, 0x721e781fu},   /* cmp w0,#3 -> tst w0, #0xfffffffd */
    {0x02ec06ecu, 0x540000a8u, 0x540000a1u},   /* b.hi -> b.ne */
    /* ISP mode-13 half-resolution geometry: fixes the ~40-50 px REC downward shift and the top bar */
    {0x0378d90cu, 0x03e8072du, 0x03e80871u},   /* 2*center_y-1: 1837 -> 2161 */
    {0x0378d910u, 0x06db0c30u, 0x08200c30u},   /* (w,h): (3120,1755) -> (3120,2080) */
    /* 4K HQ standby readout rows, pairs 235 (24p) and 236 (23.98p) */
    {0x03393958u, 0x000000ddu, 0x000000d5u},
    {0x0339395cu, 0x000000ddu, 0x000000d5u},
    {0x03393960u, 0x000000deu, 0x000000d6u},
    {0x03393964u, 0x000000deu, 0x000000d6u},
    /* 4K HQ standby readout rows, pairs 233 (25p) and 234 (29.97p): the other half of the frame rates.
     * Without these, open gate's live view only expands at 24p and 23.98p -- 25p and 29.97p stayed on
     * readout 22 (16:9). Same pattern as 24p/23.98p: standby row = record row + 8, same fps code, same
     * sensor mode 0x3f. Rows 211/212 resolve to readout 20, like 213/214. x70view open_gate_lv_25_30,
     * which his README lists as untested; the row arithmetic is verified in this image. */
    {0x03393948u, 0x000000dbu, 0x000000d3u},   /* pair 233 slot 0: 219 -> 211 */
    {0x0339394cu, 0x000000dbu, 0x000000d3u},   /* pair 233 slot 1 */
    {0x03393950u, 0x000000dcu, 0x000000d4u},   /* pair 234 slot 0: 220 -> 212 */
    {0x03393954u, 0x000000dcu, 0x000000d4u},   /* pair 234 slot 1 */
    /* 6.2K standby readout rows, pairs 157-160 (29.97 / 25 / 24 / 23.98p), both slots: rows 219-222
     * (readout 22, 16:9) -> the 6.2K record rows 207-210 (readout 20, the enlarged 3:2 window; same fps
     * codes 8 / 6 / 5 / 5). This is the pair set the 4K HQ words above do not cover, and the reason 6.2K
     * standby stayed 16:9: the live-view buffer is sized from the ACTIVE ROW's readout aspect, so a
     * standby row on readout 22 can only be 16:9. Pairs 150-156 already name 207-210, and ISP entry 13
     * already serves them, so nothing else has to move. */
    {0x033936e8u, 0x000000dbu, 0x000000cfu},   /* pair 157 slot 0: 219 -> 207 */
    {0x033936ecu, 0x000000dbu, 0x000000cfu},   /* pair 157 slot 1 */
    {0x033936f0u, 0x000000dcu, 0x000000d0u},   /* pair 158 slot 0: 220 -> 208 */
    {0x033936f4u, 0x000000dcu, 0x000000d0u},   /* pair 158 slot 1 */
    {0x033936f8u, 0x000000ddu, 0x000000d1u},   /* pair 159 slot 0: 221 -> 209 */
    {0x033936fcu, 0x000000ddu, 0x000000d1u},   /* pair 159 slot 1 */
    {0x03393700u, 0x000000deu, 0x000000d2u},   /* pair 160 slot 0: 222 -> 210 */
    {0x03393704u, 0x000000deu, 0x000000d2u},   /* pair 160 slot 1 */
    /* ---- OPEN GATE 6K: the last word, written only while that option is on (fm_og6k_on) ----
     * The 6.2K movie size cell is the CONTAINER, and the 37 words above make the CAPTURE taller (6.2K's
     * drive rows 207-210 already use readout 20). Its height stays 3510, so stock 6.2K is a 6240x3510
     * container holding the taller capture -- 16:9 with the extra rows cropped. This is
     * qword_1ACF188 + 10*32 + 2*4 = [class 10][col 2], the height of the 6.2K row, 3510 -> 4160, so the
     * container is 6240x4160: 3:2 natively, no canvas shrink needed. It lives in the same PT_LOAD segment
     * as the 4K width word (0x1ACEF50), which is not the segment the firmware reloads, so it needs no
     * re-apply of its own. */
    {0x01acf2d0u, 0x00000db6u, 0x00001040u},   /* 6.2K container height 3510 -> 4160 */
};
enum { OG_BASE = 50 };                                    /* the words OPEN GATE always writes */
enum { OG_COUNT = (unsigned)(sizeof og4k / sizeof og4k[0]) };
_Static_assert(sizeof og4k / sizeof og4k[0] == 51,
               "50 open-gate words (incl. the 6.2K live-view set and both 4K HQ frame-rate halves) "
               "+ the 6.2K height cell");

/* Stock words the live-view path depends on. If any differs from 4.31, refuse to override. */
static const struct og_word og_lv_stock[] = {
    {0x015778a0u, 0xaa0003e3u, 0xaa0003e3u},  /* mov x3, x0 */
    {0x02ebdad0u, 0x90002622u, 0x90002622u},  /* adrp x2, #0x3381000 */
    {0x02ec06dcu, 0x7100241fu, 0x7100241fu},  /* cmp w0, #9 */
};

volatile uint32_t fm_og4k_on;
volatile uint32_t fm_og6k_on;
volatile uint32_t fm_og4k_applied;
volatile uint32_t fm_og4k_reinstalls;
volatile uint32_t fm_og4k_fault_site, fm_og4k_fault_word;
volatile uint32_t fm_og4k_lv_calls, fm_og4k_lv_overrides;

/* How many words the current options actually want: the 37 base words, plus the 6.2K height cell when
 * OPEN GATE 6K is on. Reverting always covers all 38 -- writing a stock value over a stock value is a
 * no-op, and it means turning 6K off restores the 6.2K container even if the base table is being undone
 * in the same pass. */
static unsigned og_active(int on)
{
    /* The 6.2K container cell is always part of open gate: without it 6.2K would hold a 16:9 capture in a
     * 3510-row container. There is one feature here, not two, so there is one switch. */
    return on ? OG_COUNT : OG_BASE;
}

/* Write the active entries to their patched (on) or stock (off) value. Fail-closed: if any word holds
 * something other than its stock or patched value, nothing is written. */
static int og_apply(int on)
{
    uint32_t want[OG_COUNT];
    unsigned n, active = og_active(on);

    /* Every entry gets a target: patched for the active ones, stock for the rest, so an inactive option is
     * actively reverted rather than merely skipped. */
    for (n = 0; n < OG_COUNT; ++n) {
        want[n] = on && n < active ? og4k[n].patched : og4k[n].stock;
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og4k[n].addr;
        if (now != og4k[n].stock && now != og4k[n].patched) {
            fm_og4k_fault_site = og4k[n].addr;
            fm_og4k_fault_word = now;
            return 0;                         /* a foreign value: refuse the whole table */
        }
    }
    fm_og4k_fault_site = 0;
    fm_og4k_fault_word = 0;

    /* Anything to do? */
    unsigned todo = 0;
    for (n = 0; n < OG_COUNT; ++n)
        if (*(const volatile uint32_t *)(uintptr_t)og4k[n].addr != want[n])
            ++todo;
    if (!todo) {
        fm_og4k_applied = on ? active : 0;
        return 1;
    }

    /* Map every distinct page RWX before the first write. */
    uintptr_t mapped[OG_MAX_PAGES];
    unsigned nmapped = 0;
    for (n = 0; n < OG_COUNT; ++n) {
        if (*(const volatile uint32_t *)(uintptr_t)og4k[n].addr == want[n])
            continue;
        uintptr_t page = (uintptr_t)og4k[n].addr & ~(uintptr_t)(OG_PAGE - 1);
        unsigned seen = 0;
        for (unsigned j = 0; j < nmapped; ++j)
            if (mapped[j] == page) { seen = 1; break; }
        if (seen)
            continue;
        if (nmapped >= OG_MAX_PAGES || OG_MAPPER(page, OG_PAGE, OG_RWX))
            return 0;
        mapped[nmapped++] = page;
    }

    for (n = 0; n < OG_COUNT; ++n) {
        volatile uint32_t *site = (volatile uint32_t *)(uintptr_t)og4k[n].addr;
        if (*site != want[n])
            *site = want[n];
    }
    OG_DCACHE();                              /* the words are data; code words need I-cache too */
    OG_ICACHE();

    /* Verify before claiming success. */
    unsigned ok = 0;
    for (n = 0; n < OG_COUNT; ++n)
        if (*(const volatile uint32_t *)(uintptr_t)og4k[n].addr == want[n])
            ++ok;
    fm_og4k_applied = ok;
    return ok == OG_COUNT;
}

/* MODS: OPEN GATE changes only outside MOVIE. The words set the sensor readout, frame timing and ISP
 * geometry that movie mode is built from; changing them under a running movie stream (turning OPEN GATE
 * off in 4K HQ) left the camera stuck with the green lamp blinking until a battery pull (camera test
 * 2026-12-09). So a change made in MOVIE is held (og_want) and written by fm_og4k_poll once the camera is
 * out of MOVIE; the next time it enters MOVIE the mode is set up from the new words. The re-apply after
 * the section 5 reload waits the same way. The shooting-screen label follows the words (og_label.c). */
int fm_og_label_set(int on);
static volatile uint32_t og_want;              /* the OPEN GATE row: 1 on */
volatile uint32_t fm_og_deferred;              /* changes held while in MOVIE (for DIAG) */
static int in_movie(void)
{
    return *(const volatile uint8_t *)(uintptr_t)FM_MOVIE_FLAG_ADDR == 1;
}
static int og_set_now(int on);

/* ---- OPEN GATE playback: the player's two size tables (og_play_apply) --------------------------
 * Without this the camera answers "READ ERROR" on an open gate clip: the player's clip check
 * 0x56dde3c returns 2 when the clip's w x h is not a row of the play size table, and 0x56dcfe0 picks
 * the picture box from the movie class table. Both tables are in the lazy UI stream at 0x4e70000, i.e.
 * SECTION 6 -- not in ffboot.bin, so the stock words below are his (x70view open_gate_playback) and
 * cannot be re-derived here. That is exactly why this is its own table: og_apply refuses the WHOLE
 * table on one foreign word, and four unverifiable section-6 words must not be able to disable open
 * gate. A mismatch here only loses playback, and fm_og_play_fault_site names the word.
 *
 *   0x57dbee0 play size table, 8-byte rows {s16 w, s16 h, u32 code}, scanned by 0x56ea8d0
 *     row 1  320x240 code 1 -> 3264x2160 code 9   (no X-T5 movie is 320x240; code 9 is 3840x2160's)
 *   0x57dafd0 movie class table, 12-byte rows {s16 w, s16 h, u32 class, u32 aspect 16.16}
 *     row 4  320x112 class 1 -> 3264x2160 class 6  (the 4K class; aspect stays 0, so the picture box is
 *             the clip's own w x h rather than a 16:9 box)
 * 3264x2160 is this build's 4K HQ output. 6240x4160 (6.2K) is still refused: it would need a spare row
 * in the same table and the table cannot be read without a camera. */
enum { OG_PLAY_COUNT = 4 };
static const struct og_word og_play[OG_PLAY_COUNT] = {
    {0x057dbee8u, 0x00f00140u, 0x08700cc0u},   /* play row 1: 320x240  -> 3264x2160 */
    {0x057dbeecu, 0x00000001u, 0x00000009u},   /* play row 1: code 1   -> code 9 */
    {0x057db000u, 0x00700140u, 0x08700cc0u},   /* class row 4: 320x112 -> 3264x2160 */
    {0x057db004u, 0x00000001u, 0x00000006u},   /* class row 4: class 1 -> class 6 */
};
volatile uint32_t fm_og_play_applied, fm_og_play_fault_site, fm_og_play_fault_word;

/* Same fail-closed rule, own fault record, own pages. Never returns anything the caller acts on. */
static void og_play_apply(int on)
{
    uint32_t want[OG_PLAY_COUNT];
    unsigned n;

    for (n = 0; n < OG_PLAY_COUNT; ++n) {
        want[n] = on ? og_play[n].patched : og_play[n].stock;
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_play[n].addr;
        if (now != og_play[n].stock && now != og_play[n].patched) {
            fm_og_play_fault_site = og_play[n].addr;   /* nothing written; open gate is unaffected */
            fm_og_play_fault_word = now;
            fm_og_play_applied = 0;
            return;
        }
    }
    fm_og_play_fault_site = 0;
    fm_og_play_fault_word = 0;

    unsigned todo = 0;
    for (n = 0; n < OG_PLAY_COUNT; ++n)
        if (*(const volatile uint32_t *)(uintptr_t)og_play[n].addr != want[n])
            ++todo;
    if (!todo) {
        fm_og_play_applied = on ? OG_PLAY_COUNT : 0;
        return;
    }

    /* The tables are read by the UI task, so map their pages RWX and flush the D-cache (data, no
     * I-cache needed). One page covers all four words: 0x57dbxxx and 0x57daxxx are different pages. */
    uintptr_t pages[2];
    unsigned npages = 0;
    for (n = 0; n < OG_PLAY_COUNT; ++n) {
        uintptr_t page = (uintptr_t)og_play[n].addr & ~(uintptr_t)(OG_PAGE - 1);
        unsigned seen = 0;
        for (unsigned j = 0; j < npages; ++j)
            if (pages[j] == page) { seen = 1; break; }
        if (!seen && npages < 2)
            pages[npages++] = page;
    }
    for (n = 0; n < npages; ++n)
        if (OG_MAPPER(pages[n], OG_PAGE, OG_RWX))
            return;

    for (n = 0; n < OG_PLAY_COUNT; ++n) {
        volatile uint32_t *site = (volatile uint32_t *)(uintptr_t)og_play[n].addr;
        if (*site != want[n])
            *site = want[n];
    }
    OG_DCACHE();

    unsigned ok = 0;
    for (n = 0; n < OG_PLAY_COUNT; ++n)
        if (*(const volatile uint32_t *)(uintptr_t)og_play[n].addr == want[n])
            ++ok;
    fm_og_play_applied = on ? ok : 0;         /* a revert leaves nothing patched, whatever it verified */
}

int fm_og4k_set(int on)
{
    og_want = on ? 1u : 0u;
    if (og_want == fm_og4k_on) {
        fm_og_label_set((int)fm_og4k_on);
        return 1;
    }
    if (in_movie()) {
        ++fm_og_deferred;
        return 1;                             /* fm_og4k_poll writes it once out of MOVIE */
    }
    int ok = og_set_now((int)og_want);
    fm_og_label_set((int)fm_og4k_on);
    if (!ok)
        og_want = fm_og4k_on;                 /* refused (a foreign word): no retry every poll */
    return ok;
}

static int og_set_now(int on)
{
    if (on) {
        /* The display-rect hook calls three stock helpers. If any is not the 4.31 word, refuse: the hook
         * would otherwise branch into the wrong place. Nothing is written in that case. */
        for (unsigned n = 0; n < sizeof og_lv_stock / sizeof og_lv_stock[0]; ++n) {
            uint32_t now = *(const volatile uint32_t *)(uintptr_t)og_lv_stock[n].addr;
            if (now != og_lv_stock[n].stock) {
                fm_og4k_fault_site = og_lv_stock[n].addr;
                fm_og4k_fault_word = now;
                return 0;
            }
        }
    }
    int ok = og_apply(on ? 1 : 0);
    fm_og4k_on = ok && on ? 1u : 0u;
    /* One feature, one switch: the 6.2K cell and the 6.2K label belong to open gate, not to a second
     * option. fm_og6k_on stays as the flag the rect hook and the label read, always mirroring this. */
    fm_og6k_on = fm_og4k_on;
    if (!on)
        fm_og4k_applied = 0;
    og_play_apply(on);                        /* independent table: its refusal never disables open gate */
    return ok;
}

/* The 6.2K container cell is part of open gate now, so there is no separate setter. */

void fm_og4k_poll(void)
{
    if (og_want != fm_og4k_on) {              /* a change held while in MOVIE */
        if (!in_movie())
            fm_og4k_set((int)og_want);
        return;
    }
    if (!fm_og4k_on)
        return;
    /* A section-5 reload reverts its words behind our back, so fm_og4k_applied cannot be trusted here --
     * it is a record of the last apply, not of the current state. Check a sentinel word first: the active
     * readout height (0x03381f90) is in section 5 and is written in the same pass as the rest, so if it is
     * still patched the table is whole. That keeps the common case to one read on a path that runs on every
     * menu lookup and every key event. */
    if (*(const volatile uint32_t *)(uintptr_t)0x03381f90u == 0x10401860u) {
        fm_og4k_applied = og_active(1);       /* the 6.2K cell shares the 4K width word's segment, which
                                               * the reload never touches, so one sentinel covers both */
        return;
    }
    if (in_movie())
        return;                               /* not under a running movie stream: after it */
    if (og_apply(1))
        ++fm_og4k_reinstalls;                 /* the reload reverted them; put them back */
    else
        fm_og4k_applied = 0;
    og_play_apply(1);                         /* the lazy UI stream reloads with section 5/6 too */
}

/* ---- live-view display rect ---------------------------------------------------------------- */
/* The stock display-rect lookup (0x015778a0) is asked for a 16:9 layout rect; this replaces the call and
 * answers 3:2 (column 1) when open gate is on and the active live-view row really resolves to a 3:2
 * readout. Otherwise it calls the stock lookup, so behaviour is unchanged whenever the feature is off.
 * The hook itself is installed by the loader and never removed.
 *
 * WHY THIS IS C AND NOT THE ASM IT WAS. The assembly version worked for 4K HQ and did nothing for 6.2K,
 * and there was no way to see which of its six conditions declined -- the camera is the only place it
 * runs. This records every input it saw and the branch it took, so a mode that does not
 * behave can be explained from the card instead of by guesswork. Same decisions, same order. */
#define OG_RECT_SITE  0x01534674u
#define OG_RECT_STOCK 0x94010c8bu             /* bl 0x015778a0 */
#define OG_RECT_ORIG  0x015778a0u
#define OG_MOVIE_FLAG 0x04ab717cu             /* 1 while in MOVIE */
#define OG_MOVIE_PROF 0x04ab70a0u             /* 0x0d = 4K HQ */
#define OG_LV_ROW     0x04ba0f78u             /* live-view row index; <= 282 is the 4K HQ band */
#define OG_ROW_FN     0x02ebdad0u            /* row -> readout; the old asm hardcoded this address, and the
                                              * #define said 0x02ebdad (a nibble short), so the C port has
                                              * to spell it out */
#define OG_ASPECT_FN  0x02ec06dcu
#define OG_SENTINEL   0x03381f90u             /* active readout height, section 5 */
#define OG_SENTINEL_W 0x10401860u             /* ...its patched value */
#define OG_DRIVE_ROWS 282u
#define OG_PROF_4KHQ  0x0du                   /* 4K HQ: the movie size code the stock aspect call expects */
#define OG_PROF_6K    0x0fu                   /* MOVIE 6.2K */
#define OG_COLUMN_3_2 1u
/* The two columns the stock picker returns for a (9, 16) request. They name two DIFFERENT buffers:
 *   2 = 16:9 masked onto the 960x640 plane (standby, driver not running)
 *   6 = the 16:9 image at y = 50 on the 960x540 plane (driver running, i.e. recording)
 * Answering column 1 (the 3:2 rect) is only correct once the buffer is the 960x640 one. On the 960x540
 * buffer it is the 1.19x stretch, and the buffer follows the row a few frames late -- so column 6 is
 * overridden only after the same row has resolved 3:2 for OG_LV_SETTLE frames in a row. That wait is the
 * difference between a clean switch and a visible one (his measurement: 4 display commits without it). */
#define OG_COLUMN_16_9_ON_3_2 2u
#define OG_COLUMN_16_9_ON_16_9 6u
#define OG_LV_SETTLE 64u

/* What the last rect lookup saw, and which condition stopped it (0 = it overrode). */
__attribute__((used)) volatile uint32_t fm_og_lv_sentinel, fm_og_lv_flag, fm_og_lv_prof, fm_og_lv_row,
    fm_og_lv_req0, fm_og_lv_req1, fm_og_lv_ra0, fm_og_lv_ra1, fm_og_lv_rb0, fm_og_lv_rb1,
    fm_og_lv_reason, fm_og_lv_6k, fm_og_lv_dumps, fm_og_lv_stock_col, fm_og_lv_seen;
static volatile uint32_t lv_row = OG_DRIVE_ROWS, lv_seen;

typedef uint32_t (*og_rect_fn)(const uint16_t *, uint32_t, uint32_t);

/* No diagnostics file. An earlier version wrote OGLV.BIN from this hook, then from the menu lookup, and
 * both froze the camera: blocking SD I/O anywhere near the render path is not acceptable here. What is
 * left is the feature. The fm_og_lv_* globals are plain stores kept for a debugger; nothing writes them
 * out. */

__attribute__((used)) uint32_t fm_og4k_rect(const uint16_t *aspect, uint32_t w1, uint32_t w2)
{
    og_rect_fn stock = (og_rect_fn)OG_RECT_ORIG;
    uint32_t row;

    ++fm_og4k_lv_calls;
    fm_og_lv_sentinel = *(const volatile uint32_t *)(uintptr_t)OG_SENTINEL;
    fm_og_lv_flag = *(const volatile uint8_t *)(uintptr_t)OG_MOVIE_FLAG;
    fm_og_lv_prof = *(const volatile uint32_t *)(uintptr_t)OG_MOVIE_PROF;
    fm_og_lv_row = *(const volatile uint32_t *)(uintptr_t)OG_LV_ROW;
    fm_og_lv_req0 = aspect[0];
    fm_og_lv_req1 = aspect[1];
    fm_og_lv_6k = fm_og6k_on;

    /* Same six gates, in the same order, as the version that ran on the camera for weeks: every one of
     * them falls through to the stock lookup. Nothing here may call into stock twice or write a file. */
    if (fm_og_lv_sentinel != OG_SENTINEL_W)
        return fm_og_lv_reason = 1, stock(aspect, w1, w2);
    if (fm_og_lv_flag != 1)
        return fm_og_lv_reason = 2, stock(aspect, w1, w2);
    /* 4K HQ and 6.2K. Both now run a 3:2 readout row in standby as well as REC: the 4K HQ pairs 235/236
     * and the 6.2K pairs 157-160 are moved onto the record rows, so the live-view buffer is sized 960x640
     * from the row's readout aspect. (Before the 6.2K pair words, that buffer stayed 960x540 and this rect
     * could only stretch into it -- measured on camera: standby 16:9, recording 1.19x.) Any other size is
     * left to stock. */
    if (fm_og_lv_prof != OG_PROF_4KHQ && fm_og_lv_prof != OG_PROF_6K)
        return fm_og_lv_reason = 3, stock(aspect, w1, w2);
    if (aspect[0] != 9 || aspect[1] != 16)
        return fm_og_lv_reason = 4, stock(aspect, w1, w2);
    row = fm_og_lv_row;
    if (row >= OG_DRIVE_ROWS)
        return fm_og_lv_reason = 5, stock(aspect, w1, w2);

    /* The row's readout under the constant 0x0d, exactly as the working version called it. This is not
     * the movie profile: passing the live profile instead is what stopped 6.2K expanding at all. */
    uint16_t ra[2] = {0, 0};
    ((void (*)(uint32_t, uint16_t *))OG_ROW_FN)(row, ra);
    fm_og_lv_ra0 = ra[0];
    fm_og_lv_ra1 = ra[1];
    ((void (*)(uint32_t, uint16_t *))OG_ASPECT_FN)(OG_PROF_4KHQ, ra);
    fm_og_lv_rb0 = ra[0];
    fm_og_lv_rb1 = ra[1];
    if (ra[0] != 2 || ra[1] != 3) {
        lv_row = OG_DRIVE_ROWS;               /* not 3:2: the next 3:2 row starts the wait over */
        return fm_og_lv_reason = 6, stock(aspect, w1, w2);
    }

    /* Which plane the stock picker would have chosen for a (9, 16) request, without calling it: column 2
     * when the driver is idle (the 960x640 plane) and column 6 when it is running (the 960x540 plane, y =
     * 50). Answering column 1 is right for the first and the 1.19x stretch for the second, and the buffer
     * follows the row a few frames late -- so column 6 waits for OG_LV_SETTLE frames on the same row. */
    if (lv_row != row) {
        lv_row = row;
        lv_seen = 0;
    }
    if (lv_seen < OG_LV_SETTLE)
        ++lv_seen;

    if (w2 == 0 && w1 != 2) {                 /* standby plane: already 960x640 */
        ++fm_og4k_lv_overrides;
        fm_og_lv_reason = 0;
        return OG_COLUMN_3_2;
    }
    if (lv_seen < OG_LV_SETTLE)
        return fm_og_lv_reason = 8, stock(aspect, w1, w2);
    ++fm_og4k_lv_overrides;
    fm_og_lv_reason = 0;
    return OG_COLUMN_3_2;
}

X70_HOOK_BL(OG_RECT_SITE, fm_og4k_rect);
