/* memcpy/memmove for the vendored halation lib: the compiler emits memcpy libcalls for its struct
 * copies and the mod links no libc (memset is a stock firmware symbol, resolved through the ledger).
 * Built with the mod's -fno-builtin so the compiler does not turn these loops back into calls to
 * themselves. */
#include <stddef.h>
#include <stdint.h>

void *memcpy(void *dest, const void *src, size_t n)
{
    unsigned char *d = dest;
    const unsigned char *s = src;
    if ((((uintptr_t)d | (uintptr_t)s) & 7u) == 0)
        for (; n >= 8; n -= 8, d += 8, s += 8)
            *(uint64_t *)d = *(const uint64_t *)s;
    while (n--)
        *d++ = *s++;
    return dest;
}

void *memmove(void *dest, const void *src, size_t n)
{
    unsigned char *d = dest;
    const unsigned char *s = src;
    if (d <= s) {
        while (n--)
            *d++ = *s++;
    } else {
        while (n)
            --n, d[n] = s[n];
    }
    return dest;
}

/* memcmp: the vendored focal libs call it (memset comes from the firmware ledger, memcpy/memmove above). */
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    for (; n--; ++p, ++q)
        if (*p != *q)
            return (int)*p - (int)*q;
    return 0;
}
