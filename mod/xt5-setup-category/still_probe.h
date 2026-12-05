#ifndef FM_XT5_STILL_PROBE_H
#define FM_XT5_STILL_PROBE_H

#include <stdint.h>

enum { FM_STILL_RING = 16, FM_STILL_WORDS = 12 };

/* One hooked call: site 'A' (JPEG encode start) or 'B' (preview resize), A's component and image
 * index, and the first 48 bytes of the plane descriptor (still_probe.c). Site 'J' follows each A after
 * stock returns: the encoder's JPEG source descriptor 0x38ab288 (+0x00..+0x14, +0x18 address lo/hi,
 * +0x48) and the request 0x3d985c0 (+0x00 lo/hi, +0x08, +0x10) -- aspect-crop P0, read-only. */
struct fm_still_record {
    uint32_t sequence, site, component, index;
    uint32_t words[FM_STILL_WORDS];
};

extern struct fm_still_record fm_still_ring[FM_STILL_RING];
extern volatile uint32_t fm_still_count;

#endif
