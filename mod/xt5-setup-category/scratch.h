#ifndef FM_XT5_SCRATCH_H
#define FM_XT5_SCRATCH_H
#include <stdint.h>

/* Cached row buffers shared by the hook-B effects that run one after another on the still task (tone.c,
 * matte.c): each L 3:2 row is 15,456 bytes. Never used across a call. */
enum { FM_SCRATCH_ROW = 16384, FM_SCRATCH_ROWS = 3 };
extern uint64_t fm_scratch[FM_SCRATCH_ROWS][FM_SCRATCH_ROW / 8];

/* dc civac (inval) or dc cvac over [p, p + bytes), then dsb sy. */
void fm_scratch_cache(const volatile void *p, uint32_t bytes, int inval);

/* Plane row transfers. The still plane is uncached: each load is a full bus round trip (camera: ~2 s to
 * read an L frame with 8-byte loads, while writing it back takes 0.04 s). So reads go 64 bytes at a time
 * as four 16-byte ldp loads in flight, writes as stp pairs. dst/src any 4-byte alignment; bytes a
 * multiple of 4. No cache maintenance: callers do that (fm_scratch_cache). */
void fm_plane_read(void *dst, const volatile void *src, uint32_t bytes);
void fm_plane_write(volatile void *dst, const void *src, uint32_t bytes);

/* Cached read view of the still plane (plane_alias.c, after x70view research/xt5-431/still-multicore.md):
 * a read-only write-back alias of the plane's 1 GB region, set up once and checked every shot. Between
 * begin and end, fm_plane_read goes through it (invalidating the lines first, writes stay on the plane).
 * fm_plane_alias_of returns NULL outside the shot's range or when the view is off: callers fall back. */
void fm_plane_alias_begin(const void *descriptor);
void fm_plane_alias_end(void);
const volatile void *fm_plane_alias_of(const volatile void *src, uint32_t bytes);
#endif
