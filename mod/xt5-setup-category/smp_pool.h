#ifndef FM_XT5_SMP_POOL_H
#define FM_XT5_SMP_POOL_H
#include <stdint.h>

/* Row passes on all four cores (smp_pool.c), after x70view research/xt5-431/still-multicore.md: three
 * ThreadX workers (cores 1-3, priority 14, just above idle) and the still task itself (lane 0) take chunks
 * of a pass from a shared counter. fn(lane, first, count, arg) must touch only rows first..first+count-1
 * and lane `lane`'s row buffer, and read shared state that the pass never writes.
 *
 * Off (one lane, in order, as before) in the emulator, with FUJIMOD\NOSMP.TXT on the card, or when any
 * setup check fails. The wait for workers has a time limit: a worker that does not finish in time is
 * left out until it reports done, and the rows it held keep whatever it wrote. */
typedef void (*fm_smp_fn)(uint32_t lane, uint32_t first, uint32_t count, void *arg);

enum { FM_SMP_LANES = 4 };

void fm_smp_parallel_for(uint32_t total, uint32_t chunk, fm_smp_fn fn, void *arg);

/* Lane `lane`'s cached row buffer k (FM_SCRATCH_ROW bytes, k < fm_smp_lane_rows()): fm_scratch[k] for
 * lane 0 (the still task). fm_smp_lane_row(lane) is buffer 0. */
void *fm_smp_lane_buf(uint32_t lane, uint32_t k);
static inline void *fm_smp_lane_row(uint32_t lane) { return fm_smp_lane_buf(lane, 0); }

/* Row buffers every lane has (sets the pool up on first use): 3 or 1 with the pool on, 3 when it is off
 * (one lane: fm_scratch). A pass needing more buffers than this runs on one lane. A target built without the
 * pool (FM_XC_SMP_POOL 0) reports 1. */
uint32_t fm_smp_lane_rows(void);

/* Many small passes in a row (matte bands): quiet(1) stops the per-pass SMP trace, quiet(0) logs their
 * chunks summed as one SMP event. */
void fm_smp_quiet(int on);

extern volatile uint32_t fm_smp_off;      /* menu.c: FUJIMOD\NOSMP.TXT */
extern volatile uint32_t fm_smp_emulate;  /* emulator only: lanes 0-2 in a scrambled chunk order, one thread */
extern volatile uint64_t fm_smp_emu_rows; /* emulator only: 9 rows (lane * 3 + k) for lanes 0-2 */
#endif
