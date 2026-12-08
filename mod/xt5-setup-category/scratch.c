/* Shared cached row buffers for the hook-B effects (scratch.h). */
#include "scratch.h"

uint64_t fm_scratch[FM_SCRATCH_ROWS][FM_SCRATCH_ROW / 8];

void fm_scratch_cache(const volatile void *p, uint32_t bytes, int inval)
{
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)63, stop = (uintptr_t)p + bytes;
    for (; a < stop; a += 64) {
        if (inval)
            __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
        else
            __asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

/* The uncached copy loop, also used on the cached alias (plane_alias.c): same loads, faster memory. */
static void plane_copy(void *dst, const volatile void *src, uint32_t bytes)
{
    const volatile uint8_t *s = src;
    uint8_t *d = dst;
    while (bytes >= 4 && ((uintptr_t)s & 15)) {          /* to a 16-byte boundary */
        *(uint32_t *)d = *(const volatile uint32_t *)s;
        s += 4, d += 4, bytes -= 4;
    }
    /* 128 bytes a round trip: 16 loads outstanding (twice the 64-byte path) to hide the uncached read
     * latency, with the next two lines prefetched. The still plane is the bottleneck here, so deeper
     * load pipelining is the main lever. Bytes copied are identical; ports reader ok gates exactness. */
    while (bytes >= 128) {
        uint64_t a0, a1, a2, a3, a4, a5, a6, a7, b0, b1, b2, b3, b4, b5, b6, b7;
        __asm__ volatile("prfm pldl1keep, [%8, #128]\n\t"
                         "prfm pldl1keep, [%8, #192]\n\t"
                         "ldp %0, %1, [%8]\n\t"
                         "ldp %2, %3, [%8, #16]\n\t"
                         "ldp %4, %5, [%8, #32]\n\t"
                         "ldp %6, %7, [%8, #48]"
                         : "=&r"(a0), "=&r"(a1), "=&r"(a2), "=&r"(a3), "=&r"(a4), "=&r"(a5), "=&r"(a6), "=&r"(a7)
                         : "r"(s) : "memory");
        __asm__ volatile("ldp %0, %1, [%8, #64]\n\t"
                         "ldp %2, %3, [%8, #80]\n\t"
                         "ldp %4, %5, [%8, #96]\n\t"
                         "ldp %6, %7, [%8, #112]"
                         : "=&r"(b0), "=&r"(b1), "=&r"(b2), "=&r"(b3), "=&r"(b4), "=&r"(b5), "=&r"(b6), "=&r"(b7)
                         : "r"(s) : "memory");
        if (!((uintptr_t)d & 7)) {
            uint64_t *q = (uint64_t *)d;
            q[0] = a0, q[1] = a1, q[2] = a2, q[3] = a3, q[4] = a4, q[5] = a5, q[6] = a6, q[7] = a7;
            q[8] = b0, q[9] = b1, q[10] = b2, q[11] = b3, q[12] = b4, q[13] = b5, q[14] = b6, q[15] = b7;
        } else {
            uint32_t *w = (uint32_t *)d;
            const uint64_t v[16] = {a0, a1, a2, a3, a4, a5, a6, a7, b0, b1, b2, b3, b4, b5, b6, b7};
            for (unsigned k = 0; k < 16; ++k)
                w[2 * k] = (uint32_t)v[k], w[2 * k + 1] = (uint32_t)(v[k] >> 32);
        }
        s += 128, d += 128, bytes -= 128;
    }
    while (bytes >= 64) {
        uint64_t a, b, c, e, f, g, h, i;
        __asm__ volatile("ldp %0, %1, [%8]\n\t"
                         "ldp %2, %3, [%8, #16]\n\t"
                         "ldp %4, %5, [%8, #32]\n\t"
                         "ldp %6, %7, [%8, #48]"
                         : "=&r"(a), "=&r"(b), "=&r"(c), "=&r"(e), "=&r"(f), "=&r"(g), "=&r"(h), "=&r"(i)
                         : "r"(s)
                         : "memory");
        uint64_t *q = (uint64_t *)d;                    /* d: 4-byte aligned; the scratch rows are 8 */
        if (!((uintptr_t)q & 7)) {
            q[0] = a, q[1] = b, q[2] = c, q[3] = e, q[4] = f, q[5] = g, q[6] = h, q[7] = i;
        } else {
            uint32_t *w = (uint32_t *)d;
            const uint64_t v[8] = {a, b, c, e, f, g, h, i};
            for (unsigned k = 0; k < 8; ++k)
                w[2 * k] = (uint32_t)v[k], w[2 * k + 1] = (uint32_t)(v[k] >> 32);
        }
        s += 64, d += 64, bytes -= 64;
    }
    while (bytes >= 4) {
        *(uint32_t *)d = *(const volatile uint32_t *)s;
        s += 4, d += 4, bytes -= 4;
    }
}

void fm_plane_read(void *dst, const volatile void *src, uint32_t bytes)
{
    const volatile void *cached = fm_plane_alias_of(src, bytes);   /* NULL: no cached view for this range */
    if (cached) {
        fm_scratch_cache(cached, bytes, 1);   /* drop lines of earlier reads: effects wrote the plane since */
        plane_copy(dst, cached, bytes);
        return;
    }
    plane_copy(dst, src, bytes);
}

void fm_plane_write(volatile void *dst, const void *src, uint32_t bytes)
{
    volatile uint8_t *d = dst;
    const uint8_t *s = src;
    if (!((uintptr_t)d & 7) && !((uintptr_t)s & 7)) {
        while (bytes >= 16) {
            uint64_t a = ((const uint64_t *)s)[0], b = ((const uint64_t *)s)[1];
            __asm__ volatile("stp %0, %1, [%2]" ::"r"(a), "r"(b), "r"(d) : "memory");
            s += 16, d += 16, bytes -= 16;
        }
    }
    while (bytes >= 4) {
        *(volatile uint32_t *)d = *(const uint32_t *)s;
        s += 4, d += 4, bytes -= 4;
    }
}
