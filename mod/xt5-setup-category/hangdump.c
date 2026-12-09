/* Hang dump: the camera's state written to the boot card when it looks frozen (docs/HANG_TRACE.md).
 *
 * A freeze in a screen change can leave the camera unreachable over USB, so the RAM trace is lost when the
 * battery comes out. But the input hook keeps running in those freezes (every key is still traced), and the
 * boot card is idle, so on a key press the mods can save what is needed to find the stuck task:
 *
 *   - automatically, when a stock screen-change request (0x25f4f24) has been pending for over 15 s;
 *   - on request, when BACK is pressed 5 times within 4 s (a freeze with nothing pending, camera run 9).
 *
 * Never while a still is processed or the card guard holds after one (unless a still hook has been
 * in progress for 30 s: then that hook is what is stuck), and at most once a minute.
 *
 * The file, A:\FUJIMOD\HANG.BIN, is a list of raw memory regions, each {u64 address, u32 length, u32 tag}
 * then the bytes, after a "FMHANG" header: the trace ring, the stock UI words, the card slot table, the stock
 * message boxes, and for every ThreadX task its control block, name and the top of its stack. That is what
 * camera run 10 needed over USB to find the `ui` task blocked on an empty inbox. tools/trace/fmhang.py
 * decodes it. Reads are bounded and every pointer is range-checked before it is followed. */
#include <stdbool.h>
#include <stdint.h>
#include "api.h"
#include "trace.h"
#include "fm_target.h"

/* FM_XC_HANG_DUMP (fm_target.h): on for the X-T5 4.31, whose ThreadX, message-box, card-slot and UI addresses
 * the dump reads. Off: BACK x5 and a stuck request write nothing; the RAM trace (trace.c) still runs. */
#ifndef FM_XC_HANG_DUMP
#define FM_XC_HANG_DUMP 1
#endif
#if FM_XC_HANG_DUMP

extern uint64_t fm_clock_hz;            /* datestamp.c */
extern volatile uint32_t fm_xcape_on;   /* xcape.c: the MODS menu is open */
extern const volatile unsigned char menu_cursor[];
enum { CURSOR_ACTIVE = 0x1ab8 };        /* stock MENU open (credits.c) */

enum {
    MODE_CREATE = 1,
    KEY_BACK = 0x9,
    PRESSES = 5,
    TAG_HEADER = 0, TAG_TRACE = 1, TAG_MEMORY = 2, TAG_THREAD = 3, TAG_NAME = 4, TAG_STACK = 5,
    MAX_THREADS = 300, MAX_BOXES = 64, STACK_BYTES = 0x600,
    THREAD_BYTES = 0x158, BOX_BYTES = 0x38,
};

/* ThreadX and stock addresses (firmware 4.31; found from tx_thread_create 0x442a0 and the box receive
 * 0x54354; camera run 10). */
#define TX_CREATED_PTR   0x5f338u          /* TX_THREAD *_tx_thread_created_ptr */
#define TX_CREATED_COUNT 0x5f348u          /* ULONG _tx_thread_created_count */
#define BOX_TABLE        0x630b0u          /* stock message boxes: pointer per box id (id 1 = [0]) */
#define MEDIA_TABLE      0x2528000u        /* card slots: 2 x 0x68 records */
#define UI_WORDS         0x25f4f00u        /* ui_mode at +0x18, pending request at +0x24 */
#define UI_EVENT         0x25e3760u
#define UI_PENDING       (*(const volatile uint32_t *)0x025f4f24u)

struct region { uint64_t address; uint32_t length, tag; };

struct fm_hang_header {
    char magic[8];                       /* "FMHANG\0\1" */
    uint32_t version, reason;
    uint64_t ticks, hz;
    uint64_t trace;                      /* address of fm_trace_log */
};

uint32_t fm_hang_dumps, fm_hang_last_bytes, fm_hang_last_result;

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

/* Plausible DRAM for a pointer we follow (the image and the OS heaps/stacks). */
static bool ram(uint64_t a, uint64_t n)
{
    return a >= 0x40000u && n <= 0x100000u && a + n <= 0x10000000u;
}

/* Output: into a caller's buffer (fm_hang_build, emulator) or through a staging buffer to a card file. */
static struct {
    uint8_t *buf;
    uint32_t cap, len, total;
    int fd;                              /* >= 0: flush to this file */
    int failed;
} out;
static uint8_t stage[16 * 1024];

static void flush(void)
{
    if (out.fd < 0 || !out.len || out.failed)
        return;
    unsigned done = 0;
    if (fm_fs_write(out.fd, out.len, out.buf, &done) || done != out.len)
        out.failed = 1;
    out.len = 0;
}

static void put(const void *data, uint32_t n)
{
    const uint8_t *p = data;
    out.total += n;
    while (n) {
        if (out.len == out.cap) {
            if (out.fd < 0)
                return;                  /* memory mode: the caller's buffer is full, count only */
            flush();
        }
        uint32_t k = out.cap - out.len < n ? out.cap - out.len : n;
        for (uint32_t i = 0; i < k; ++i)
            out.buf[out.len + i] = p[i];
        out.len += k, p += k, n -= k;
    }
}

static void region(uint64_t address, uint32_t length, uint32_t tag)
{
    if (!ram(address, length) && tag != TAG_TRACE)
        return;
    struct region r = {address, length, tag};
    put(&r, sizeof r);
    put((const void *)(uintptr_t)address, length);
}

static void build(uint32_t reason)
{
    struct fm_hang_header h = {"FMHANG\0\1", 1, reason, ticks(), rate(), (uint64_t)(uintptr_t)&fm_trace_log};
    struct region r = {0, sizeof h, TAG_HEADER};
    put(&r, sizeof r);
    put(&h, sizeof h);
    region((uint64_t)(uintptr_t)&fm_trace_log, sizeof fm_trace_log, TAG_TRACE);
    region(UI_WORDS - 0x100, 0x600, TAG_MEMORY);   /* mode block: current/prev/pending/target at +0x118..+0x12c */
    region(UI_EVENT, 0x100, TAG_MEMORY);           /* ui message (code, length, payload) and the deferred queue +0x50 */
    region(0x2602a00u, 0x100, TAG_MEMORY);         /* +0xe8: status of the ui's own 0xa005 post (0x12e8114); slot states */
    region(0x3ae1900u, 0x100, TAG_MEMORY);         /* ui state machines: u16 state per machine, machine 0 at +0x88 */
    region(0x3b3e800u, 0x100, TAG_MEMORY);         /* ui state machines: u16 event per machine at +0x08 */
    region(0x25e8f80u, 0x80, TAG_MEMORY);          /* +0x34: byte that makes the ui defer all but 0x805d/0x805e */
    region(0x3780400u, 0x100, TAG_MEMORY);         /* +0x6c: flag the screen-change commit 0x2b8ca98 tests */
    region(0x25bb400u, 0x100, TAG_MEMORY);         /* +0x78, +0x95: words the commit paths test */
    region(MEDIA_TABLE, 0xd0, TAG_MEMORY);
    region(BOX_TABLE, 8 * MAX_BOXES, TAG_MEMORY);
    for (unsigned i = 0; i < MAX_BOXES; ++i) {
        uint64_t box = ((const volatile uint64_t *)(uintptr_t)BOX_TABLE)[i];
        if (box && ram(box, BOX_BYTES))
            region(box, BOX_BYTES, TAG_MEMORY);
    }
    region(TX_CREATED_PTR, 8, TAG_MEMORY);
    region(TX_CREATED_COUNT, 4, TAG_MEMORY);
    uint64_t head = *(const volatile uint64_t *)(uintptr_t)TX_CREATED_PTR;
    uint32_t count = *(const volatile uint32_t *)(uintptr_t)TX_CREATED_COUNT;
    uint64_t t = head;
    for (unsigned i = 0; i < count && i < MAX_THREADS && ram(t, THREAD_BYTES); ++i) {
        const volatile uint8_t *th = (const volatile uint8_t *)(uintptr_t)t;
        region(t, THREAD_BYTES, TAG_THREAD);
        uint64_t name = *(const volatile uint64_t *)(th + 64);
        if (ram(name, 24))
            region(name, 24, TAG_NAME);
        uint64_t sp = *(const volatile uint64_t *)(th + 8), end = *(const volatile uint64_t *)(th + 24);
        if (sp < end && ram(sp, end - sp)) {
            uint64_t n = end + 1 - sp;
            region(sp, (uint32_t)(n < STACK_BYTES ? n : STACK_BYTES), TAG_STACK);
        }
        t = *(const volatile uint64_t *)(th + 240);
        if (t == head)
            break;
    }
}

/* Emulator entry: the dump into buf[cap]; returns its full size (larger than cap: truncated). */
__attribute__((used, retain)) uint32_t fm_hang_build(void *buf, uint32_t cap, uint32_t reason)
{
    out.buf = buf, out.cap = cap, out.len = 0, out.total = 0, out.fd = -1, out.failed = 0;
    build(reason);
    return out.total;
}

static void dump(uint32_t reason)
{
    /* The automatic dump (reason 1) comes once per power-on to HANG.BIN: the first holds the moments before
     * the freeze in its trace (camera run 11: a dump a minute overwrote it with later copies). BACK x5
     * writes HANGB.BIN. The dump's own file events are not traced, for the same reason. */
    static const char dir[] = "A:\\FUJIMOD", path_auto[] = "A:\\FUJIMOD\\HANG.BIN", path_back[] = "A:\\FUJIMOD\\HANGB.BIN";
    const char *path = reason == 1 ? path_auto : path_back;
    fm_trace(FM_EV_HANG_DUMP, reason, 0);
    fm_trace_fs_mute = true;
    fm_fs_mkdir(dir);
    for (unsigned n = 0; n < 32 && !fm_fs_unlink(path); ++n)
        ;                                /* create mode adds an entry even when the name exists */
    int fd;
    out.buf = stage, out.cap = sizeof stage, out.len = 0, out.total = 0, out.failed = 0;
    if (fm_fs_open(path, MODE_CREATE, &fd)) {
        out.failed = 2;
    } else {
        out.fd = fd;
        build(reason);
        flush();
        if (fm_fs_close(fd))
            out.failed = 3;
    }
    out.fd = -1;
    fm_trace_fs_mute = false;
    ++fm_hang_dumps;
    fm_hang_last_bytes = out.total, fm_hang_last_result = (uint32_t)out.failed;
    fm_trace(FM_EV_HANG_DUMP_DONE, (uint32_t)out.failed, out.total);
}

/* Input hook (xcape.c), every key press. */
void fm_hang_key(unsigned code, unsigned phase)
{
    static uint64_t pending_since, last_dump, presses[PRESSES];
    static bool auto_done;
    if (phase != 0)
        return;
    uint64_t t = ticks(), hz = rate();
    uint32_t reason = 0;
    if (UI_PENDING) {
        if (!pending_since)
            pending_since = t;
        else if (t - pending_since > 15 * hz)
            reason = 1;
    } else {
        pending_since = 0;
    }
    /* BACK closes the MODS menu and steps back in the stock MENU: presses there are navigation, not a
     * request (a freeze while opening MENU leaves a request pending, which the automatic path covers). */
    if (code == KEY_BACK && !fm_xcape_on && !*(const volatile uint32_t *)(menu_cursor + CURSOR_ACTIVE)) {
        for (unsigned i = 0; i + 1 < PRESSES; ++i)
            presses[i] = presses[i + 1];
        presses[PRESSES - 1] = t;
        if (presses[0] && t - presses[0] < 4 * hz)
            reason = 2;
    }
    if (reason == 1 && auto_done)
        reason = 0;
    /* at most once a minute for the automatic dump; BACK x5 every 15 s (a freeze soon after a test dump
     * was lost twice to the minute limit, camera 2026-12-07) */
    if (!reason || (last_dump && t - last_dump < (reason == 2 ? 15 : 60) * hz))
        return;
    uint64_t still = fm_trace_log.still_last;
    bool stuck_still = fm_trace_log.still_depth && t - still > 30 * hz;
    /* BACK x5 is asked for by hand: dump in the quiet window after a shot, and when a still step has run
     * over 10 s (stuck); never in the first 10 s of a running step (a card write mid-save). */
    bool manual_ok = reason == 2 && (!fm_trace_log.still_depth || t - still > 10 * hz);
    if (fm_card_busy() && !stuck_still && !manual_ok)
        return;
    last_dump = t;
    if (reason == 1)
        auto_done = true;
    for (unsigned i = 0; i < PRESSES; ++i)
        presses[i] = 0;
    dump(reason);
}
#else  /* !FM_XC_HANG_DUMP */
void fm_hang_key(unsigned code, unsigned phase)
{
    (void)code, (void)phase;
}

uint32_t fm_hang_build(void *buf, uint32_t cap, uint32_t reason)
{
    (void)buf, (void)cap, (void)reason;
    return 0;
}
#endif
