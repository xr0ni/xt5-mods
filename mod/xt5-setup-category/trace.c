/* Hang trace and card guard (trace.h). RAM only: nothing here touches the card except the traced file
 * wrappers, which call the stock ones unchanged. */
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "api.h"
#include "fm_target.h"
#include "trace.h"

/* Per-target switches (fm_target.h; both on for the X-T5 4.31, whose addresses they use):
 *   FM_XC_CARD_GUARD  the card guard below (fm_card_busy). Off: the card always counts as quiet, nothing is
 *                     postponed, and the trace ring itself still runs.
 *   FM_XC_USB_DEBUG   FUJIMOD\USBDEBUG.TXT turning on FF80 memory reads (a byte of the stock config block). */
#ifndef FM_XC_CARD_GUARD
#define FM_XC_CARD_GUARD 1
#endif
#ifndef FM_XC_USB_DEBUG
#define FM_XC_USB_DEBUG 1
#endif

extern uint64_t fm_clock_hz;              /* datestamp.c: timer rate, measured at MENU opens; 0 until then */
#if FM_XC_CARD_GUARD
void fm_card_job(unsigned job);           /* menu.c: runs one postponed FM_CARD_* job */
#endif

struct fm_trace_log fm_trace_log = {
    .magic = "FMTRACE",
    .version = FM_TRACE_VERSION,
    .entries = FM_TRACE_ENTRIES,
    .entry_size = sizeof(struct fm_trace_entry),
    .hz = 10000000u,
};

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static uint64_t rate(void)
{
    return fm_clock_hz ? fm_clock_hz : 10000000u;
}

#define L fm_trace_log
#define ATOMIC(field) ((volatile atomic_uint *)&(field))

volatile bool fm_trace_fs_mute;                    /* hangdump.c: its own file writes would push the history out */
extern volatile uint32_t fm_xc_live;               /* xcape.c: 0 in the emulator (no stock tasks to watch) */
#define fm_xc_live_trace fm_xc_live

void fm_trace(unsigned event, uint32_t a, uint32_t b)
{
    if (fm_trace_fs_mute && event >= FM_EV_FS_OPEN && event <= FM_EV_FS_MKDIR_DONE)
        return;
    uint32_t n = atomic_fetch_add_explicit(ATOMIC(L.next), 1, memory_order_relaxed);
    if (n == 0)                                    /* first event of this power-on */
        L.hz = rate();
    struct fm_trace_entry *e = &L.entry[n % FM_TRACE_ENTRIES];
    uint64_t t = ticks();
    atomic_store_explicit(ATOMIC(e->seq), 0, memory_order_relaxed);   /* torn while being written */
    e->ticks = t;
    e->event = (uint16_t)event;
    e->still_depth = (uint16_t)L.still_depth;
    e->a = a;
    e->b = b;
    atomic_store_explicit(ATOMIC(e->seq), n + 1, memory_order_release);
    L.now = t;
    if (fm_clock_hz)
        L.hz = fm_clock_hz;
}

void fm_trace_still_enter(char site, uint32_t component)
{
    if (site == 'B')
        ++L.stills;
    atomic_fetch_add_explicit(ATOMIC(L.still_depth), 1, memory_order_relaxed);
    L.still_last = ticks();
    fm_trace(FM_EV_STILL_IN, (uint32_t)site, component);
}

void fm_trace_still_leave(char site)
{
    uint32_t depth = atomic_fetch_sub_explicit(ATOMIC(L.still_depth), 1, memory_order_relaxed) - 1;
    L.still_last = ticks();
    fm_trace(FM_EV_STILL_OUT, (uint32_t)site, depth);
}

void fm_trace_still_mark(void)
{
    L.still_last = ticks();
}

/* FF80 memory reads over USB (x70view research/xt5-431/ff80-f7-live-read.md): the stock debug read handler
 * runs only when byte 0xf7 of the live config block is nonzero. A plain RAM write, cleared at the next
 * power-on; nothing is saved to flash. Set from the shooting screen, as x70view's REC veneer does, and
 * only when FUJIMOD\USBDEBUG.TXT asked for it (the camera then shows up as 04cb:ff80 on USB). */
#if FM_XC_USB_DEBUG
#define ACTIVE_CONFIG ((const volatile uint64_t *)0x02066d90ul)
#endif

void fm_trace_osd_frame(bool shooting)
{
    uint64_t t = ticks();
    L.osd_last = t;
    L.now = t;
    if (L.osd_frames++ == 0)
        fm_trace(FM_EV_BOOT, FM_TRACE_VERSION, 0);   /* first display frame of this power-on */
#if !FM_XC_USB_DEBUG
    (void)shooting;
#else
    if (L.usb_debug && shooting) {
        uint64_t config = *ACTIVE_CONFIG;
        if (config >= 0x100000u && config < 0x20000000u) {        /* a DRAM pointer, the block is loaded */
            volatile uint8_t *f7 = (volatile uint8_t *)(uintptr_t)(config + 0xf7);
            uint8_t old = *f7;
            if (old != 1) {
                *f7 = 1;
                L.usb_debug = 2;
                fm_trace(FM_EV_USB_DEBUG_ON, old, 0);
            }
        }
    }
#endif
}

/* ---- save watcher (measurement build) -----------------------------------------------------------------
 * Which stock signal says a photo has reached the card? The writer tasks and the slot-1 media record are
 * logged whenever they change, read-only, so a camera run lines them up against the still hooks' ends. */
#define TX_CREATED_PTR   0x5f338u
#define TX_CREATED_COUNT 0x5f348u
#define MEDIA_A          0x2528000u
static const volatile uint8_t *writer[4];
static int writers_found;                  /* 0 not yet, 1 searched */
static uint32_t writer_busy = ~0u, writer_states = ~0u, media_hash = ~0u;

static bool ram_ok(uint64_t a, uint64_t n)
{
    return a >= 0x40000u && n <= 0x100000u && a + n <= 0x10000000u;
}

static bool name_is(uint64_t p, const char *want)
{
    if (!ram_ok(p, 16))
        return false;
    const volatile char *s = (const volatile char *)(uintptr_t)p;
    unsigned i = 0;
    for (; want[i]; ++i)
        if (s[i] != want[i])
            return false;
    return s[i] == 0;
}

static void find_writers(void)
{
    static const char *const names[4] = {"wtcache1", "wtcache2", "filecont1", "filecont2"};
    writers_found = 1;
    uint64_t head = *(const volatile uint64_t *)(uintptr_t)TX_CREATED_PTR, t = head;
    uint32_t count = *(const volatile uint32_t *)(uintptr_t)TX_CREATED_COUNT;
    for (unsigned i = 0; i < count && i < 300 && ram_ok(t, 0x158); ++i) {
        const volatile uint8_t *th = (const volatile uint8_t *)(uintptr_t)t;
        uint64_t name = *(const volatile uint64_t *)(th + 64);
        for (unsigned k = 0; k < 4; ++k)
            if (!writer[k] && name_is(name, names[k]))
                writer[k] = th;
        t = *(const volatile uint64_t *)(th + 240);
        if (t == head)
            break;
    }
}

/* NOT CALLED (camera 2026-12-07): every build that ran this froze at a shot, with and without the cached
 * plane view; the last stable build had neither. Walking the ThreadX created list while the capture creates
 * and deletes tasks can follow a stale pointer. Kept for reference; find a save-done signal another way. */
void fm_save_watch(void)
{
    static uint32_t tries;
    if (!writer[0] || !writer[1] || !writer[2] || !writer[3])
        if (!writers_found || (++tries & 63) == 0)   /* tasks created after boot: search again now and then */
            find_writers();
    uint32_t busy = 0, states = 0;
    for (unsigned k = 0; k < 4; ++k) {
        uint32_t st = writer[k] ? *(const volatile uint32_t *)(writer[k] + 76) : 0xff;
        states |= (st & 0xff) << (8 * k);
        if (writer[k] && st != 3)                  /* 3 = SUSP: waiting for work */
            busy |= 1u << k;
    }
    if (states != writer_states) {
        writer_states = states, writer_busy = busy;
        fm_trace(FM_EV_SAVE_TASKS, busy, states);
    }
    const volatile uint32_t *m = (const volatile uint32_t *)(uintptr_t)MEDIA_A;
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < 0x68 / 4; ++i)
        h = (h ^ m[i]) * 16777619u;
    if (h != media_hash) {
        media_hash = h;
        fm_trace(FM_EV_MEDIA_A, h, m[0x48 / 4]);
    }
}

/* Save-done signal: the free-sector count of each card slot (record +0x60 in the slot table 0x2528000,
 * 2 x 0x68 bytes) drops when the camera writes a file. Camera dumps 2026-12-07: slot 1 dropped with every
 * shot, and once ~0.46 s after the last JPEG encode (USB trace). After a still, the card counts as quiet once
 * a slot's count has changed after the last still step and then stayed put for FM_CARD_SETTLE_MS (a RAW and
 * a JPEG are two files); with no change at all, after FM_CARD_QUIET_SECONDS as before. */
#if FM_XC_CARD_GUARD
#define SLOT_FREE(s) (*(const volatile uint32_t *)(uintptr_t)(0x2528000u + 0x68u * (s) + 0x60u))
static uint32_t seen_free[2];
uint64_t fm_card_free_changed;                 /* ticks of the last change seen (the emulator sets it) */
static uint64_t saved_for;                     /* still_last of the window the signal already ended */
static uint64_t saved_changed;                 /* fm_card_free_changed when that window was closed */
uint32_t fm_card_saves;                        /* still windows ended by the signal (not the cap) */
#endif

bool fm_card_busy_at(uint64_t now)
{
#if !FM_XC_CARD_GUARD
    (void)now;
    return false;                              /* no card guard on this target (fm_target.h) */
#else
    if (fm_xc_live_trace) {                         /* sampled on every call, during a still too: a RAW */
        uint32_t a = SLOT_FREE(0), b = SLOT_FREE(1);   /* written meanwhile is not taken for the JPEG */
        if (a != seen_free[0] || b != seen_free[1]) {
            if (seen_free[0] | seen_free[1])
                fm_trace(FM_EV_CARD_FREE, a, b);
            seen_free[0] = a, seen_free[1] = b;
            fm_card_free_changed = now;
        }
    }
    if (L.still_depth)
        return true;
    uint64_t last = L.still_last;
    uint64_t changed = fm_card_free_changed;
    /* A file landing AFTER the window closed re-opens it. A RAW and a JPEG are two closes, and they can be
     * further apart than the settle: measured on an X-E5 (2026-12-08), CARD_FREE 19.948 -> CARD_SAVED
     * 20.954 -> CARD_FREE again 21.205, so the guard released 0.25 s before the second file. Without this
     * the window stays latched (last == saved_for) and a deferred write starts while the second file is
     * still being written. Keyed off the value, not off the sampling above, so it holds wherever the
     * change comes from. */
    if (saved_for && changed != saved_changed)
        saved_for = 0;
    if (!last || last == saved_for || now - last >= rate() * FM_CARD_QUIET_SECONDS)
        return false;
    if (changed > last && now - changed >= rate() / 1000u * FM_CARD_SETTLE_MS) {
        saved_for = last;                           /* done until the next file or still step */
        saved_changed = changed;
        ++fm_card_saves;
        fm_trace(FM_EV_CARD_SAVED, (uint32_t)((now - last) / (rate() / 1000u)), 0);
        return false;
    }
    return true;
#endif
}

bool fm_card_busy(void)
{
    return fm_card_busy_at(ticks());
}


bool fm_card_busy_phase(unsigned per_second, unsigned *phase)
{
    if (!fm_card_busy())
        return false;
    *phase = (unsigned)(ticks() / (rate() / per_second));
    return true;
}

void fm_card_defer(unsigned job)
{
    atomic_fetch_or_explicit(ATOMIC(L.deferred), 1u << job, memory_order_relaxed);
    fm_trace(FM_EV_CARD_DEFER, job, 0);
}

bool fm_card_skip(unsigned job)
{
    if (!fm_card_busy())
        return false;
    ++L.skipped;
    fm_trace(FM_EV_CARD_SKIP, job, 0);
    return true;
}

#if FM_XC_CARD_GUARD
/* Stock UI words (symbols.tsv 0x25f4f18): current mode (3 REC, 4 PLAY) and the pending request (0 = none). */
#define UI_MODE_NOW  (*(const volatile uint32_t *)0x025f4f18u)
#define UI_PENDING   (*(const volatile uint32_t *)0x025f4f24u)
enum { UI_PLAY = 4 };
#endif

void fm_card_flush(void)
{
#if FM_XC_CARD_GUARD
    /* Not in playback (it reads photos off the card as you browse) and not mid screen change: the postponed
     * writes wait for the next key in shooting mode or the menu. */
    if (!L.deferred || fm_card_busy() || UI_MODE_NOW == UI_PLAY || UI_PENDING)
        return;
    for (unsigned job = 1; job < 32; ++job) {
        uint32_t bit = 1u << job;
        if (atomic_fetch_and_explicit(ATOMIC(L.deferred), ~bit, memory_order_relaxed) & bit) {
            ++L.flushed;
            fm_trace(FM_EV_CARD_FLUSH, job, 0);
            fm_card_job(job);
        }
    }
#endif
}

/* ---- traced file wrappers ---------------------------------------------------------------------------- */
/* The path's last 8 characters, little-endian in two words (the decoder prints them). */
static void tag(const char *path, uint32_t *a, uint32_t *b)
{
    unsigned n = 0;
    while (path && path[n])
        ++n;
    uint8_t t[8] = {0};
    unsigned from = n > 8 ? n - 8 : 0;
    for (unsigned i = 0; from + i < n; ++i)
        t[i] = (uint8_t)path[from + i];
    *a = t[0] | t[1] << 8 | t[2] << 16 | (uint32_t)t[3] << 24;
    *b = t[4] | t[5] << 8 | t[6] << 16 | (uint32_t)t[7] << 24;
}

int fm_fs_open(const char *path, int mode, int *fd)
{
    uint32_t a, b;
    tag(path, &a, &b);
    fm_trace(FM_EV_FS_OPEN, a, b);
    int r = fs_file_open(path, mode, fd);
    fm_trace(FM_EV_FS_OPEN_DONE, (uint32_t)r, (uint32_t)mode);
    return r;
}

int fm_fs_read(int fd, unsigned size, void *buffer, unsigned *done)
{
    fm_trace(FM_EV_FS_READ, (uint32_t)fd, size);
    int r = fs_file_read(fd, size, buffer, done);
    fm_trace(FM_EV_FS_READ_DONE, (uint32_t)r, done ? *done : 0);
    return r;
}

int fm_fs_write(int fd, unsigned size, const void *buffer, unsigned *done)
{
    fm_trace(FM_EV_FS_WRITE, (uint32_t)fd, size);
    int r = fs_file_write(fd, size, buffer, done);
    fm_trace(FM_EV_FS_WRITE_DONE, (uint32_t)r, done ? *done : 0);
    return r;
}

int fm_fs_close(int fd)
{
    fm_trace(FM_EV_FS_CLOSE, (uint32_t)fd, 0);
    int r = fs_file_close(fd);
    fm_trace(FM_EV_FS_CLOSE_DONE, (uint32_t)r, 0);
    return r;
}

int fm_fs_unlink(const char *path)
{
    uint32_t a, b;
    tag(path, &a, &b);
    fm_trace(FM_EV_FS_UNLINK, a, b);
    int r = fs_path_unlink(path);
    fm_trace(FM_EV_FS_UNLINK_DONE, (uint32_t)r, 0);
    return r;
}

int fm_fs_mkdir(const char *path)
{
    uint32_t a, b;
    tag(path, &a, &b);
    fm_trace(FM_EV_FS_MKDIR, a, b);
    int r = fs_path_mkdir(path);
    fm_trace(FM_EV_FS_MKDIR_DONE, (uint32_t)r, 0);
    return r;
}
