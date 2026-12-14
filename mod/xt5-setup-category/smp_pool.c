/* Row passes on all four cores (smp_pool.h), after x70view research/xt5-431/still-multicore.md, which ran
 * the same design on an X-T5 4.31 (three ThreadX workers at priority 14, 16-row chunks from a shared
 * counter; about 3x faster effects, byte-identical pixels). Changes from that note's pool:
 *
 *  - The wait for workers has a time limit (FM_SMP_WAIT_MS). A worker still busy then is left out of later
 *    passes until it reports done; the shot goes on. The note's pool waited without limit.
 *  - The chunk counter carries a pass number in its high half, so a late worker can never take a chunk of
 *    a later pass with the old pass's function and argument.
 *  - Worker stacks and row buffers come from the firmware heap (malloc 0x15e1c58) once, because the mod
 *    region has about 33 KB left; the block must translate as write-back cacheable and writable, or the
 *    pool stays off.
 *
 * Firmware entry points (4.31, checked by their first instruction before use):
 *   0x442a0 tx_thread_create(tcb, name, entry, input, stack, size, prio, preempt, slice, auto_start)
 *   0x454b4 tx_thread_smp_core_exclude(tcb, map)   0x450dc tx_thread_resume(tcb)
 *   0x43a28 tx_semaphore_create(sem, name, count)  0x43bd0 tx_semaphore_get(sem, wait ticks)
 *   0x43eb8 tx_semaphore_put(sem)                  0x15e1c58 malloc(bytes)
 *   0x5eae8 _tx_thread_system_state[4] (0xf0f0f0f0: core not started; 0 on a thread) */
#include <stdbool.h>
#include <stdint.h>
#include "scratch.h"
#include "smp_pool.h"
#include "trace.h"
#include "fm_target.h"

/* FM_XC_SMP_POOL (fm_target.h): on for the X-T5 4.31, whose ThreadX entry points and heap are named below.
 * Off: every pass runs on the still task alone, in order, as with FUJIMOD\NOSMP.TXT on the X-T5. One row
 * buffer per lane is reported, so MATTE also runs each phase as one band (no band split, whose extra row
 * reads only pay off on a cached plane). */
#ifndef FM_XC_SMP_POOL
#define FM_XC_SMP_POOL 1
#endif
#if FM_XC_SMP_POOL

extern volatile uint32_t fm_xc_live;     /* xcape.c: 0 in the emulator */
extern uint64_t fm_clock_hz;          /* datestamp.c */

volatile uint32_t fm_smp_off, fm_smp_emulate;
volatile uint64_t fm_smp_emu_rows;

enum {
    WORKERS = 3,
    STACK_BYTES = 8192,
    LANE_ROWS = 3,
    FM_SMP_WAIT_MS = 500,
    SPIN_US = 2000,                                      /* spin this long for a worker before sleeping ticks */
    /* setup status (SMP_SETUP a): 0 on */
    SS_ON = 0, SS_EMULATOR, SS_SWITCHED_OFF, SS_NOT_EL1, SS_NOT_CORE0, SS_ENTRY, SS_NOT_THREAD, SS_HEAP,
    SS_HEAP_ATTR, SS_NO_WORKERS,
};

#define SYS_STATE ((const volatile uint32_t *)0x5eae8ul)
typedef uint32_t (*thread_create_fn)(void *, const char *, void (*)(uint32_t), uint32_t, void *, uint32_t,
                                     uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint32_t (*core_exclude_fn)(void *, uint32_t);
typedef uint32_t (*thread_resume_fn)(void *);
typedef uint32_t (*sem_create_fn)(void *, const char *, uint32_t);
typedef uint32_t (*sem_get_fn)(void *, uint32_t);
typedef uint32_t (*sem_put_fn)(void *);
typedef void *(*malloc_fn)(uint64_t);
#define THREAD_CREATE ((thread_create_fn)0x442a0ul)
#define CORE_EXCLUDE ((core_exclude_fn)0x454b4ul)
#define THREAD_RESUME ((thread_resume_fn)0x450dcul)
#define SEM_CREATE ((sem_create_fn)0x43a28ul)
#define SEM_GET ((sem_get_fn)0x43bd0ul)
#define SEM_PUT ((sem_put_fn)0x43eb8ul)
#define MALLOC ((malloc_fn)(uintptr_t)FM_MALLOC_ADDR)

static const struct { uintptr_t at; uint32_t first, second; } entries[] = {
    {0x442a0, 0xa9ba7bfd, 0x910003fd}, {0x454b4, 0xa9bd7bfd, 0x910003fd}, {0x450dc, 0xa9bd7bfd, 0x910003fd},
    {0x43a28, 0xa9bd7bfd, 0x910003fd}, {0x43bd0, 0xa9bd7bfd, 0x910003fd}, {0x43eb8, 0xa9bd7bfd, 0x910003fd},
    {FM_MALLOC_ADDR, FM_MALLOC_WORD0, FM_MALLOC_WORD1},
};

static uint8_t tcb[WORKERS][0x160] __attribute__((aligned(64)));
static uint8_t wake_sem[WORKERS][0x40] __attribute__((aligned(64)));
static uint8_t done_sem[WORKERS][0x40] __attribute__((aligned(64)));
static uint8_t *lane_row[FM_SMP_LANES];                 /* 1..3: heap rows (rows_per_lane of them) */
static uint32_t rows_per_lane;
static volatile uint32_t w_state[WORKERS];               /* 0 idle, 1 pinged, 2 working, 3 done */
static uint32_t live_mask, late_mask;                    /* bit i: worker i (core i + 1) usable / overdue */
static int pool_state;                                   /* 0 untried, 1 on, -1 off until power-off */
uint32_t fm_smp_status = 0xff, fm_smp_passes, fm_smp_late;

/* the pass being run: published before the workers are pinged */
static uint32_t job_pass;
static struct { fm_smp_fn fn; void *arg; uint32_t total, chunk, pass; } w_job[WORKERS];   /* set before each ping */
static volatile uint64_t job_ctr;                        /* pass << 32 | next first row */
static volatile uint32_t lane_chunks[FM_SMP_LANES];

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static uint64_t at_par(uintptr_t va, int write)
{
    uint64_t par;
    if (write)
        __asm__ volatile("at s1e1w, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    else
        __asm__ volatile("at s1e1r, %1\n\tisb\n\tmrs %0, par_el1" : "=r"(par) : "r"(va) : "memory");
    return par;
}

/* Chunks of pass `pass` until none are left or a later pass has started. */
static uint32_t run_chunks(uint32_t lane, uint32_t pass, fm_smp_fn fn, void *arg, uint32_t total, uint32_t chunk)
{
    uint32_t done = 0;
    for (;;) {
        uint64_t v = job_ctr;
        if ((uint32_t)(v >> 32) != pass || (uint32_t)v >= total)
            break;
        if (!__atomic_compare_exchange_n(&job_ctr, &v, v + chunk, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;
        uint32_t first = (uint32_t)v, count = total - first < chunk ? total - first : chunk;
        fn(lane, first, count, arg);
        ++done;
    }
    return done;
}

static void worker(uint32_t idx)
{
    for (;;) {
        if (SEM_GET(wake_sem[idx], 0xffffffffu) != 0)
            continue;
        uint32_t expected = 1;
        if (!__atomic_compare_exchange_n(&w_state[idx], &expected, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;                                     /* canceled before it started */
        /* the pass this worker was pinged for: if the still task gave up waiting and started another
         * pass, the counter's pass number no longer matches and no chunk is taken */
        lane_chunks[idx + 1] += run_chunks(idx + 1, w_job[idx].pass, w_job[idx].fn, w_job[idx].arg,
                                           w_job[idx].total, w_job[idx].chunk);
        __asm__ volatile("dsb ish" ::: "memory");
        __atomic_store_n(&w_state[idx], 3, __ATOMIC_RELEASE);
        SEM_PUT(done_sem[idx]);
    }
}

static int setup(void)
{
    if (!fm_xc_live)
        return SS_EMULATOR;
    if (fm_smp_off)
        return SS_SWITCHED_OFF;
    uint64_t el, mpidr;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
    if (((el >> 2) & 3) != 1)
        return SS_NOT_EL1;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    if (mpidr & 0xff)
        return SS_NOT_CORE0;
    for (unsigned i = 0; i < sizeof entries / sizeof entries[0]; ++i) {
        uint64_t par = at_par(entries[i].at, 0);
        const volatile uint32_t *w = (const volatile uint32_t *)entries[i].at;
        if ((par & 1) || w[0] != entries[i].first || w[1] != entries[i].second)
            return SS_ENTRY;
    }
    if ((at_par((uintptr_t)SYS_STATE, 0) & 1) || SYS_STATE[0] != 0)
        return SS_NOT_THREAD;
    /* one heap block: per worker a stack, then its row buffers (3, or 1 if the heap is short) */
    rows_per_lane = LANE_ROWS;
    uint8_t *block = MALLOC((uint64_t)(STACK_BYTES + LANE_ROWS * FM_SCRATCH_ROW) * WORKERS + 64);
    if (!block) {
        rows_per_lane = 1;
        block = MALLOC((uint64_t)(STACK_BYTES + FM_SCRATCH_ROW) * WORKERS + 64);
    }
    if (!block)
        return SS_HEAP;
    uintptr_t PER = STACK_BYTES + (uintptr_t)rows_per_lane * FM_SCRATCH_ROW;
    block = (uint8_t *)(((uintptr_t)block + 63) & ~(uintptr_t)63);
    for (uintptr_t p = (uintptr_t)block & ~(uintptr_t)4095; p < (uintptr_t)block + PER * WORKERS; p += 4096) {
        uint64_t par = at_par(p, 1);
        if ((par & 1) || (par >> 56) != 0xff)
            return SS_HEAP_ATTR;                         /* the block is leaked: once per power-on */
    }
    static const char names[WORKERS][8] = {"xcpw1", "xcpw2", "xcpw3"};
    for (uint32_t i = 0; i < WORKERS; ++i) {
        uint32_t core = i + 1;
        if (SYS_STATE[core] == 0xf0f0f0f0u)
            continue;
        uint8_t *stack = block + PER * i;
        lane_row[core] = stack + STACK_BYTES;
        w_state[i] = 0;
        if (SEM_CREATE(wake_sem[i], names[i], 0) || SEM_CREATE(done_sem[i], names[i], 0))
            continue;
        if (THREAD_CREATE(tcb[i], names[i], worker, i, stack, STACK_BYTES, 14, 14, 0, 0))
            continue;
        if (CORE_EXCLUDE(tcb[i], ~(1u << core) & 0xf) || THREAD_RESUME(tcb[i]))
            continue;
        live_mask |= 1u << i;
    }
    return live_mask ? SS_ON : SS_NO_WORKERS;
}

void *fm_smp_lane_buf(uint32_t lane, uint32_t k)
{
    if (k >= LANE_ROWS)
        k = 0;
    if (lane && fm_smp_emulate && !fm_xc_live && fm_smp_emu_rows && lane < 3)
        return (void *)(uintptr_t)(fm_smp_emu_rows + (uint64_t)(lane * LANE_ROWS + k) * FM_SCRATCH_ROW);
    if (lane && lane < FM_SMP_LANES && lane_row[lane] && k < rows_per_lane)
        return lane_row[lane] + (uintptr_t)k * FM_SCRATCH_ROW;
    return fm_scratch[k < FM_SCRATCH_ROWS ? k : 0];
}

static void pool_try(void)
{
    if (pool_state == 0) {
        int why = setup();
        pool_state = why == SS_ON ? 1 : -1;
        fm_smp_status = (uint32_t)why;
        fm_trace(FM_EV_SMP_SETUP, (uint32_t)why, live_mask | rows_per_lane << 8);
    }
}

uint32_t fm_smp_lane_rows(void)
{
    if (fm_smp_emulate && !fm_xc_live)
        return fm_smp_emu_rows ? LANE_ROWS : 1;
    pool_try();
    return pool_state == 1 ? rows_per_lane : LANE_ROWS;
}

static int quiet;
static uint32_t quiet_chunks[FM_SMP_LANES];

void fm_smp_quiet(int on)
{
    if (on) {
        quiet = 1;
        for (uint32_t l = 0; l < FM_SMP_LANES; ++l)
            quiet_chunks[l] = 0;
        return;
    }
    if (quiet && (quiet_chunks[1] | quiet_chunks[2] | quiet_chunks[3]))
        fm_trace(FM_EV_SMP, quiet_chunks[0] | quiet_chunks[1] << 16, quiet_chunks[2] | quiet_chunks[3] << 16);
    quiet = 0;
}

/* Emulator: three lanes on one thread, chunks from the last to the first, so a pass that depends on row
 * order or shares a lane's buffer shows up as a pixel difference. */
static void emulate(uint32_t total, uint32_t chunk, fm_smp_fn fn, void *arg)
{
    uint32_t n = (total + chunk - 1) / chunk;
    for (uint32_t k = n; k-- > 0;) {
        uint32_t first = k * chunk, count = total - first < chunk ? total - first : chunk;
        fn(k % 3, first, count, arg);
    }
}

void fm_smp_parallel_for(uint32_t total, uint32_t chunk, fm_smp_fn fn, void *arg)
{
    if (!total || !fn)
        return;
    if (!chunk)
        chunk = 1;
    if (fm_smp_emulate && !fm_xc_live) {
        emulate(total, chunk, fn, arg);
        return;
    }
    pool_try();
    /* an overdue worker that has since finished joins again */
    for (uint32_t i = 0; i < WORKERS; ++i)
        if ((late_mask & (1u << i)) && w_state[i] == 3) {
            while (SEM_GET(done_sem[i], 0) == 0)
                ;
            w_state[i] = 0;
            late_mask &= ~(1u << i);
        }
    uint32_t usable = live_mask & ~late_mask;
    if (pool_state != 1 || !usable || total <= chunk) {
        fn(0, 0, total, arg);
        return;
    }
    uint32_t pass = ++job_pass;
    for (uint32_t l = 0; l < FM_SMP_LANES; ++l)
        lane_chunks[l] = 0;
    __atomic_store_n(&job_ctr, (uint64_t)pass << 32, __ATOMIC_RELEASE);
    __asm__ volatile("dsb ish" ::: "memory");
    uint32_t pinged = 0;
    for (uint32_t i = 0; i < WORKERS; ++i) {
        if (!(usable & (1u << i)))
            continue;
        while (SEM_GET(done_sem[i], 0) == 0)              /* no stale done from an earlier pass */
            ;
        w_job[i].fn = fn, w_job[i].arg = arg, w_job[i].total = total, w_job[i].chunk = chunk, w_job[i].pass = pass;
        __asm__ volatile("dsb ish" ::: "memory");
        __atomic_store_n(&w_state[i], 1, __ATOMIC_RELEASE);
        while (SEM_GET(wake_sem[i], 0) == 0)
            ;
        if (SEM_PUT(wake_sem[i]) == 0)
            pinged |= 1u << i;
        else
            __atomic_store_n(&w_state[i], 0, __ATOMIC_RELEASE);
    }
    lane_chunks[0] = run_chunks(0, pass, fn, arg, total, chunk);
    uint64_t hz = fm_clock_hz ? fm_clock_hz : 10000000u, now = ticks();
    uint64_t spin_end = now + hz / 1000000u * SPIN_US, limit = now + hz / 1000u * FM_SMP_WAIT_MS;
    uint32_t late = 0;
    for (uint32_t i = 0; i < WORKERS; ++i) {
        if (!(pinged & (1u << i)))
            continue;
        uint32_t expected = 1;
        if (__atomic_compare_exchange_n(&w_state[i], &expected, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;                                     /* never started: nothing to wait for */
        for (;;) {
            if (__atomic_load_n(&w_state[i], __ATOMIC_ACQUIRE) == 3) {
                while (SEM_GET(done_sem[i], 0) == 0)
                    ;
                w_state[i] = 0;
                break;
            }
            if (ticks() > limit) {
                late |= 1u << i;
                late_mask |= 1u << i;
                ++fm_smp_late;
                break;
            }
            if (ticks() > spin_end)                       /* a worker mid-chunk is usually done in microseconds */
                SEM_GET(done_sem[i], 1);                  /* sleep a tick, or wake when it is done */
        }
    }
    __asm__ volatile("dsb ish" ::: "memory");
    ++fm_smp_passes;
    if (quiet)
        for (uint32_t l = 0; l < FM_SMP_LANES; ++l)
            quiet_chunks[l] += lane_chunks[l];
    else
        fm_trace(FM_EV_SMP, lane_chunks[0] | lane_chunks[1] << 16, lane_chunks[2] | lane_chunks[3] << 16);
    if (late)
        fm_trace(FM_EV_SMP_LATE, late, pass);
}
#else  /* !FM_XC_SMP_POOL */
volatile uint32_t fm_smp_off = 1, fm_smp_emulate;
volatile uint64_t fm_smp_emu_rows;
uint32_t fm_smp_status = 0xff, fm_smp_passes, fm_smp_late;

void fm_smp_parallel_for(uint32_t total, uint32_t chunk, fm_smp_fn fn, void *arg)
{
    (void)chunk;
    if (total && fn)
        fn(0, 0, total, arg);
}

void *fm_smp_lane_buf(uint32_t lane, uint32_t k)
{
    (void)lane;
    return fm_scratch[k < FM_SCRATCH_ROWS ? k : 0];
}

uint32_t fm_smp_lane_rows(void)
{
    return 1;
}

void fm_smp_quiet(int on)
{
    (void)on;
}
#endif
