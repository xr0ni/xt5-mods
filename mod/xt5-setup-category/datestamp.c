/* DATE STAMP on X-T5 stills (FujiMod date-stamp's renderer, stamp.c): the camera date or time in
 * seven-segment digits, bottom right of the saved picture (its plane window, crops included), drawn
 * last at the preview-resize hook (still_probe.c). One row: DATE STAMP OFF / ORANGE, WHITE or YELLOW
 * DATE ('YY MM DD) / ORANGE, WHITE or YELLOW TIME (FujiMod's STYLE with two of its FORMATs).
 * Clock: fuji_native_rtc_read 0x13dc8cc (X-Turbo label): out[6] = year - 2000, month, day, hour,
 * minute, second (it stores the 16-bit year's low byte + 48, which wraps to year - 2000); 0 when
 * valid, -10 before the clock is ready. It talks to the power MCU: called on the still task it worked
 * once and froze the second shot (xcape3). So it is read only on the menu task (fm_clock_sync, at
 * each MENU open) with the generic timer beside it; a shot's time is that reading plus the elapsed
 * ticks, in plain arithmetic. No reading yet: nothing is drawn.
 * Cost: only the stamp's corner is touched (digits are 3 % of the height): the bottom rows the
 * stamp can reach are cleaned+invalidated before drawing, the drawn box cleaned after. */
#include <stdint.h>
#include "stamp.h"
#include "leaks.h"

uint32_t fm_item_value(unsigned item);
extern int fuji_native_rtc_read(unsigned char out[6], unsigned *seconds);

enum { LINE = 64 };

static void lines(volatile unsigned char *base, uint32_t pitch, uint32_t bytes, unsigned first, unsigned end, bool clean_only)
{
    for (unsigned y = first; y < end; ++y) {
        uintptr_t a = (uintptr_t)(base + (uintptr_t)y * pitch) & ~(uintptr_t)(LINE - 1);
        uintptr_t stop = (uintptr_t)(base + (uintptr_t)y * pitch + bytes);
        for (; a < stop; a += LINE) {
            if (clean_only)
                __asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
            else
                __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Days since 2000-01-01 for a civil date, and back (proleptic Gregorian, years 2000..2099). */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = y / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 730425;          /* 730425: days from 0000-03-01 to 2000-01-01 */
}

static void civil_from_days(int64_t z, int *y, unsigned *m, unsigned *d)
{
    z += 730425;
    int64_t era = z / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)(yoe + era * 400) + (*m <= 2);
}

/* The clock: the latest RTC reading on the menu task, and the generic timer beside it. Stock never
 * uses the generic timer (no CNTFRQ/CNTVCT access anywhere), so CNTFRQ_EL0 may read 0 (xcape4: no stamp
 * was drawn). The timer's rate is then measured from two readings at least a minute apart. Without a
 * rate a shot uses the latest reading as is: the date stays right; TIME is not drawn (it would be stale). */
static struct {
    volatile uint32_t valid;
    int64_t seconds;                             /* since 2000-01-01 00:00 at `ticks` */
    uint64_t ticks, hz;                          /* hz 0: unknown */
} clock_base;
uint32_t fm_clock_rtc_result, fm_clock_syncs;
uint64_t fm_clock_hz, fm_clock_ticks;            /* for DIAG.TXT */

static uint64_t timer_now(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

/* Menu task, at each MENU open (menu.c). */
void fm_clock_sync(void)
{
    unsigned char now[6];
    uint64_t freq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    int result = fuji_native_rtc_read(now, 0);
    uint64_t ticks = timer_now();
    fm_clock_rtc_result = (uint32_t)result, fm_clock_ticks = ticks;
    if (result || !now[1] || now[1] > 12 || !now[2] || now[2] > 31 || now[3] > 23 || now[4] > 59 || now[5] > 59)
        return;
    int64_t seconds = days_from_civil(2000 + now[0], now[1], now[2]) * 86400 + now[3] * 3600 + now[4] * 60 + now[5];
    uint64_t hz = freq;
    if (!hz && clock_base.valid && clock_base.hz == 0 && seconds - clock_base.seconds >= 60 && ticks > clock_base.ticks)
        hz = (ticks - clock_base.ticks) / (uint64_t)(seconds - clock_base.seconds);
    else if (!hz && clock_base.valid)
        hz = clock_base.hz;                      /* keep a rate measured earlier */
    clock_base.valid = 0;
    __asm__ volatile("dmb ish" ::: "memory");
    clock_base.seconds = seconds;
    clock_base.ticks = ticks;
    clock_base.hz = hz;
    fm_clock_hz = hz;
    ++fm_clock_syncs;
    __asm__ volatile("dmb ish" ::: "memory");
    clock_base.valid = 1;
}

/* Now, or the latest reading when the timer's rate is unknown (*advanced = false). */
static bool clock_now(struct stamp_clock *c, bool *advanced)
{
    if (!clock_base.valid)
        return false;
    int64_t t = clock_base.seconds;
    *advanced = clock_base.hz != 0;
    if (*advanced)
        t += (int64_t)((timer_now() - clock_base.ticks) / clock_base.hz);
    int64_t days = t / 86400, secs = t % 86400;
    int y;
    unsigned m, d;
    civil_from_days(days, &y, &m, &d);
    if (y < 2000 || y > 2099)
        return false;
    *c = (struct stamp_clock){(unsigned char)(y - 2000), (unsigned char)m, (unsigned char)d,
                              (unsigned char)(secs / 3600), (unsigned char)(secs / 60 % 60)};
    return true;
}

uint32_t fm_stamp_status;             /* last shot: 0 drawn, 1 off, 2 clock, 3 text, 4 geometry */

void fm_stamp_apply(const void *descriptor)
{
    unsigned value = fm_item_value(FM_ITEM_STAMP);           /* format * 3 + style + 1 (items.c) */
    fm_stamp_status = 1;
    if (!value || value > 2 * STAMP_STYLES)
        return;
    unsigned style = (value - 1) % STAMP_STYLES, format = (value - 1) / STAMP_STYLES ? STAMP_TIME : STAMP_YMD;
    const volatile uint32_t *d = descriptor;
    volatile unsigned char *data = (volatile unsigned char *)(uintptr_t)(d[2] | (uint64_t)d[3] << 32);
    uint32_t pitch = d[8], bytes = d[9], height = d[10];
    fm_stamp_status = 4;
    if (!data || ((uintptr_t)data & 3) || (pitch & 3) || (bytes & 3) || pitch < bytes || height < 64)
        return;
    struct stamp_clock clock;
    bool advanced;
    fm_stamp_status = 2;
    if (!clock_now(&clock, &advanced) || (format == STAMP_TIME && !advanced))
        return;
    char text[STAMP_TEXT_MAX + 4] = {0};
    fm_stamp_status = 3;
    if (!stamp_text(text, format, &clock))
        return;
    unsigned inset_left, inset_right, inset_bottom;
    fm_borders_insets(&inset_left, &inset_right, &inset_bottom);   /* sit inside a film border */
    const struct stamp_target target = {data, pitch, bytes / 2, height, inset_left, inset_right, inset_bottom};
    unsigned first = height - height / 8;    /* the stamp and its margin sit in the bottom eighth */
    lines(data, pitch, bytes, first, height, false);
    struct stamp_box box;
    fm_stamp_status = 4;
    if (stamp_draw(&target, text, style, STAMP_RIGHT, &box))
        return;
    lines(data, pitch, bytes, box.y, box.y + box.height, true);
    fm_stamp_status = 0;
}
