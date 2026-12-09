/* Cached read view of the still plane (scratch.h).
 *
 * The developed still plane is mapped Normal Non-cacheable, so every CPU read of it is a full bus round trip:
 * reading an L frame costs about a second per effect pass, while writing it back takes 0.04 s. This hangs a
 * read-only, write-back cached alias of the plane's 1 GB region on a free slot of the level-1 translation
 * table, after x70view research/xt5-431/still-multicore.md ("Cached read view, step by step"), which measured
 * reads about 15x faster on an X-T5 4.31. Writes always stay on the stock (non-cacheable) address.
 *
 * Safety: every check that fails leaves the stock tables untouched and the effects read uncached, as before.
 * The alias is read-only and never executable. Only a slot whose valid bit is clear is used, so no TLB entry
 * can exist for it. Each shot re-checks the slot and the firmware's own entries for the plane's 2 MB blocks;
 * any change turns the view off for that shot. RAM only: nothing persists past power-off.
 *
 * Coherency: the D-cache is physically indexed, so a DC CIVAC by either address reaches the alias's lines.
 * fm_plane_read invalidates the lines it is about to read (effects write the plane between passes), and
 * fm_plane_alias_end cleans+invalidates everything read this shot before stock code takes the plane back. */
#include <stdbool.h>
#include <stdint.h>
#include "scratch.h"
#include "trace.h"
#include "fm_target.h"

/* FM_XC_PLANE_ALIAS (fm_target.h): on for the X-T5 4.31, where the view's checks were worked out and measured.
 * Off: there is no cached view; effects read the plane uncached, as with FUJIMOD\NOALIAS.TXT on the X-T5. */
#ifndef FM_XC_PLANE_ALIAS
#define FM_XC_PLANE_ALIAS 1
#endif
#if FM_XC_PLANE_ALIAS

extern volatile uint32_t fm_xc_live;   /* xcape.c: 0 in the emulator (no MMU to alias) */

enum {
    L2_ENTRIES = 512,
    ATTR_NC = 1, ATTR_WB = 2,          /* MAIR indexes: 0x44 non-cacheable, 0xff write-back (camera: 0xff4404) */
};
#define PA_MASK 0x0000fffffffff000ull

/* Status (trace ALIAS a): 0 on; setup failures 1..19 turn it off for this power-on; 20.. are per shot. */
enum {
    AS_ON = 0, AS_EMULATOR = 1, AS_NOT_EL1, AS_TCR, AS_MAIR, AS_ROOT, AS_REGION, AS_L2, AS_NO_SLOT, AS_NO_BLOCKS,
    AS_COPY, AS_VERIFY, AS_SWITCHED_OFF,
    AS_SHOT_RANGE = 20, AS_SHOT_SLOT, AS_SHOT_TABLE, AS_SHOT_BLOCK, AS_SHOT_BAD_PLANE,
};

static uint64_t l2_copy[L2_ENTRIES] __attribute__((aligned(4096)));
static int state;                      /* 0 untried, 1 ready, -1 off until power-off */
static uint64_t region, slot;          /* the plane's 1 GB index and the alias's level-1 slot */
static volatile uint64_t *root;        /* level-1 table (identity-mapped) */
static uint64_t fw_l2, published;      /* firmware's level-2 table for the region; our slot descriptor */
static uint64_t shot_lo, shot_hi;      /* the plane's range this shot */
static volatile uint64_t read_lo, read_hi;
static bool shot_on;
uint32_t fm_alias_status = 0xff, fm_alias_shots, fm_alias_fallbacks;

static uint64_t at_read(uint64_t va)
{
    uint64_t par;
    __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    return par;
}

static uint64_t at_write(uint64_t va)
{
    uint64_t par;
    __asm__ volatile("at s1e1w, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    return par;
}

static void civac(const volatile void *p)
{
    __asm__ volatile("dc civac, %0" ::"r"(p) : "memory");
}

/* The alias entry for a firmware level-2 entry: only Normal NC blocks, made write-back, read-only, never
 * executable, no contiguous hint. Everything else is left invalid. */
static uint64_t transform(uint64_t e)
{
    if ((e & 3) != 1 || ((e >> 2) & 7) != ATTR_NC)
        return 0;
    e = (e & ~(7ull << 2)) | ((uint64_t)ATTR_WB << 2);
    e |= 1ull << 7;                    /* AP[2]: read-only */
    e |= 3ull << 8;                    /* SH: inner shareable, coherent for lanes on every core (smp_pool.c) */
    e |= (1ull << 53) | (1ull << 54);  /* PXN, UXN */
    e &= ~(1ull << 52);                /* contiguous hint */
    return e;
}

volatile uint32_t fm_alias_off;        /* menu.c: FUJIMOD\\NOALIAS.TXT on the card */

static int setup(uint64_t plane)
{
    if (!fm_xc_live)
        return AS_EMULATOR;
    if (fm_alias_off)
        return AS_SWITCHED_OFF;
    uint64_t el, tcr, mair, ttbr;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    if (((el >> 2) & 3) != 1)
        return AS_NOT_EL1;
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr));
    if ((tcr & 63) != 28 || ((tcr >> 14) & 3) != 0)          /* T0SZ 28 (36-bit VA, level-1 start), 4 KB */
        return AS_TCR;
    __asm__ volatile("mrs %0, mair_el1" : "=r"(mair));
    if (((mair >> (8 * ATTR_NC)) & 0xff) != 0x44 || ((mair >> (8 * ATTR_WB)) & 0xff) != 0xff)
        return AS_MAIR;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr));
    uint64_t root_pa = ttbr & PA_MASK, par = at_write(root_pa);
    if ((par & 1) || (par & PA_MASK) != root_pa)              /* identity-mapped and writable */
        return AS_ROOT;
    root = (volatile uint64_t *)(uintptr_t)root_pa;
    region = plane >> 30;
    if (region >= 64 || (root[region] & 3) != 3)              /* a table descriptor */
        return AS_REGION;
    fw_l2 = root[region] & PA_MASK;
    par = at_read(fw_l2);
    if ((par & 1) || (par & PA_MASK) != fw_l2)
        return AS_L2;
    slot = 0;
    for (uint64_t i = 63; i >= 4; --i)
        if (i != region && !(root[i] & 1)) {
            slot = i;
            break;
        }
    if (!slot)
        return AS_NO_SLOT;
    const volatile uint64_t *fw = (const volatile uint64_t *)(uintptr_t)fw_l2;
    unsigned kept = 0;
    for (unsigned k = 0; k < L2_ENTRIES; ++k)
        kept += (l2_copy[k] = transform(fw[k])) != 0;
    if (!kept)
        return AS_NO_BLOCKS;
    for (unsigned k = 0; k < L2_ENTRIES; k += 8)
        civac(&l2_copy[k]);
    __asm__ volatile("dsb sy" ::: "memory");
    par = at_read((uint64_t)(uintptr_t)l2_copy);
    if ((par & 1) || ((par & PA_MASK) & 0xfff))
        return AS_COPY;
    published = (par & PA_MASK) | 3;
    root[slot] = published;                                   /* the slot was invalid: no TLB entry to drop */
    civac(&root[slot]);
    __asm__ volatile("dsb ish\n\tisb" ::: "memory");
    uint64_t alias = (slot << 30) | (plane & 0x3fffffffull);
    uint64_t pa = at_read(alias), pp = at_read(plane);
    if ((pa & 1) || (pp & 1) || (pa & PA_MASK) != (pp & PA_MASK) || (pa >> 56) != 0xff) {
        root[slot] = 0;
        civac(&root[slot]);
        __asm__ volatile("dsb ish\n\ttlbi vmalle1is\n\tdsb ish\n\tisb" ::: "memory");
        return AS_VERIFY;
    }
    return AS_ON;
}

/* This shot's plane still lies in the aliased region, and the firmware's entries for its 2 MB blocks still
 * match our copy (the firmware may remap the region; then the copy would point at the wrong memory). */
static int shot_check(uint64_t lo, uint64_t hi)
{
    if (lo >> 30 != region || (hi - 1) >> 30 != region)
        return AS_SHOT_RANGE;
    if (root[slot] != published)
        return AS_SHOT_SLOT;
    if ((root[region] & 3) != 3 || (root[region] & PA_MASK) != fw_l2)
        return AS_SHOT_TABLE;
    const volatile uint64_t *fw = (const volatile uint64_t *)(uintptr_t)fw_l2;
    for (uint64_t k = (lo & 0x3fffffffull) >> 21; k <= ((hi - 1) & 0x3fffffffull) >> 21; ++k)
        if (!l2_copy[k] || transform(fw[k]) != l2_copy[k])
            return AS_SHOT_BLOCK;
    return AS_ON;
}

void fm_plane_alias_begin(const void *descriptor)
{
    shot_on = false;
    const volatile uint32_t *d = descriptor;
    uint64_t base = d ? (d[2] | (uint64_t)d[3] << 32) : 0;
    uint64_t pitch = d ? d[8] : 0, rows = d ? d[10] : 0;
    if (!base || !pitch || !rows || pitch * rows > (1ull << 30)) {
        fm_trace(FM_EV_ALIAS, AS_SHOT_BAD_PLANE, 0);
        return;
    }
    if (state == 0) {
        int why = setup(base);
        state = why == AS_ON ? 1 : -1;
        fm_alias_status = (uint32_t)why;
        fm_trace(FM_EV_ALIAS_SETUP, (uint32_t)why, (uint32_t)(slot | region << 8));
    }
    if (state != 1)
        return;
    int why = shot_check(base, base + pitch * rows);
    if (why) {
        ++fm_alias_fallbacks;
        fm_trace(FM_EV_ALIAS, (uint32_t)why, 0);
        return;
    }
    shot_lo = base, shot_hi = base + pitch * rows;
    read_lo = shot_lo, read_hi = shot_hi;   /* whole plane: lanes on other cores read it (smp_pool.c) */
    shot_on = true;
    ++fm_alias_shots;
    fm_trace(FM_EV_ALIAS, AS_ON, (uint32_t)slot);
}

const volatile void *fm_plane_alias_of(const volatile void *src, uint32_t bytes)
{
    uint64_t s = (uint64_t)(uintptr_t)src;
    if (!shot_on || s < shot_lo || s + bytes > shot_hi)
        return 0;
    return (const volatile void *)(uintptr_t)((s & 0x3fffffffull) | slot << 30);
}

/* Before stock takes the plane back: clean+invalidate the shot plane's lines, widened to 4 KB pages, by the
 * alias address (a write-back, inner-shareable mapping: the operation reaches every core's cache, which
 * matters once lanes on cores 1-3 read through the view), so no cached copy outlives the shot. */
void fm_plane_alias_end(void)
{
    if (!shot_on)
        return;
    shot_on = false;
    uint64_t lo = read_lo, hi = read_hi;
    if (hi <= lo)
        return;
    for (uint64_t a = lo & ~4095ull; a < ((hi + 4095) & ~4095ull); a += 64)
        civac((const volatile void *)(uintptr_t)((a & 0x3fffffffull) | slot << 30));
    __asm__ volatile("dsb sy" ::: "memory");
    fm_trace(FM_EV_ALIAS_END, (uint32_t)((hi - lo) >> 10), 0);
}
#else  /* !FM_XC_PLANE_ALIAS */
volatile uint32_t fm_alias_off = 1;
uint32_t fm_alias_status = 0xff, fm_alias_shots, fm_alias_fallbacks;

void fm_plane_alias_begin(const void *descriptor)
{
    (void)descriptor;
}

void fm_plane_alias_end(void)
{
}

const volatile void *fm_plane_alias_of(const volatile void *src, uint32_t bytes)
{
    (void)src, (void)bytes;
    return 0;
}
#endif
