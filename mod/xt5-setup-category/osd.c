/* OSD drawing on X-T5 4.31: edit each converted OSD plane before it is installed.
 *
 * The GUI draws into a linear source surface; osd_convert_install (0x1478fec) has the stock
 * converter encode it into run-length lines, waits for completion, then installs the pair as plane
 * 0 (osd_install_plane, BL at 0x147912c). This mod takes that call: the plane is complete and not
 * yet shown, and the next frame is converted again from the untouched source, so overlays never
 * persist in the GUI's pixels. Lines: research/xt5-431/display.md (camera-verified X-T5 records
 * and per-line u16 byte lengths; stride = align16(width) * 4, the LCDC commit's unit). */
#include <stdatomic.h>
#include "x70mod.h"
#include "osd.h"
#include "trace.h"

void fm_xcape_watch(void);
extern int osd_convert_install(int row, int arg);
extern int osd_install_plane(int row, const void *buffer_row, void *primary, uint16_t *lengths, int zero,
                             int arg5);

enum { RUN_BYTES = 5, MAX_RUN = 256, SCRATCH = 3840, MAX_WIDTH = 4096, MAX_RUNS = 400 };   /* SCRATCH = a 960-px plane's stride */

/* All working state is static, not on the stock GUI task's stack (its size is unknown; a 1.4 KB
 * draw frame is the first suspect of the framing_v1 freeze), and owned by one conversion at a
 * time (busy). shortcut: lines of at most SCRATCH bytes (768 records; stock lines measured at most 1,090 bytes)
 * are edited; a busier line is left unchanged. GUI task only. The plane is non-cacheable: a line
 * is read and written whole with 64-bit accesses, edited in these cached copies. */
static uint64_t in_words[SCRATCH / 8], out_words[SCRATCH / 8];
static struct fm_osd_run span[MAX_RUNS];
/* fm_osd_busy: the one-plane lock; fm_osd_frames / fm_osd_closed_frames: planes seen, and seen
 * with MENU closed (menu.c diagnostics). */
volatile uint32_t fm_osd_busy, fm_osd_frames, fm_osd_closed_frames;
extern const volatile unsigned char menu_cursor[];
void fm_menu_park(void);
#define IN ((const uint8_t *)in_words)
#define OUT ((uint8_t *)out_words)

static unsigned emit(unsigned out, const uint8_t *color, unsigned count)
{
    while (count && out != ~0u) {
        unsigned n = count < MAX_RUN ? count : MAX_RUN;
        if (out + RUN_BYTES > SCRATCH)
            return ~0u;
        for (unsigned i = 0; i < 4; ++i)
            OUT[out + i] = color[i];
        OUT[out + 4] = (uint8_t)(n - 1);
        out += RUN_BYTES;
        count -= n;
    }
    return out;
}

bool fm_osd_line(const struct fm_osd *osd, unsigned y, const struct fm_osd_run *runs, unsigned count)
{
    if (y >= osd->height || !count || count > MAX_RUNS)
        return false;
    uint8_t *line = osd->lines + (uintptr_t)y * osd->stride;
    unsigned length = osd->lengths[y];
    if (length % RUN_BYTES || length > osd->stride || length > SCRATCH || ((uintptr_t)line & 7))
        return false;
    unsigned n = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned x0 = runs[i].x0, x1 = runs[i].x1 < osd->width ? runs[i].x1 : osd->width;
        if (x0 >= x1)
            continue;
        if (n && x0 < span[n - 1].x1)
            return false;                     /* unsorted or overlapping */
        span[n++] = (struct fm_osd_run){x0, x1, runs[i].color, runs[i].blend};
    }
    if (!n)
        return false;
    const volatile uint64_t *src = (const volatile uint64_t *)line;
    for (unsigned w = 0; w < (length + 7) / 8; ++w)
        in_words[w] = src[w];

    unsigned out = 0, at = 0, s = 0;
    bool open = false;                        /* span[s] emitted */
    for (unsigned r = 0; r < length && out != ~0u; r += RUN_BYTES) {
        unsigned c = at, b = at + IN[r + 4] + 1u;
        while (c < b && out != ~0u) {
            if (s < n && c >= span[s].x0 && span[s].blend) {      /* mixed over each record it covers */
                unsigned e = b < span[s].x1 ? b : span[s].x1, a = span[s].blend;
                const uint32_t k = span[s].color;
                uint8_t mix[4];
                for (unsigned i = 0; i < 4; ++i) {
                    int o0 = IN[r + i], n0 = (int)((k >> (8 * i)) & 0xff);
                    mix[i] = (uint8_t)(o0 + ((n0 - o0) * (int)a + (n0 >= o0 ? 127 : -127)) / 255);
                }
                out = emit(out, mix, e - c);
                c = e;
                if (c == span[s].x1)
                    ++s;
            } else if (s < n && c >= span[s].x0) {
                if (!open) {
                    const uint32_t k = span[s].color;
                    const uint8_t fill[4] = {(uint8_t)k, (uint8_t)(k >> 8), (uint8_t)(k >> 16), (uint8_t)(k >> 24)};
                    out = emit(out, fill, span[s].x1 - span[s].x0);
                    open = true;
                }
                c = b < span[s].x1 ? b : span[s].x1;
                if (c == span[s].x1) {
                    ++s;
                    open = false;
                }
            } else {
                unsigned e = s < n && span[s].x0 < b ? span[s].x0 : b;
                out = emit(out, &IN[r], e - c);
                c = e;
            }
        }
        at = b;
    }
    if (out == ~0u || out > osd->stride || at != osd->width || s != n)
        return false;                         /* torn or busy line: leave it as converted */
    for (unsigned i = out; i % 8; ++i)
        OUT[i] = 0;                           /* bytes past the length are not decoded */
    volatile uint64_t *dst = (volatile uint64_t *)line;
    for (unsigned w = 0; w < (out + 7) / 8; ++w)
        dst[w] = out_words[w];
    osd->lengths[y] = (uint16_t)out;
    return true;
}

bool fm_osd_under(const struct fm_osd *osd, unsigned y, unsigned x0, unsigned x1, uint32_t color)
{
    if (y >= osd->height)
        return false;
    if (x1 > osd->width)
        x1 = osd->width;
    if (x0 >= x1)
        return false;
    uint8_t *line = osd->lines + (uintptr_t)y * osd->stride;
    unsigned length = osd->lengths[y];
    if (length % RUN_BYTES || length > osd->stride || length > SCRATCH || ((uintptr_t)line & 7))
        return false;
    const volatile uint64_t *src = (const volatile uint64_t *)line;
    for (unsigned w = 0; w < (length + 7) / 8; ++w)
        in_words[w] = src[w];
    const uint8_t fill[4] = {(uint8_t)color, (uint8_t)(color >> 8), (uint8_t)(color >> 16), (uint8_t)(color >> 24)};
    unsigned out = 0, at = 0;
    bool changed = false;
    for (unsigned r = 0; r < length && out != ~0u; r += RUN_BYTES) {
        unsigned b = at + IN[r + 4] + 1u;
        if (IN[r] != 0 || b <= x0 || at >= x1) {    /* opaque (stock info) or outside: copy as is */
            out = emit(out, &IN[r], b - at);
        } else {                                    /* transparent: shade its part inside [x0, x1) */
            unsigned lo = at > x0 ? at : x0, hi = b < x1 ? b : x1;
            if (lo > at)
                out = emit(out, &IN[r], lo - at);
            out = emit(out, fill, hi - lo);
            if (b > hi)
                out = emit(out, &IN[r], b - hi);
            changed = true;
        }
        at = b;
    }
    if (out == ~0u || out > osd->stride || at != osd->width)
        return false;                               /* torn or busy line: leave it as converted */
    if (!changed)
        return true;
    for (unsigned i = out; i % 8; ++i)
        OUT[i] = 0;
    volatile uint64_t *dst = (volatile uint64_t *)line;
    for (unsigned w = 0; w < (out + 7) / 8; ++w)
        dst[w] = out_words[w];
    osd->lengths[y] = (uint16_t)out;
    return true;
}

bool fm_osd_span(const struct fm_osd *osd, unsigned y, unsigned x0, unsigned x1, uint32_t color)
{
    const struct fm_osd_run run = {x0, x1, color};
    return fm_osd_line(osd, y, &run, 1);
}

/* Takeover base: REPLACE line y with one full-width run of `color`, discarding the stock records (unlike
 * fm_osd_line, which overlays and needs the line already to span the width). After this the line spans the
 * full width, so fm_osd_span/fm_osd_line/fm_osd_fill overlay bars and text onto it. Used for a full-screen
 * menu (Xcape UI): a graphite base per line, then bone bars and Michroma text drawn over it. */
bool fm_osd_base(const struct fm_osd *osd, unsigned y, uint32_t color)
{
    if (y >= osd->height)
        return false;
    uint8_t *line = osd->lines + (uintptr_t)y * osd->stride;
    if ((uintptr_t)line & 7)
        return false;
    const uint8_t fill[4] = {(uint8_t)color, (uint8_t)(color >> 8), (uint8_t)(color >> 16), (uint8_t)(color >> 24)};
    unsigned out = emit(0, fill, osd->width);
    if (out == ~0u || out > osd->stride)
        return false;
    for (unsigned i = out; i % 8; ++i)
        OUT[i] = 0;                               /* bytes past the length are not decoded */
    volatile uint64_t *dst = (volatile uint64_t *)line;
    for (unsigned w = 0; w < (out + 7) / 8; ++w)
        dst[w] = out_words[w];
    osd->lengths[y] = (uint16_t)out;
    return true;
}

void fm_osd_fill(const struct fm_osd *osd, unsigned x0, unsigned y0, unsigned x1, unsigned y1, uint32_t color)
{
    for (unsigned y = y0; y < y1 && y < osd->height; ++y)
        fm_osd_span(osd, y, x0, x1, color);
}

void fm_osd_frame(const struct fm_osd *osd, unsigned x0, unsigned y0, unsigned x1, unsigned y1,
                  unsigned thickness, uint32_t color)
{
    if (x1 <= x0 + 2 * thickness || y1 <= y0 + 2 * thickness) {
        fm_osd_fill(osd, x0, y0, x1, y1, color);
        return;
    }
    fm_osd_fill(osd, x0, y0, x1, y0 + thickness, color);
    fm_osd_fill(osd, x0, y1 - thickness, x1, y1, color);
    for (unsigned y = y0 + thickness; y < y1 - thickness && y < osd->height; ++y) {
        const struct fm_osd_run sides[2] = {{x0, x0 + thickness, color}, {x1 - thickness, x1, color}};
        fm_osd_line(osd, y, sides, 2);
    }
}

/* ui_mode (symbols.tsv 0x25f4f18; ui_commit_pending_frame_mode 0x1307940 rotates the words: pending +0xc
 * -> current +0 -> previous +4 -> older +8): 3 REC, 4 PLAY, 5 SETUP_REC, 6 SETUP_PLAY. Overlays are
 * for the shooting screen only, so planes are drawn on while the current mode is REC; playback (and,
 * to be confirmed on the camera, review and the power-off screen) are left stock. */
#define UI_MODE ((const volatile uint32_t *)0x25f4f18)
enum { UI_MODE_REC = 3, MODE_RING = 16 };
volatile uint32_t fm_osd_mode_log[MODE_RING][4], fm_osd_mode_changes, fm_osd_skipped_frames;
static uint32_t mode_last[3] = {~0u, ~0u, ~0u};

static bool shooting_screen(void)
{
    uint32_t cur = UI_MODE[0], prev = UI_MODE[1], pend = UI_MODE[3];
    if (cur != mode_last[0] || prev != mode_last[1] || pend != mode_last[2]) {
        volatile uint32_t *e = fm_osd_mode_log[fm_osd_mode_changes % MODE_RING];
        e[0] = fm_osd_frames, e[1] = cur, e[2] = prev, e[3] = pend;
        ++fm_osd_mode_changes;
        mode_last[0] = cur, mode_last[1] = prev, mode_last[2] = pend;
    }
    return cur == UI_MODE_REC;
}

/* Section 5 reload (mod/xt5-core/core.c, rehook): the camera puts APP_B back from flash ~21.5-25 s after
 * power-on, undoing 14 of our hook words (opening MODS, its input, every still effect). This hook is in
 * APP_A, which is never reloaded, and runs on every displayed frame, so it asks the core to check them each
 * time: 14 word reads while all is well. The core writes the slot at load (XCAPE.BIN header, last word). */
uint32_t (*volatile fm_core_rehook)(void);
volatile uint32_t fm_rehooks, fm_rehook_refused;   /* for DIAG.TXT */

static void rehook_check(void)
{
    uint32_t (*rehook)(void) = fm_core_rehook;
    uint32_t r = rehook ? rehook() : 0;
    if (r < 2)
        return;
    if (r == 2)
        ++fm_rehooks;
    else
        ++fm_rehook_refused;
    fm_trace(FM_EV_REHOOK, r, fm_osd_frames);
}

int fm_osd_install(int row, const void *buffer_row, void *primary, uint16_t *lengths, int zero, int arg5)
{
    const uint16_t *size = buffer_row;
    ++fm_osd_frames;
    rehook_check();                           /* first: the hooks below and the still path rely on them */
    fm_menu_park();                           /* menu.c: MENU closed inside MOD MENU */
    if (!*(const volatile uint32_t *)(menu_cursor + 0x1ab8))
        ++fm_osd_closed_frames;
    bool shooting = shooting_screen();
    fm_trace_osd_frame(shooting);             /* trace.h: display heartbeat; FF80 opt-in on the shooting screen */
    fm_xcape_watch();                         /* xcape.c: open timing (stock menu up) for the trace */
    if (!shooting)
        ++fm_osd_skipped_frames;
    if (shooting && size && primary && lengths && size[0] && size[0] <= MAX_WIDTH && size[1] &&
        !atomic_exchange_explicit((atomic_uint *)&fm_osd_busy, 1, memory_order_acquire)) {
        const struct fm_osd osd = {primary, lengths, size[0], size[1], ((size[0] + 15u) & ~15u) * 4u};
        fm_osd_draw(&osd);                    /* another plane converting meanwhile is left as is */
        atomic_store_explicit((atomic_uint *)&fm_osd_busy, 0, memory_order_release);
    }
    return osd_install_plane(row, buffer_row, primary, lengths, zero, arg5);
}
X70_HOOK_CALL(osd_convert_install, osd_install_plane, 1, fm_osd_install);

/* REPAINT ON DEMAND (Xcape). The OSD above is only converted when the stock GUI presents a frame, and Xcape
 * consumes its keys, so on a still shooting screen nothing asks for a frame: a press showed up only on the
 * next stock repaint, 0.1 s to tens of seconds later (camera timing over a session: most presses 3..28 s).
 * Camera runs then measured press -> drawn frame at ~25 ms with the flush below. */
/* Ask for one more frame, the way the shooting screen asks for its own (camera run gfxprobe-run1: 29 of its
 * 30 frames came from gui_flush 0x524f0a4, which the screen tick calls as gui_flush(0) when something
 * changed). Mark the screen pending and flush: the stock surface is submitted again, the OSD converted, and
 * Xcape drawn on it. Skipped while a flush is in flight (that frame is still to be converted and draws the
 * newest Xcape state), while the stock tick is paused, and outside the shooting screen. RAM only. */
#define GUI_PAUSED  ((volatile uint32_t *)0x25b0e3cu)   /* 0x259e0f8 + 0x10000 + 0x2d44 */
#define GUI_BUSY    ((volatile uint32_t *)0x25b0e40u)   /* + 0x2d48 */
#define GUI_PENDING ((volatile uint32_t *)0x25b0e54u)   /* + 0x2d5c */
/* gui_flush lives in section 6, which the camera loads from its own flash (it is zero in the card image),
 * so the build cannot check it: the first use hashes the code in RAM (FNV-1a 64 over its 62 words) and never
 * calls it unless that matches stock 4.31. */
#define GUI_FLUSH 0x524f0a4u
#define GUI_FLUSH_WORDS 62
#define GUI_FLUSH_FNV 0x2b131cde1b8ece2cull          /* FNV-1a 64 of the stock 4.31 bytes */
static int gui_flush_state;                  /* 0 unchecked, 1 matches stock, -1 differs: never call */
static uint32_t repaint_owed, repaint_owed_frames;
typedef int (*gui_flush_fn)(void (*done)(void));
extern volatile uint32_t fm_xc_live;          /* xcape.c: 0 in the emulator (no section 6, no GUI) */
void fm_osd_repaint(void)
{
    if (!fm_xc_live)
        return;
    if (!gui_flush_state) {
        const volatile uint32_t *code = (const volatile uint32_t *)(uintptr_t)GUI_FLUSH;
        uint64_t h = 0xcbf29ce484222325ull;
        for (unsigned i = 0; i < GUI_FLUSH_WORDS; ++i)
            for (unsigned k = 0; k < 4; ++k)
                h = (h ^ ((code[i] >> (8 * k)) & 0xff)) * 0x100000001b3ull;
        gui_flush_state = h == GUI_FLUSH_FNV ? 1 : -1;
    }
    if (gui_flush_state < 0) {
        return;
    }
    if (UI_MODE[0] != UI_MODE_REC || *GUI_PAUSED) {
        return;
    }
    if (*GUI_BUSY) {                         /* a frame is in flight; it may already be past our state */
        if (!repaint_owed)
            repaint_owed_frames = fm_osd_frames;
        repaint_owed = 1;
        return;
    }
    repaint_owed = 0;
    *GUI_PENDING = 1;
    ((gui_flush_fn)(uintptr_t)GUI_FLUSH)(0);
}

/* A request skipped because a frame was in flight: on the next input event (normally that key's own
 * release, ~0.1 s later), if no plane has been converted since, the change may not be on screen yet, so
 * ask again. If one has, that frame drew the newest Xcape state: nothing owed. */
void fm_osd_repaint_owed(void)
{
    if (!repaint_owed)
        return;
    if (fm_osd_frames != repaint_owed_frames) {
        repaint_owed = 0;
        return;
    }
    fm_osd_repaint();
}
