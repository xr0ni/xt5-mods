/* RAW CROP FILE (FujiMod raw-crop-file, X-T5 port): an XMP sidecar beside the RAF of each shot whose
 * picture is cropped (ASPECT RATIO and/or DIGITAL CROP), so Lightroom / Camera Raw open the RAF with the
 * in-camera crop. The RAF itself is untouched; MATTE is a JPEG-only treatment and is not in the crop.
 *
 * Name: the shot context S holds the file path inline at S + 0x64f0 (48 bytes, "A:\DCIM\100_FUJI\DSCF1234.RAF"),
 * copied there by the file-open step (0x2d11bac -> 0x2d11208), which runs after the Exif header build
 * (it reads the path pointer that build stores at S + 0x6f00). So at the Exif hook the path still names the
 * previous shot: the note keeps that stale path, and the entry is named later, when S + 0x64f0 has changed
 * from it (the next shot's Exif hook, or MENU). Camera run 1 confirmed the name is blank at the hook.
 *
 * Timing: nothing is written on the still task. When MENU next opens (menu.c diag_menu, the context that
 * already writes DIAG.TXT), each queued shot whose RAF exists gets DSCFnnnn.XMP beside it; a JPEG-only
 * shot has no RAF and gets nothing. The queue lives in RAM: power off before opening MENU loses it.
 *
 * The packet is FujiMod's (Lightroom-verified on a real import): crs:HasCrop, crs:AlreadyApplied="False",
 * normalized edges with six decimals. */
#include <stdbool.h>
#include <stdint.h>
#include "api.h"
#include "xpan.h"
#include "trace.h"

enum { MODE_READ = 0, MODE_CREATE = 1 };
enum { QUEUE = 48, NAME = 64, PATH_OFFSET = 0x64f0, PATH_BYTES = 48 };

volatile uint32_t fm_sidecar_counts[5];   /* noted, written, no RAF, never named, dropped (queue full) */
char fm_sidecar_last[64];

struct pending {
    char name[NAME], stale[NAME];
    const volatile uint8_t *shot;                 /* the shot's own context: its path fills in there */
    uint32_t width, height;
    struct fm_aspect_rect r;
    volatile bool named;
};
static struct pending queue[QUEUE];
volatile uint32_t fm_sidecar_queued;     /* non-static: the emulator test empties the queue */
#define queued fm_sidecar_queued

/* "X:\...\NAME.EXT" with printable ASCII only; the length (without the extension's dot) of the stem, or 0. */
static unsigned stem_of(const char *p)
{
    unsigned n = 0, dot = 0;
    while (n < NAME - 1 && p[n]) {
        char c = p[n];
        if (c < 0x20 || c > 0x7e)
            return 0;
        if (c == '.')
            dot = n;
        ++n;
    }
    if (n >= NAME - 1 || n < 8 || p[1] != ':' || p[2] != '\\' || !dot || n - dot != 4)
        return 0;
    return dot;
}

static const volatile uint8_t *last_shot;
static uint64_t noted_at;                         /* cntvct at the last note */
extern uint64_t fm_clock_hz;                      /* datestamp.c: the timer's rate, measured at MENU opens */

static uint64_t ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

/* The camera has had time to finish saving: no shot noted for SIDECAR_IDLE_SECONDS. A burst of RAW+JPEG
 * takes a few seconds to reach the card; opening its files meanwhile hung the menu task (camera run 2).
 * The rate is cntfrq's or the RTC-measured one (about 9.8 MHz on the X-T5), 10 MHz until measured. */
enum { SIDECAR_IDLE_SECONDS = 10 };
bool fm_sidecars_idle(void)
{
    uint64_t hz = fm_clock_hz ? fm_clock_hz : 10000000u;
    return !queued || ticks() - noted_at >= hz * SIDECAR_IDLE_SECONDS;
}

unsigned fm_sidecar_queue_length(void)
{
    return queued < QUEUE ? queued : QUEUE;
}

const char *fm_sidecar_queue_name(unsigned i)
{
    static char out[NAME + 1];
    if (i >= fm_sidecar_queue_length())
        return "-";
    const struct pending *q = &queue[i];
    if (q->named)
        return q->name;
    out[0] = '?';
    unsigned k = 0;
    for (; k < NAME - 1 && q->stale[k]; ++k)
        out[k + 1] = q->stale[k];
    out[k + 1] = 0;
    return out;
}

static void path_now(const volatile uint8_t *shot, char *out)
{
    unsigned n = 0;
    if (shot)
        for (; n < PATH_BYTES && n < NAME - 1 && shot[PATH_OFFSET + n]; ++n)
            out[n] = (char)shot[PATH_OFFSET + n];
    out[n] = 0;
}

static bool same(const char *a, const char *b)
{
    unsigned i = 0;
    while (a[i] && a[i] == b[i])
        ++i;
    return a[i] == b[i];
}

/* Name each unnamed entry from its own shot context once the file step has filled the path there: the
 * path must be a valid name, differ from the one the context held at the note (the previous shot's, or
 * blank), and not already belong to another entry. Only the newest entry of a context can be named
 * (an older one's path is gone). Camera run 3: the path is still blank at the NEXT shot's Exif hook, so
 * this also runs on every live-view frame (framing.c), between shots. Reads memory only. */
static void name_pending(void)
{
    uint32_t n = queued < QUEUE ? queued : QUEUE;
    __asm__ volatile("dmb ish" ::: "memory");    /* entries [0, n) are complete (note publishes after) */
    for (uint32_t i = 0; i < n; ++i) {
        struct pending *q = &queue[i];
        if (q->named || !q->shot)
            continue;
        bool newest = true;
        for (uint32_t j = i + 1; j < n; ++j)
            if (queue[j].shot == q->shot)
                newest = false;
        if (!newest)
            continue;
        char now[NAME];
        path_now(q->shot, now);
        if (!stem_of(now) || same(now, q->stale))
            continue;
        bool taken = false;
        for (uint32_t j = 0; j < n && !taken; ++j)
            taken = queue[j].named && same(now, queue[j].name);
        if (taken)
            continue;
        for (unsigned k = 0; k < NAME; ++k)
            q->name[k] = now[k];
        __asm__ volatile("dmb ish" ::: "memory");
        q->named = true;
        for (unsigned k = 0; k < sizeof fm_sidecar_last; ++k)
            fm_sidecar_last[k] = now[k];
    }
}

void fm_sidecar_name_pending(void)
{
    name_pending();
}

void fm_sidecar_note(const void *shot, unsigned width, unsigned height, struct fm_aspect_rect picture)
{
    last_shot = (const volatile uint8_t *)shot;
    name_pending();                               /* an earlier shot may be named by now */
    noted_at = ticks();
    ++fm_sidecar_counts[0];
    if (queued >= QUEUE) {
        ++fm_sidecar_counts[4];
        return;
    }
    struct pending *q = &queue[queued];
    q->named = false;
    q->shot = last_shot;
    path_now(last_shot, q->stale);
    q->name[0] = 0;
    q->width = width, q->height = height, q->r = picture;
    __asm__ volatile("dmb ish" ::: "memory");     /* the entry is whole before the frame poll sees it */
    ++queued;
}

/* n/d (n <= d) as "0.dddddd" or "1.000000", rounded (FujiMod raw-crop-file xmp.c). */
static char *fraction(char *out, uint32_t n, uint32_t d)
{
    uint32_t whole = n >= d, rest = whole ? 0 : n;
    uint32_t part = rest * 1000u;
    uint32_t digits = part / d * 1000u + ((part % d) * 1000u + d / 2) / d;
    if (digits >= 1000000u)
        whole = 1, digits = 0;
    out[0] = (char)('0' + whole), out[1] = '.';
    for (int i = 7; i >= 2; --i)
        out[i] = (char)('0' + digits % 10), digits /= 10;
    return out + 8;
}

static char *copy(char *out, const char *text)
{
    while (*text)
        *out++ = *text++;
    return out;
}

static const char head[] =
    "<?xpacket begin=\"\xef\xbb\xbf\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
    "<rdf:Description rdf:about=\"\" xmlns:crs=\"http://ns.adobe.com/camera-raw-settings/1.0/\" "
    "crs:Version=\"16.0\" crs:ProcessVersion=\"15.4\" crs:HasSettings=\"True\" crs:CropTop=\"";
static const char *const between[3] = {"\" crs:CropLeft=\"", "\" crs:CropBottom=\"", "\" crs:CropRight=\""};
static const char tail[] =
    "\" crs:CropAngle=\"0\" crs:CropConstrainToWarp=\"0\" crs:HasCrop=\"True\" crs:AlreadyApplied=\"False\"/>"
    "</rdf:RDF></x:xmpmeta>\n<?xpacket end=\"w\"?>\n";

/* The packet for one shot; its length, or 0 for a bad rectangle. Non-static: the emulator test calls it. */
unsigned fm_sidecar_packet(char *out, uint32_t width, uint32_t height, struct fm_aspect_rect r)
{
    const uint32_t edge[4] = {r.top, r.left, r.top + r.height, r.left + r.width};
    const uint32_t size[4] = {height, width, height, width};
    char *at = copy(out, head);
    for (unsigned i = 0; i < 4; ++i) {
        if (!size[i] || edge[i] > size[i])
            return 0;
        if (i)
            at = copy(at, between[i - 1]);
        at = fraction(at, edge[i], size[i]);
    }
    at = copy(at, tail);
    return (unsigned)(at - out);
}

static bool exists(const char *path)
{
    int fd;
    if (fm_fs_open(path, MODE_READ, &fd))
        return false;
    fm_fs_close(fd);
    return true;
}

void fm_sidecars_flush(void)
{
    static char packet[1024];
    fm_sidecar_name_pending();                    /* the last shot is named by now */
    uint32_t n = queued;
    for (uint32_t i = 0; i < n && i < QUEUE; ++i) {
        struct pending *q = &queue[i];
        char path[NAME];
        unsigned stem = q->named ? stem_of(q->name) : 0;
        if (!stem) {
            ++fm_sidecar_counts[3];
            continue;
        }
        for (unsigned k = 0; k < stem; ++k)
            path[k] = q->name[k];
        path[stem] = '.', path[stem + 1] = 'R', path[stem + 2] = 'A', path[stem + 3] = 'F', path[stem + 4] = 0;
        if (!exists(path)) {
            ++fm_sidecar_counts[2];
            continue;
        }
        path[stem + 1] = 'X', path[stem + 2] = 'M', path[stem + 3] = 'P';
        unsigned size = fm_sidecar_packet(packet, q->width, q->height, q->r);
        if (!size)
            continue;
        for (unsigned t = 0; t < 8 && !fm_fs_unlink(path); ++t)
            ;
        int fd;
        if (fm_fs_open(path, MODE_CREATE, &fd))
            continue;
        unsigned done = 0;
        int failed = fm_fs_write(fd, size, packet, &done);
        if (!fm_fs_close(fd) && !failed && done == size)
            ++fm_sidecar_counts[1];
    }
    queued = 0;
}
