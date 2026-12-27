/* AirDrop menu for the X-T5: pick a photo on the SD card, pick a nearby AirDrop receiver,
 * send. Built as a Game Boy-shaped payload (AIRDROP.BIN) that doom-gfx's resident side runs as its
 * third game: the same header, key buttons and per-line drawing (gb-gfx/payload.c), with the
 * cartridge pointer standing for the resident side's services (airdrop_window.h). No camera
 * address in here.
 *
 * The camera's Linux side does the radio work (adsend -B over the AWDL link that OWL keeps):
 * it lists receivers into the shared window while this menu asks for it, takes the photo from the
 * window a chunk at a time and AirDrops it. While the receiver list is open the resident side puts
 * the Apple AirDrop advert in the body's BLE advert, which is what makes Macs and iPhones open
 * their AirDrop listeners.
 *
 * Screen: the panel's own resolution, 1024 x 640 OSD pixels, one plane line per screen line (the
 * host puts it from plane line 12). Each line goes out as runs of equal colour, so a line of text
 * stays within the 4096-byte plane line. Text is 16 x 32 cells from font.generated.h: 64 columns,
 * 20 rows. (Until 2026-12-10: 200 x 144 at 4x, 6 x 12 cells; owner: too coarse.) */
#include <stdint.h>
#include <stddef.h>
#include "airdrop_window.h"
#include "font.generated.h"

/* memcpy/memcmp come from mem.c in the xt5-mods image; memset is the stock firmware symbol. */
void *memcpy(void *to, const void *from, size_t n);
void *memset(void *to, int value, size_t n);
int memcmp(const void *a, const void *b, size_t n);

enum {
    WIDTH = 960, HEIGHT = 640, SCALE = 1,
    OSD_WIDTH = 960,
    LEFT = (OSD_WIDTH - WIDTH * SCALE) / 2,
    RIGHT = OSD_WIDTH - LEFT - WIDTH * SCALE,
    LINE_BYTES = AW_SHADOW_LINE, /* the host's room per line (shared with the blit hook) */
    COLS = WIDTH / FONT_W, ROWS = HEIGHT / FONT_H, LIST_ROWS = ROWS - 2,
    MAX_PHOTOS = 512, MAX_FOLDERS = 32,
    LOG_BYTES = 1024,
    ALIVE_TICKS = 300, /* clock100: the service's beat must have moved within 3 s */
};
/* The sending screen's changing rows (see encode_line). */
enum { BAR_Y = 4 * FONT_H + 2, BAR_H = 16, STATUS_Y = 6 * FONT_H, STATUS_FINE = 640 };
_Static_assert((WIDTH - 2 * FONT_W) % 4 == 0 && FONT_W % 4 == 0, "bar edges on the 4-pixel grid");
_Static_assert(5 * (STATUS_FINE + (WIDTH - STATUS_FINE) / 4) <= LINE_BYTES, "status line fits");

/* Colours as runs take them: alpha | blue << 8 | green << 16 | red << 24. */
#define RGB(r, g, b) (0xffu | (uint32_t)(b) << 8 | (uint32_t)(g) << 16 | (uint32_t)(r) << 24)
#define BLACK RGB(0, 0, 0)
#define BG RGB(18, 18, 22)
#define TITLE_BG RGB(10, 132, 255)
#define BAR RGB(58, 58, 66)
#define WHITE RGB(240, 240, 245)
#define GREY RGB(150, 150, 160)
#define GREEN RGB(48, 209, 88)
#define RED RGB(255, 69, 58)

/* memcpy/memcmp come from mem.c in the xt5-mods image; memset is the stock firmware symbol. */

static const struct airdrop_host *host;
/* X-T5: the framebuffer and change shadow live in the low hole airdrop.c maps (airdrop_window.h),
 * because the mod's own image/BSS is under a megabyte. The host maps exactly these blocks. */
static uint32_t (* const screen)[WIDTH] = (uint32_t (*)[WIDTH])AW_FB_PHYS;
static uint8_t (* const shadow)[LINE_BYTES] = (uint8_t (*)[LINE_BYTES])AW_SHADOW_PHYS;
static uint16_t shadow_bytes[HEIGHT];
static char log_text[LOG_BYTES];
static unsigned log_at;

struct photo {
    char folder[16], name[16];
    uint32_t size;
    uint8_t marked; /* checked for a multi-photo send */
};
_Static_assert(AW_R_LIST + AW_MAX_SEND * AW_ENT <= AW_DATA, "send list inside the RTOS half");
static struct photo photos[MAX_PHOTOS];
static unsigned photo_count, photo_cursor, photo_top, marked_count;
static uint32_t marked_bytes;
static const char *photo_note; /* one-line footer note (a refused mark), until the next key */
static unsigned device_cursor;

enum { PHOTOS, DEVICES, SENDING };
/* Camera Linux bring-up (below the drawing). */
enum { UP_IDLE, UP_PROBE, UP_WAIT, UP_CHECK, UP_POWER, UP_MC, UP_FILES, UP_RUN, UP_DONE, UP_FAILED };
static unsigned up_stage, up_file, up_tries;
static uint32_t up_at; /* clock100 of the Linux start (or of the menu start when it was up) */
static const char *up_status(void);
static char up_line[40];   /* last line of /tmp/ad/status (up.sh / watcher) */
static unsigned mode;
static unsigned pressed; /* buttons pressed since the last step, bit per button */
static int dirty = 1;

/* The window, and what was last seen of the Linux side. */
static uint32_t beat, beat_clock, list_seq, now;
static int service_seen;
/* The send in progress. */
static int fd = -1;
static uint32_t send_seq, sent, total, chunk_wait;
/* Pre-copy: pre_want from Q until the service runs, then preloading while ours is fed (pre_seq). */
static uint32_t pre_seq;
static int pre_want, preloading;
/* Records for the first camera run: list open to the first receiver, the pre-copy's time, and the
   longest gap between two UI ticks while the list was fed (all 1/100 s). */
static uint32_t list_at, pre_at, pre_gap, pre_last;
static int first_rx_logged, pre_logged;
/* The photos of this send, in order (indexes into photos[]), and the one being fed. */
static unsigned send_list[AW_MAX_SEND], send_count, send_file;
static uint32_t file_left;
static char send_name[AW_NAME], send_device[44];

static void log_line(const char *text, uint32_t a)
{
    char line[96];
    unsigned n = 0;
    while (*text && n < 80)
        line[n++] = *text++;
    line[n++] = ' ';
    for (int s = 28; s >= 0; s -= 4)
        line[n++] = "0123456789abcdef"[(a >> s) & 15];
    line[n++] = '\n';
    for (unsigned i = 0; i < n; ++i)
        log_text[(log_at + i) % LOG_BYTES] = line[i];
    log_at += n;
}

static const char *payload_log(unsigned *printed)
{
    *printed = log_at;
    return log_text;
}

/* --- the window --- */

static volatile uint32_t *word(unsigned offset)
{
    return (volatile uint32_t *)(host->window + offset);
}

static void flush(unsigned from, unsigned to)
{
    if (host->flush)
        host->flush((unsigned long)(uintptr_t)host->window + from,
                    (unsigned long)(uintptr_t)host->window + to);
}

static void put_word(unsigned offset, uint32_t value)
{
    *word(offset) = value;
    flush(offset & ~63u, (offset & ~63u) + 64);
}

static void copy_string(char *to, const volatile uint8_t *from, unsigned cap)
{
    unsigned i = 0;
    for (; i + 1 < cap && from[i]; ++i)
        to[i] = (char)from[i];
    to[i] = 0;
}

static int alive(void)
{
    return service_seen && now - beat_clock < ALIVE_TICKS;
}

static unsigned device_count(void)
{
    unsigned n = *word(AW_L_COUNT);
    return alive() && *word(AW_L_MAGIC) == AW_LX ? (n > AW_MAX_DEV ? AW_MAX_DEV : n) : 0;
}

static void read_linux(void)
{
    flush(0, AW_R_MAGIC);
    if (*word(AW_L_MAGIC) == AW_LX && *word(AW_L_BEAT) != beat) {
        beat = *word(AW_L_BEAT);
        beat_clock = now;
        if (!service_seen) {
            dirty = 1;
            log_line("service beat, ticks after the start", now - up_at);
        }
        service_seen = 1;
    }
    if (*word(AW_L_LIST_SEQ) != list_seq) {
        list_seq = *word(AW_L_LIST_SEQ);
        if (mode == DEVICES)
            dirty = 1;
    }
}

/* --- the photos --- */

/* The files the camera writes that AirDrop can carry: JPG, HIF (HEIF), RAF, TIF, MOV, MP4. */
static int sendable(const char *s)
{
    static const char ext[][4] = {"jpg", "hif", "raf", "tif", "mov", "mp4"};
    unsigned n = 0;
    while (s[n])
        ++n;
    if (n < 4 || s[n - 4] != '.')
        return 0;
    const char *e = s + n - 3;
    for (unsigned i = 0; i < sizeof ext / sizeof ext[0]; ++i)
        if ((e[0] | 32) == ext[i][0] && (e[1] | 32) == ext[i][1] && (e[2] | 32) == ext[i][2])
            return 1;
    return 0;
}

static int name_cmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        ++a, ++b;
    return (uint8_t)*a - (uint8_t)*b;
}

static void path_of(char *out, const char *folder, const char *name)
{
    const char *parts[4] = {"A:\\DCIM\\", folder, name ? "\\" : "", name ? name : ""};
    unsigned n = 0;
    for (unsigned p = 0; p < 4; ++p)
        for (const char *s = parts[p]; *s && n < 63; ++s)
            out[n++] = *s;
    out[n] = 0;
}

/* Newest first: folders and names count up, so descending order of (folder, name). */
static int newer(const struct photo *a, const struct photo *b)
{
    int f = name_cmp(a->folder, b->folder);
    return f ? f > 0 : name_cmp(a->name, b->name) > 0;
}

/* Photos come from FUJIMOD\PHOTOS.IDX, not a live DCIM walk: fs_dir_open/read exhausts this body's
 * fs handle pool / hangs the worker task (the same snag recipe_cat.c hit and solved with
 * RECIPES.IDX). The card builder writes one "FOLDER<TAB>NAME<TAB>SIZE" line per DCIM file; the
 * worker reads the whole file into RAM before init(), and init itself makes no FS call. */
static void scan_photos(void)
{
    const char *idx = (const char *)host->index;
    unsigned total = host->index_len;
    photo_count = 0;
    if (!idx || !total) {
        log_line("no PHOTOS.IDX", 0);
        marked_count = marked_bytes = 0;
        return;
    }
    unsigned p = 0;
    while (p < total) {
        struct photo ph;
        ph.marked = 0;
        unsigned k = 0;
        while (p < total && idx[p] != '\t' && idx[p] != '\n' && idx[p] != '\r') {
            if (k + 1 < sizeof ph.folder) ph.folder[k++] = idx[p];
            ++p;
        }
        ph.folder[k] = 0;
        if (p < total && idx[p] == '\t') ++p;
        k = 0;
        while (p < total && idx[p] != '\t' && idx[p] != '\n' && idx[p] != '\r') {
            if (k + 1 < sizeof ph.name) ph.name[k++] = idx[p];
            ++p;
        }
        ph.name[k] = 0;
        if (p < total && idx[p] == '\t') ++p;
        uint64_t size = 0;
        while (p < total && idx[p] >= '0' && idx[p] <= '9')
            size = size * 10u + (unsigned)(idx[p++] - '0');
        while (p < total && idx[p] != '\n') ++p;
        if (p < total) ++p;
        if (!ph.folder[0] || !ph.name[0] || !sendable(ph.name) || !size || size > 0xffffffffu)
            continue;
        ph.size = (uint32_t)size;
        /* insertion, newest first; when full, the oldest drops out */
        if (photo_count == MAX_PHOTOS && !newer(&ph, &photos[MAX_PHOTOS - 1]))
            continue;
        unsigned i = photo_count < MAX_PHOTOS ? photo_count++ : MAX_PHOTOS - 1;
        while (i && newer(&ph, &photos[i - 1])) {
            photos[i] = photos[i - 1];
            --i;
        }
        photos[i] = ph;
    }
    log_line("photos", photo_count);
    marked_count = marked_bytes = 0;
}

/* --- drawing --- */

static void fill(unsigned x, unsigned y, unsigned w, unsigned h, uint32_t c)
{
    for (unsigned j = y; j < y + h && j < HEIGHT; ++j)
        for (unsigned i = x; i < x + w && i < WIDTH; ++i)
            screen[j][i] = c;
}

static uint32_t mix(uint32_t fg, uint32_t bg, unsigned cover)
{
    uint32_t out = 0xff;
    for (unsigned s = 8; s < 32; s += 8) {
        unsigned f = (fg >> s) & 255, b = (bg >> s) & 255;
        out |= ((b * (3 - cover) + f * cover) / 3) << s;
    }
    return out;
}

/* Receiver names arrive as UTF-8. The bitmap font has ASCII only: Latin letters with accents fold
 * to their base letter, a few symbols to ASCII, combining marks and zero width characters are
 * dropped, everything else becomes one '?' per UTF-8 character (not per byte). */
static unsigned utf8_next(const uint8_t *s, uint32_t *cp)
{
    uint8_t c = s[0];
    if (c < 0x80) { *cp = c; return 1; }
    unsigned n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 0;
    if (!n) { *cp = 0xFFFD; return 1; }
    static const uint8_t mask[5] = {0, 0, 0x1F, 0x0F, 0x07};
    uint32_t v = c & mask[n];
    for (unsigned i = 1; i < n; ++i) {
        if ((s[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return 1; }
        v = (v << 6) | (s[i] & 0x3F);
    }
    *cp = v;
    return n;
}

static unsigned fold(uint32_t cp, char o[3])
{
    if (cp >= 0x20 && cp <= 0x7E) { o[0] = (char)cp; return 1; }
    switch (cp) {
    case 0x00A0: o[0] = ' '; return 1;
    case 0x00AB: o[0] = '<'; return 1;
    case 0x00AF: o[0] = '-'; return 1;
    case 0x00B0: o[0] = 'o'; return 1;
    case 0x00B7: o[0] = '.'; return 1;
    case 0x00BB: o[0] = '>'; return 1;
    case 0x00C0: case 0x00C1: case 0x00C2: case 0x00C3: case 0x00C4: case 0x00C5: o[0] = 'A'; return 1;
    case 0x00C6: o[0] = 'A'; o[1] = 'E'; return 2;
    case 0x00C7: o[0] = 'C'; return 1;
    case 0x00C8: case 0x00C9: case 0x00CA: case 0x00CB: o[0] = 'E'; return 1;
    case 0x00CC: case 0x00CD: case 0x00CE: case 0x00CF: o[0] = 'I'; return 1;
    case 0x00D1: o[0] = 'N'; return 1;
    case 0x00D2: case 0x00D3: case 0x00D4: case 0x00D5: case 0x00D6: case 0x00D8: o[0] = 'O'; return 1;
    case 0x00D7: o[0] = 'x'; return 1;
    case 0x00D9: case 0x00DA: case 0x00DB: case 0x00DC: o[0] = 'U'; return 1;
    case 0x00DD: o[0] = 'Y'; return 1;
    case 0x00DF: o[0] = 's'; o[1] = 's'; return 2;
    case 0x00E0: case 0x00E1: case 0x00E2: case 0x00E3: case 0x00E4: case 0x00E5: o[0] = 'a'; return 1;
    case 0x00E6: o[0] = 'a'; o[1] = 'e'; return 2;
    case 0x00E7: o[0] = 'c'; return 1;
    case 0x00E8: case 0x00E9: case 0x00EA: case 0x00EB: o[0] = 'e'; return 1;
    case 0x00EC: case 0x00ED: case 0x00EE: case 0x00EF: o[0] = 'i'; return 1;
    case 0x00F1: o[0] = 'n'; return 1;
    case 0x00F2: case 0x00F3: case 0x00F4: case 0x00F5: case 0x00F6: case 0x00F8: o[0] = 'o'; return 1;
    case 0x00F7: o[0] = '/'; return 1;
    case 0x00F9: case 0x00FA: case 0x00FB: case 0x00FC: o[0] = 'u'; return 1;
    case 0x00FD: case 0x00FF: o[0] = 'y'; return 1;
    case 0x0100: case 0x0102: case 0x0104: o[0] = 'A'; return 1;
    case 0x0101: case 0x0103: case 0x0105: o[0] = 'a'; return 1;
    case 0x0106: case 0x0108: case 0x010A: case 0x010C: o[0] = 'C'; return 1;
    case 0x0107: case 0x0109: case 0x010B: case 0x010D: o[0] = 'c'; return 1;
    case 0x010E: case 0x0110: o[0] = 'D'; return 1;
    case 0x010F: case 0x0111: o[0] = 'd'; return 1;
    case 0x0112: case 0x0114: case 0x0116: case 0x0118: case 0x011A: o[0] = 'E'; return 1;
    case 0x0113: case 0x0115: case 0x0117: case 0x0119: case 0x011B: o[0] = 'e'; return 1;
    case 0x011C: case 0x011E: case 0x0120: case 0x0122: o[0] = 'G'; return 1;
    case 0x011D: case 0x011F: case 0x0121: case 0x0123: o[0] = 'g'; return 1;
    case 0x0124: case 0x0126: o[0] = 'H'; return 1;
    case 0x0125: case 0x0127: o[0] = 'h'; return 1;
    case 0x0128: case 0x012A: case 0x012C: case 0x012E: case 0x0130: o[0] = 'I'; return 1;
    case 0x0129: case 0x012B: case 0x012D: case 0x012F: case 0x0131: o[0] = 'i'; return 1;
    case 0x0134: o[0] = 'J'; return 1;
    case 0x0135: o[0] = 'j'; return 1;
    case 0x0139: case 0x013B: case 0x013D: case 0x0141: o[0] = 'L'; return 1;
    case 0x013A: case 0x013C: case 0x013E: case 0x0142: o[0] = 'l'; return 1;
    case 0x0143: case 0x0145: case 0x0147: o[0] = 'N'; return 1;
    case 0x0144: case 0x0146: case 0x0148: case 0x0149: o[0] = 'n'; return 1;
    case 0x014C: case 0x014E: case 0x0150: case 0x0152: o[0] = 'O'; return 1;
    case 0x014D: case 0x014F: case 0x0151: case 0x0153: o[0] = 'o'; return 1;
    case 0x0154: case 0x0156: case 0x0158: o[0] = 'R'; return 1;
    case 0x0155: case 0x0157: case 0x0159: o[0] = 'r'; return 1;
    case 0x015A: case 0x015C: case 0x015E: case 0x0160: o[0] = 'S'; return 1;
    case 0x015B: case 0x015D: case 0x015F: case 0x0161: o[0] = 's'; return 1;
    case 0x0162: case 0x0164: case 0x0166: o[0] = 'T'; return 1;
    case 0x0163: case 0x0165: case 0x0167: o[0] = 't'; return 1;
    case 0x0168: case 0x016A: case 0x016C: case 0x016E: case 0x0170: case 0x0172: o[0] = 'U'; return 1;
    case 0x0169: case 0x016B: case 0x016D: case 0x016F: case 0x0171: case 0x0173: o[0] = 'u'; return 1;
    case 0x0174: o[0] = 'W'; return 1;
    case 0x0175: o[0] = 'w'; return 1;
    case 0x0176: case 0x0178: o[0] = 'Y'; return 1;
    case 0x0177: o[0] = 'y'; return 1;
    case 0x0179: case 0x017B: case 0x017D: o[0] = 'Z'; return 1;
    case 0x017A: case 0x017C: case 0x017E: o[0] = 'z'; return 1;
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: o[0] = '-'; return 1;
    case 0x2018: case 0x2019: case 0x201A: case 0x201B: o[0] = '\''; return 1;
    case 0x201C: case 0x201D: case 0x201E: case 0x201F: o[0] = '"'; return 1;
    case 0x2022: o[0] = '*'; return 1;
    case 0x2026: o[0] = '.'; return 1;
    case 0x2039: o[0] = '<'; return 1;
    case 0x203A: o[0] = '>'; return 1;
    case 0x2190: o[0] = '<'; return 1;
    case 0x2191: o[0] = '^'; return 1;
    case 0x2192: o[0] = '>'; return 1;
    case 0x2193: o[0] = 'v'; return 1;
    case 0x2605: case 0x2606: o[0] = '*'; return 1;
    default: break;
    }
    if (cp >= 0x0300 && cp <= 0x036F) return 0;                  /* combining marks */
    if (cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) return 0;
    o[0] = '?';
    return 1;
}

/* Display cells a string takes (UTF-8 aware; the same fold text() draws). */
static unsigned cells(const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    unsigned n = 0;
    while (*p) {
        uint32_t cp;
        unsigned u = utf8_next(p, &cp);
        char o[3];
        n += fold(cp, o);
        p += u;
    }
    return n;
}

/* Text at cell column col, pixel row y, at most max cells; returns cells used. */
static unsigned text(unsigned col, unsigned y, const char *s, unsigned max, uint32_t fg, uint32_t bg)
{
    const uint8_t *p = (const uint8_t *)s;
    unsigned n = 0;
    while (*p) {
        uint32_t cp;
        unsigned u = utf8_next(p, &cp);
        p += u;
        char o[3];
        unsigned on = fold(cp, o);
        if (!on)
            continue;
        unsigned c = (uint8_t)o[0];
        if (c < 32 || c > 126) c = '?';
        if (n >= max || col + n >= COLS)
            break;
        const unsigned int *g = font_rows[c - FONT_FIRST];
        unsigned x0 = (col + n) * FONT_W + (WIDTH - COLS * FONT_W) / 2;
        for (unsigned j = 0; j < FONT_H && y + j < HEIGHT; ++j)
            for (unsigned i = 0; i < FONT_W; ++i)
                screen[y + j][x0 + i] = mix(fg, bg, (g[j] >> (2 * i)) & 3);
        ++n;
        if (on > 1 && n < max && col + n < COLS) {
            unsigned c2 = (uint8_t)o[1];
            if (c2 < 32 || c2 > 126) c2 = '?';
            g = font_rows[c2 - FONT_FIRST];
            x0 = (col + n) * FONT_W + (WIDTH - COLS * FONT_W) / 2;
            for (unsigned j = 0; j < FONT_H && y + j < HEIGHT; ++j)
                for (unsigned i = 0; i < FONT_W; ++i)
                    screen[y + j][x0 + i] = mix(fg, bg, (g[j] >> (2 * i)) & 3);
            ++n;
        }
    }
    return n;
}

static unsigned length(const char *s)
{
    unsigned n = 0;
    while (s[n])
        ++n;
    return n;
}

static void number(char *out, uint32_t v)
{
    char t[12];
    unsigned n = 0;
    do
        t[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n)
        *out++ = t[--n];
    *out = 0;
}

static void size_text(char *out, uint32_t bytes)
{
    /* "12.3 MB" or "456 KB" */
    if (bytes >= 1000000) {
        number(out, bytes / 1000000);
        unsigned n = length(out);
        out[n++] = '.';
        out[n++] = (char)('0' + bytes / 100000 % 10);
        memcpy(out + n, " MB", 4);
    } else {
        number(out, (bytes + 999) / 1000);
        unsigned n = length(out);
        memcpy(out + n, " KB", 4);
    }
}

static void row_bar(unsigned row, int selected)
{
    fill(0, row * FONT_H, WIDTH, FONT_H, selected ? BAR : BG);
}

static void title(const char *s, const char *right)
{
    fill(0, 0, WIDTH, FONT_H, TITLE_BG);
    text(1, 0, s, COLS - 2, WHITE, TITLE_BG);
    if (right) {
        unsigned n = length(right);
        text(COLS - 1 - n, 0, right, n, WHITE, TITLE_BG);
    }
}

static void footer(const char *s, uint32_t colour)
{
    fill(0, (ROWS - 1) * FONT_H, WIDTH, FONT_H, BG);
    text(1, (ROWS - 1) * FONT_H, s, COLS - 2, colour, BG);
}

static void draw_photos(void)
{
    char count[40];
    if (marked_count) {
        unsigned n = 0;
        number(count, marked_count);
        while (count[n]) ++n;
        for (const char *t = " marked of "; *t; ++t) count[n++] = *t;
        number(count + n, photo_count);
    } else {
        number(count, photo_count);
    }
    title("AirDrop: choose photos", count);
    if (!photo_count) {
        text(1, 3 * FONT_H, "No photos or videos on the SD card", COLS - 2, GREY, BG);
        footer("REC: leave", GREY);
        return;
    }
    if (photo_cursor < photo_top)
        photo_top = photo_cursor;
    if (photo_cursor >= photo_top + LIST_ROWS)
        photo_top = photo_cursor - LIST_ROWS + 1;
    for (unsigned r = 0; r < LIST_ROWS && photo_top + r < photo_count; ++r) {
        const struct photo *p = &photos[photo_top + r];
        int sel = photo_top + r == photo_cursor;
        uint32_t bg = sel ? BAR : BG;
        row_bar(r + 1, sel);
        unsigned y = (r + 1) * FONT_H;
        text(1, y, p->marked ? "[x]" : "[ ]", 3, p->marked ? GREEN : GREY, bg);
        unsigned c = text(5, y, p->folder, 12, GREY, bg);
        text(7 + c, y, p->name, COLS - 20 - c, p->marked ? GREEN : WHITE, bg);
        char s[16];
        size_text(s, p->size);
        text(COLS - 1 - length(s), y, s, 10, GREY, bg);
    }
    const char *up = up_status();
    if (photo_note)
        footer(photo_note, RED);
    else
        footer(up ? up : marked_count ? "OK: mark   Q: send marked   Fn1: clear   REC: leave"
                                      : "OK: mark   Q: send this one   REC: leave",
               up_stage == UP_FAILED || (up && up[0] == 'F') ? RED : GREY);
}

static void device_row(unsigned i, char *name, char *model)
{
    const volatile uint8_t *d = host->window + AW_L_DEV + i * AW_DEV;
    copy_string(name, d + 4, 44);
    copy_string(model, d + 48, 16);
}

static void draw_devices(void)
{
    const struct photo *p = &photos[photo_cursor];
    char what[24];
    if (marked_count > 1) {
        number(what, marked_count);
        unsigned n = 0;
        while (what[n]) ++n;
        for (const char *t = " photos"; *t; ++t) what[n++] = *t;
        what[n] = 0;
    }
    if (marked_count == 1)
        for (unsigned i = 0; i < photo_count; ++i)
            if (photos[i].marked)
                p = &photos[i];
    title("AirDrop: send to", marked_count > 1 ? what : p->name);
    unsigned n = device_count();
    if (device_cursor >= n && n)
        device_cursor = n - 1;
    const char *up = up_status();
    if (host->ble_ready && !host->ble_ready()) {
        text(1, 2 * FONT_H, "Bluetooth is off", COLS - 2, RED, BG);
        text(1, 3 * FONT_H, "Receivers wake on the camera's", COLS - 2, GREY, BG);
        text(1, 4 * FONT_H, "Bluetooth advert: turn it on.", COLS - 2, GREY, BG);
    } else if (!alive() && up) {
        text(1, 2 * FONT_H, up, COLS - 2, up_stage == UP_FAILED || up[0] == 'F' ? RED : GREY, BG);
    } else if (!alive()) {
        text(1, 2 * FONT_H, up_stage == UP_DONE && now - beat_clock < 3000 ? "Starting AirDrop..."
                                                                        : "AirDrop service not running",
             COLS - 2, up_stage == UP_DONE ? GREY : RED, BG);
    } else if (!n) {
        /* Animated ellipsis: proves the screen is being redrawn every 250 ms while scanning,
         * so a static "Looking for devices..." can be told apart from a frozen screen. */
        static const char base[] = "Looking for devices";
        char msg[sizeof base + 4];
        unsigned k = 0;
        while (base[k]) { msg[k] = base[k]; ++k; }
        unsigned dots = (now / 25u) & 3u;
        for (unsigned d = 0; d < dots; ++d) msg[k++] = '.';
        msg[k] = 0;
        text(1, 2 * FONT_H, msg, COLS - 2, GREY, BG);
        text(1, 4 * FONT_H, "AirDrop on Mac, iPhone or Android:", COLS - 2, GREY, BG);
        text(1, 5 * FONT_H, "Everyone for 10 Minutes", COLS - 2, GREY, BG);
    }
    for (unsigned r = 0; r < n && r < LIST_ROWS; ++r) {
        char name[44], model[16];
        device_row(r, name, model);
        int sel = r == device_cursor;
        uint32_t bg = sel ? BAR : BG;
        row_bar(r + 1, sel);
        unsigned y = (r + 1) * FONT_H;
        text(1, y, name, COLS - 3 - (model[0] ? cells(model) : 0), WHITE, bg);
        if (model[0])
            text(COLS - 1 - cells(model), y, model, 15, GREY, bg);
    }
    footer(n ? "OK: send   BACK: photos" : "BACK: photos", GREY);
}

static void draw_sending(void)
{
    title("AirDrop", send_name);
    unsigned state = *word(AW_L_STATE);
    int finished = alive() && *word(AW_L_DONE) == send_seq;
    char line[48];
    unsigned n = 0;
    for (const char *s = "To: "; *s; ++s)
        line[n++] = *s;
    for (const char *s = send_device; *s && n < 40; ++s)
        line[n++] = *s;
    line[n] = 0;
    text(1, 2 * FONT_H, line, COLS - 2, WHITE, BG);
    /* bar: the photo into the window, then the upload to the receiver */
    unsigned y = BAR_Y, w = WIDTH - 2 * FONT_W;
    fill(FONT_W, y, w, BAR_H, BAR);
    int uploading = !finished && state == AW_UPLOADING;
    uint32_t up = *word(AW_L_UP);
    uint32_t done = uploading ? (up > total ? total : up) : finished && state == AW_DONE ? total
                    : sent > total ? total : sent;
    fill(FONT_W, y, total ? (unsigned)((uint64_t)w * done / total) & ~3u : 0, BAR_H,
         finished && state == AW_DONE ? GREEN : TITLE_BG);
    char msg[AW_MSG];
    copy_string(msg, host->window + AW_L_MSG, AW_MSG);
    const char *what = !alive()                ? "AirDrop service stopped"
                       : finished && state == AW_DONE     ? "Sent"
                       : finished && state == AW_DECLINED ? "Declined"
                       : finished                         ? "Failed"
                       : state == AW_ASKING               ? "Waiting for Accept..."
                       : state == AW_UPLOADING            ? "Sending"
                       : send_count > 1                   ? "Reading photos"
                                                          : "Reading photo";
    uint32_t colour = finished ? (state == AW_DONE ? GREEN : RED) : WHITE;
    char status[64];
    unsigned k = 0;
    for (const char *c = what; *c && k < 30; ++c)
        status[k++] = *c;
    if (send_count > 1 && !finished && alive() && (state == AW_UPLOADING || state == AW_LOADING)) {
        /* which photo the bytes so far have reached: " 3/10" */
        uint32_t at = 0;
        unsigned i = 0;
        while (i + 1 < send_count && at + photos[send_list[i]].size <= done)
            at += photos[send_list[i++]].size;
        char t[12];
        status[k++] = ' ';
        number(t, i + 1);
        for (char *c = t; *c; ++c) status[k++] = *c;
        status[k++] = '/';
        number(t, send_count);
        for (char *c = t; *c; ++c) status[k++] = *c;
    }
    if (!finished && alive() && state != AW_ASKING && total) {
        unsigned pct = (unsigned)((uint64_t)done * 100 / total);
        status[k++] = ' ';
        if (pct >= 100)
            status[k++] = '1';
        if (pct >= 10)
            status[k++] = (char)('0' + pct / 10 % 10);
        status[k++] = (char)('0' + pct % 10);
        status[k++] = '%';
    } else if (!finished && alive()) {
        status[k++] = '.';
        status[k++] = '.';
        status[k++] = '.';
    }
    status[k] = 0;
    text(1, STATUS_Y, status, COLS - 2, colour, BG);
    if (!alive())
        text(1, 7 * FONT_H, "Power the camera off and on.", COLS - 2, GREY, BG);
    else if (finished && state != AW_DONE)
        text(1, 7 * FONT_H, msg, COLS - 2, GREY, BG);
    footer(finished || !alive() ? "OK: photos" : "BACK: stop", GREY);
}

static void draw(void)
{
    fill(0, 0, WIDTH, HEIGHT, BG);
    if (mode == PHOTOS)
        draw_photos();
    else if (mode == DEVICES)
        draw_devices();
    else
        draw_sending();
}

/* --- the send --- */

static void stop_file(void)
{
    if (fd >= 0)
        host->file_close(fd);
    fd = -1;
}

/* Opens photo number send_file of the send; 0 when it opened. */
static int open_send_file(void)
{
    const struct photo *p = &photos[send_list[send_file]];
    char path[64];
    path_of(path, p->folder, p->name);
    if (host->file_open(path, &fd) || fd < 0) {
        log_line("open failed, file", send_file);
        fd = -1;
        return 1;
    }
    file_left = p->size;
    return 0;
}

/* The marked photos in list order (newest first), or the one under the cursor, into the list words a
 * send (and a pre-copy) carries. */
static void post_list(void)
{
    send_count = 0;
    for (unsigned i = 0; i < photo_count && send_count < AW_MAX_SEND; ++i)
        if (photos[i].marked)
            send_list[send_count++] = i;
    if (!send_count)
        send_list[send_count++] = photo_cursor;
    total = 0;
    for (unsigned k = 0; k < send_count; ++k) {
        const struct photo *p = &photos[send_list[k]];
        unsigned o = AW_R_LIST + k * AW_ENT;
        *word(o) = p->size;
        for (unsigned i = 0; i < AW_ENT_NAME; ++i)
            host->window[o + 4 + i] = (uint8_t)(i < sizeof p->name && i < AW_ENT_NAME - 1 ? p->name[i] : 0);
        total += p->size;
    }
    const struct photo *first = &photos[send_list[0]];
    if (send_count > 1) {
        number(send_name, send_count);
        unsigned n = 0;
        while (send_name[n]) ++n;
        for (const char *t = " photos"; *t; ++t) send_name[n++] = *t;
        send_name[n] = 0;
    } else {
        memcpy(send_name, first->name, sizeof first->name);
    }
    for (unsigned i = 0; i < AW_NAME; ++i)
        host->window[AW_R_NAME + i] = (uint8_t)(i < sizeof first->name ? first->name[i] : 0);
    *word(AW_R_COUNT) = send_count;
    *word(AW_R_TOTAL) = total;
}

/* The pre-copy's end, once: how it ended, after how long, and the longest UI tick gap meanwhile. */
static void pre_log_end(const char *how)
{
    if (pre_logged)
        return;
    pre_logged = 1;
    log_line(how, now - pre_at);
    log_line("pre-copy ui: longest tick gap (1/100 s)", pre_gap);
}

/* Linux's state for our pre-copy; 0 while it has not taken it. */
static uint32_t pre_state(void)
{
    flush(AW_L_PRE & ~63u, (AW_L_PRE & ~63u) + 64);
    flush(AW_L_PRE_ST & ~63u, (AW_L_PRE_ST & ~63u) + 64);
    return *word(AW_L_PRE) == pre_seq ? *word(AW_L_PRE_ST) : 0;
}

/* Pre-copy (neko-port sender/PRELOAD.md): the photos are chosen before the receiver list opens and
 * cannot change in it, so Linux reads them while it looks for receivers, and the send finds complete
 * files (NekoDrop asks with each file's size). Called once the service runs: until then the window
 * carries the start-up copies. */
static void start_precopy(void)
{
    stop_file();
    post_list();
    send_file = 0;
    if (open_send_file())
        return;
    sent = 0;
    chunk_wait = 0;
    flush(AW_R_MAGIC, AW_DATA);
    pre_at = now;
    pre_gap = pre_last = 0;
    pre_logged = 0;
    pre_seq = *word(AW_R_PRE) + 1;
    if (!pre_seq)
        pre_seq = 1;
    put_word(AW_R_PRE, pre_seq);
    preloading = 1;
    log_line("pre-copy, bytes", total);
}

static void start_send(void)
{
    char model[16];
    device_row(device_cursor, send_device, model);
    uint32_t id = *word(AW_L_DEV + device_cursor * AW_DEV);
    /* Linux holds, or is reading, the same photos: the feed goes on where it is and the send takes
       that copy. Otherwise the send reads them now, as before the pre-copy. */
    uint32_t st = preloading ? pre_state() : 0;
    int keep = st == AW_PRE_COPYING || st == AW_PRE_COMPLETE;
    if (preloading)
        pre_log_end("pre-copy: send asked after (1/100 s)");
    preloading = pre_want = 0;
    if (!keep) {
        stop_file();
        post_list();
        send_file = 0;
        if (open_send_file())
            return;
        sent = 0;
        chunk_wait = 0;
    }
    *word(AW_R_DEVICE) = id;
    flush(AW_R_MAGIC, AW_DATA);
    send_seq = *word(AW_R_SEND) + 1;
    put_word(AW_R_SEND, send_seq);
    mode = SENDING;
    log_line(keep ? "send on the pre-copy, at byte" : "send, photos", keep ? sent : send_count);
    log_line("send, bytes", total);
}

/* Chunks within one step until FEED_MS pass: into the window, then the sequence word, then wait
 * (spinning) for Linux's ack. One chunk a step held a 27 MB photo at "Reading photo..." for about
 * 15 s (camera 2026-12-11: about 450 chunks at the UI tick). */
enum { FEED_MS = 30 }; /* e37 at 100: read 1.57 s but the screen glitched (owner); the read was
                          slow before e33 for the byte-wise Linux copy, not the step */

#ifdef AIRDROP_HOST_TEST
#include <time.h>
static uint64_t counter(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
static uint64_t counter_hz(void) { return 1000000000u; }
#else
static uint64_t counter(void)
{
    uint64_t v;
    __asm__ volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v));
    return v;
}
/* cntfrq_el0 reads 0 on the GFX100RF 1.14; the counter runs at about 9.81 MHz
   (card-bundle/menu_probe.c, camera 2026-12-02). */
static uint64_t counter_hz(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v ? v : 9808000u;
}
#endif

static int acked(void)
{
    flush(AW_L_ACK & ~63u, (AW_L_ACK & ~63u) + 64);
    return *word(AW_L_ACK) == chunk_wait;
}

/* Linux's queue is full (or its send ended): no spinning this step. */
static int linux_full(void)
{
    flush(AW_L_FULL & ~63u, (AW_L_FULL & ~63u) + 64);
    return *word(AW_L_FULL) != 0;
}

static void feed(void)
{
    uint64_t start = counter(), budget = counter_hz() / 1000 * FEED_MS;
    for (;;) {
        if (fd < 0)
            return;
        if (chunk_wait) {
            while (!acked())
                if (counter() - start > budget || linux_full())
                    return;
            if (mode == SENDING)
                dirty = 1;
            chunk_wait = 0;
        }
        if (sent >= total) {
            stop_file();
            return;
        }
        if (!file_left) { /* this photo is in: the next one */
            stop_file();
            if (++send_file >= send_count || open_send_file())
                return;
        }
        if (counter() - start > budget || linux_full())
            return;
        unsigned want = file_left > AW_CHUNK_MAX ? AW_CHUNK_MAX : file_left, got = 0;
        if (host->file_read(fd, want, host->window + AW_DATA, &got) || got != want) {
            log_line("read failed at", sent);
            stop_file();
            return;
        }
        flush(AW_DATA, AW_DATA + got);
        *word(AW_R_OFF) = sent;
        *word(AW_R_LEN) = got;
        flush(AW_R_MAGIC, AW_R_MAGIC + 64);
        chunk_wait = *word(AW_R_CHUNK) + 1;
        put_word(AW_R_CHUNK, chunk_wait);
        sent += got;
        file_left -= got;
    }
}

static void set_scan(int on)
{
    put_word(AW_R_SCAN, (uint32_t)on);
    if (host->ble)
        host->ble(on);
}

/* --- camera Linux: files from the card, then up.sh ---
 *
 * The AirDrop stack runs in camera Linux and lives in RAM there, so after each power-on the app
 * puts it in place itself: Linux started if it is not (about 20 s), the Wi-Fi chip powered, the
 * files of A:\FUJIMOD\AIRDROP\ copied into /tmp/ad, then up.sh (insmod tun and bcmdhd with the
 * nexmon firmware, then OWL and adsend -B; in the neko-port set NekoDrop's service, which starts
 * its radio daemon and awdld, then adsend -B). Copies go through the window: a chunk
 * into AW_DATA, then the shell runs `mc` (memcat: mmap of /dev/mem; read() of the
 * shared region fails there) to append it to the file. mc itself arrives first as printf octal
 * escapes. One shell command per step, so the UI task is never held long. Skipped when
 * /tmp/ad/running says it was done since Linux came up. */
static uint32_t up_offset;
static int up_fd = -1;
static char up_note[40];
static unsigned mc_bytes, mc_sent; /* reset on each start: a failed copy begins again */
static int up_dir_made;

static const struct { const char *card, *linux_name; } up_files[] = {
    {"MC", "mc"},           {"TUN.KO", "tun.ko"}, {"NEX.BIN", "nex.bin"}, {"RPI.CLM", "rpi.clm"},
    {"OWL", "owl"},         {"ADSEND", "adsend"}, {"CERT.PEM", "cert.pem"}, {"KEY.PEM", "key.pem"},
    {"MB", "mb"},           {"TCPAWDL.KO", "tcp_awdl.ko"}, {"UP.SH", "up.sh"},
    /* Optional, after the required ones. NekoDrop's service and radio daemon (the neko-port set: its
       OWL file is Neko's awdld, and its up.sh puts the three in Neko's install layout). A card
       without them holds an older set, which goes on as before. */
    {"NEKOSVC", "nekosvc"}, {"RADIO", "radio"},
    /* Optional too: the Apple ID identity for contacts-only mode (NekoDrop
       identity.rs:226-309; ADSEND -A /tmp/ad/appleid). A missing one is skipped without a log
       line or a screen change; /tmp/ad/appleid is made only when one is there. Their bytes go
       only from the card through the window into Linux: never logged or shown. */
    {"APPLEID\\CERT.DER", "appleid/certificate.der"}, {"APPLEID\\KEY.DER", "appleid/key.pk8.der"},
    {"APPLEID\\RECORD.CMS", "appleid/validation_record.cms"},
};
enum { UP_FILE_COUNT = sizeof up_files / sizeof up_files[0], UP_FILE_REQUIRED = 11 };

static int in_appleid(const char *linux_name) /* an Apple ID file: never logged */
{
    const char *p = "appleid/";
    while (*p && *linux_name == *p)
        ++p, ++linux_name;
    return !*p;
}

static void append(char **at, const char *s)
{
    while (*s)
        *(*at)++ = *s++;
    **at = 0;
}

static int shell(const char *cmd, char *out, unsigned cap)
{
    out[0] = 0;
    int r = host->shell(cmd, out, cap);
    out[cap - 1] = 0;
    return r;
}

static void up_fail(const char *why, uint32_t value)
{
    log_line(why, value);
    unsigned i = 0;
    for (; why[i] && i + 1 < sizeof up_note; ++i)
        up_note[i] = why[i];
    up_note[i] = 0;
    if (up_fd >= 0)
        host->file_close(up_fd);
    up_fd = -1;
    up_stage = UP_FAILED;
    dirty = 1;
}

static void card_path(char *out, const char *name)
{
    char *at = out;
    *at = 0;
    append(&at, "A:\\FUJIMOD\\AIRDROP\\");
    append(&at, name);
}

/* mc as printf escapes: three commands of at most 150 bytes each. */
static void up_mc(void)
{
    static uint8_t mc[512];
    static char cmd[0x700]; /* static: the UI task's stack is not ours to spend */
    char out[64], path[64];
    if (!mc_sent) {
        int fd = -1;
        card_path(path, "MC");
        unsigned got = 0;
        if (host->file_open(path, &fd) || fd < 0)
            { up_fail("no AIRDROP\\MC", 0); return; }
        host->file_read(fd, sizeof mc, mc, &got);
        host->file_close(fd);
        if (got < 64 || got >= sizeof mc)
            { up_fail("MC size", got); return; }
        mc_bytes = got;
    }
    char *at = cmd;
    append(&at, "printf '");
    unsigned n = mc_bytes - mc_sent > 150 ? 150 : mc_bytes - mc_sent;
    for (unsigned i = 0; i < n; ++i) {
        uint8_t b = mc[mc_sent + i];
        *at++ = '\\';
        *at++ = (char)('0' + (b >> 6));
        *at++ = (char)('0' + (b >> 3 & 7));
        *at++ = (char)('0' + (b & 7));
    }
    *at = 0;
    append(&at, mc_sent ? "' >>/tmp/ad/mc;echo ok" : "' >/tmp/ad/mc;echo ok");
    if (shell(cmd, out, sizeof out) || out[0] != 'o')
        { up_fail("mc write", mc_sent); return; }
    mc_sent += n;
    if (mc_sent < mc_bytes)
        return;
    if (shell("chmod +x /tmp/ad/mc;echo ok", out, sizeof out) || out[0] != 'o')
        { up_fail("mc chmod", 0); return; }
    up_stage = UP_FILES;
    up_file = 1; /* MC is done */
}

/* NekoDrop's service settings. On Windows %ProgramData%\nekodrop\service.json outlives every start
   (the peer's channel and country, peer_visits_149) and the service starts from it. Camera Linux
   starts empty, so up.sh's writer puts "NEKOSVC <bytes>\n" and the file first in the blob that the
   resident side saves as A:\FUJIMOD\CHIP.BIN; here they go back to /tmp/ad/svc.json, which up.sh
   hands to the service. No file or no such head (an older set's CHIP.BIN): nothing is copied and the
   service starts on its defaults, as on a new Windows install. */
static void up_svc(void)
{
    enum { SVC_READ = 0x4000 };
    static const char hex[] = "0123456789abcdef";
    uint8_t *w = host->window + AW_DATA;
    char cmd[96], out[64], num[12], path[32], *at = path;
    unsigned got = 0, n = 0, i = 8;
    int f = -1;
    *at = 0;
    append(&at, "A:\\FUJIMOD\\CHIP.BIN"); /* the resident side's ad_blob_save file */
    if (host->file_open(path, &f) || f < 0)
        return;
    int bad = host->file_read(f, SVC_READ, w, &got);
    host->file_close(f);
    if (bad || got < 10 || memcmp(w, "NEKOSVC ", 8))
        return;
    while (i < got && i < 16 && w[i] >= '0' && w[i] <= '9')
        n = n * 10 + (unsigned)(w[i++] - '0');
    if (i == 8 || i >= got || w[i] != '\n' || !n || n > got - i - 1) {
        log_line("CHIP.BIN settings head bad, bytes", n);
        return;
    }
    for (unsigned k = 0; k < n; ++k) /* to the window data's start, where mc copies from */
        w[k] = w[i + 1 + k];
    flush(AW_DATA, AW_DATA + n);
    at = cmd;
    *at = 0;
    append(&at, "/tmp/ad/mc ");
    uint32_t phys = AW_PHYS + AW_DATA;
    for (int sh = 28; sh >= 0; sh -= 4)
        *at++ = hex[phys >> sh & 15];
    *at++ = ' ';
    *at = 0;
    number(num, n);
    append(&at, num);
    append(&at, " >/tmp/ad/svc.json && echo ok");
    if (shell(cmd, out, sizeof out) || out[0] != 'o') {
        log_line("CHIP.BIN settings copy failed, bytes", n);
        return;
    }
    log_line("service settings from CHIP.BIN, bytes", n);
}

/* One chunk of the current file: card → window → /tmp/ad/NAME. */
static void up_chunk(void)
{
    char cmd[160], out[64], path[64], num[12];
    if (up_file >= UP_FILE_COUNT) {
        up_svc();
        up_stage = UP_RUN;
        return;
    }
    if (up_fd < 0) {
        card_path(path, up_files[up_file].card);
        if (host->file_open(path, &up_fd) || up_fd < 0) {
            up_fd = -1;
            if (up_file >= UP_FILE_REQUIRED) { /* optional: skipped, nothing said */
                ++up_file;
                return;
            }
            { up_fail("missing file", up_file); return; }
        }
        if (up_file >= UP_FILE_REQUIRED && !up_dir_made && in_appleid(up_files[up_file].linux_name)) {
            if (shell("mkdir -p /tmp/ad/appleid && echo ok", out, sizeof out) || out[0] != 'o')
                { up_fail("mkdir appleid", 0); return; }
            up_dir_made = 1;
        }
        up_offset = 0;
    }
    unsigned got = 0;
    if (host->file_read(up_fd, AW_START_CHUNK, host->window + AW_DATA, &got))
        { up_fail("card read", up_file); return; }
    if (got) {
        flush(AW_DATA, AW_DATA + got);
        char *at = cmd;
        *at = 0;
        append(&at, "/tmp/ad/mc ");
        static const char hex[] = "0123456789abcdef";
        uint32_t phys = AW_PHYS + AW_DATA;
        for (int sh = 28; sh >= 0; sh -= 4)
            *at++ = hex[phys >> sh & 15];
        *at++ = ' ';
        *at = 0;
        number(num, got);
        append(&at, num);
        append(&at, up_offset ? " >>/tmp/ad/" : " >/tmp/ad/");
        append(&at, up_files[up_file].linux_name);
        append(&at, " && echo ok");
        if (shell(cmd, out, sizeof out) || out[0] != 'o')
            { up_fail("copy", up_file << 24 | up_offset >> 8); return; }
        up_offset += got;
    }
    if (got < AW_START_CHUNK) {
        host->file_close(up_fd);
        up_fd = -1;
        if (up_file < UP_FILE_REQUIRED)
            log_line("copied, bytes", up_offset);
        else if (!in_appleid(up_files[up_file].linux_name))
            log_line(up_files[up_file].card, up_offset); /* "NEKOSVC 00343a80": an optional program, by name */
        ++up_file;
        dirty = 1;
    }
}

static int up_powered;
static void bring_up(void)
{
    char out[64];
    switch (up_stage) {
    case UP_PROBE: {
        int r = shell("echo up", out, sizeof out);
        if (!r && out[0] == 'u') {
            up_stage = UP_CHECK;
            return;
        }
        if (r == 2) { /* the host saw the service's beat stop: Linux may be gone, and a second
                         start or a shell call into it would hang the camera */
            up_fail("FAIL Linux stopped: power off, on", 0);
            return;
        }
    }
        /* Stock's own start (0x6a107e8, when Linux is not running): Wi-Fi power on (0x69e3978),
           then the start, in that order. card-airdrop-e5 started first and powered later, and
           Linux never announced itself. */
        log_line("wifi power, linux start", 0);
        host->wifi_power();
        up_powered = 1;
        host->linux_start();
        up_at = now;
        up_tries = 0;
        up_stage = UP_WAIT;
        return;
    case UP_WAIT:
        /* Asked every 0.2 s, for two minutes. The host answers "not up" at once, without a call,
           until Linux has announced itself, so asking often costs nothing. Camera 2026-12-11
           (card-airdrop-e22 kernel log): the kernel is in user space 1.6 s after the start; the
           first ask used to wait 5 s. */
        if (now - up_at < 5 * up_tries) /* every 50 ms */
            return;
        if (!shell("echo up", out, sizeof out) && out[0] == 'u') {
            log_line("linux answered, ticks after the start", now - up_at);
            up_stage = UP_POWER;
            return;
        }
        if (++up_tries > 2400)
            up_fail("Linux did not start", up_tries);
        return;
    case UP_CHECK:
        if (!shell("test -e /tmp/ad/running && echo yes || echo no", out, sizeof out) && out[0] == 'y') {
            log_line("already up", 0);
            up_stage = UP_DONE;
            dirty = 1;
            return;
        }
        up_stage = UP_POWER;
        return;
    case UP_POWER:
        if (!up_powered)
            host->wifi_power();
        up_powered = 1;
        if (shell("mkdir -p /tmp/ad && echo ok", out, sizeof out) || out[0] != 'o')
            { up_fail("mkdir", 0); return; }
        up_stage = UP_MC;
        return;
    case UP_MC:
        up_mc();
        return;
    case UP_FILES:
        /* Up to 16 chunks (about 1 MB) a step: the copy is the screen's only work then, and one
           chunk a step spent about 3 s on the 3.3 MB of files. */
        for (int i = 0; i < 16 && up_stage == UP_FILES; ++i)
            up_chunk();
        return;
    case UP_RUN:
        log_line("files copied, ticks after the start", now - up_at);
        shell("sh /tmp/ad/up.sh >/tmp/ad/up.log 2>&1 </dev/null &", out, sizeof out);
        log_line("up.sh started, ticks after the start", now - up_at);
        beat_clock = now; /* "Starting AirDrop..." until the service beats, for 30 s */
        up_stage = UP_DONE;
        dirty = 1;
        return;
    default:
        return;
    }
}

/* After up.sh started: its last status line, read every 0.1 s (also while the service stays down,
   so the watcher's own diagnosis, e.g. "FAIL Wi-Fi chip stopped", replaces the generic message). */
static uint32_t up_line_at;
static void read_up_status(void)
{
    /* every 0.1 s: at 3 s each line ("loading tun", a few ms of work) stood up to 3 s (owner) */
    if (!host->shell || now - up_line_at < 10)
        return;
    up_line_at = now;
    char out[40];
    if (shell("cat /tmp/ad/status", out, sizeof out))
        return;
    for (unsigned i = 0; i < sizeof out; ++i)
        if (out[i] == '\n')
            out[i] = 0;
    if (memcmp(out, up_line, sizeof out)) {
        memcpy(up_line, out, sizeof out);
        dirty = 1;
    }
}

static const char *up_status(void)
{
    static char text[40];
    switch (up_stage) {
    case UP_PROBE: case UP_CHECK: return "Starting AirDrop...";
    case UP_WAIT: return "Starting camera Linux...";
    case UP_POWER: case UP_MC: case UP_FILES: {
        char *at = text, num[12];
        *at = 0;
        append(&at, "Loading AirDrop ");
        number(num, up_file < UP_FILE_REQUIRED ? up_file : UP_FILE_REQUIRED);
        append(&at, num);
        append(&at, "/");
        number(num, UP_FILE_REQUIRED);
        append(&at, num);
        return text;
    }
    case UP_RUN: return "Starting AirDrop...";
    case UP_FAILED: return up_note;
    case UP_DONE: return !alive() && up_line[0] ? up_line : 0;
    default: return 0;
    }
}

/* --- keys and steps --- */

enum { B_A = 0, B_B = 1, B_SELECT = 2, B_START = 3, B_RIGHT = 4, B_LEFT = 5, B_UP = 6, B_DOWN = 7 };

static void key_down(int button)
{
    if (button >= 0 && button < 8)
        pressed |= 1u << button;
}

static void key_up(int button)
{
    (void)button;
}

static void move(unsigned *cursor, unsigned count, int by)
{
    if (!count)
        return;
    int c = (int)*cursor + by;
    *cursor = c < 0 ? 0 : (unsigned)c >= count ? count - 1 : (unsigned)c;
    dirty = 1;
}

static void keys(void)
{
    unsigned k = pressed;
    pressed = 0;
    if (!k)
        return;
    if (mode == PHOTOS) {
        if (k & 1u << B_UP) move(&photo_cursor, photo_count, -1);
        if (k & 1u << B_DOWN) move(&photo_cursor, photo_count, 1);
        if (k & 1u << B_LEFT) move(&photo_cursor, photo_count, -LIST_ROWS);
        if (k & 1u << B_RIGHT) move(&photo_cursor, photo_count, LIST_ROWS);
        photo_note = 0;
        if (k & 1u << B_A && photo_count) { /* OK: mark or unmark */
            struct photo *p = &photos[photo_cursor];
            if (p->marked) {
                p->marked = 0;
                --marked_count;
                marked_bytes -= p->size;
            } else if (marked_count >= AW_MAX_SEND) {
                photo_note = "64 photos at most in one send";
            } else if (p->size > 0xf0000000u - marked_bytes) {
                photo_note = "Too large for one send";
            } else {
                p->marked = 1;
                ++marked_count;
                marked_bytes += p->size;
            }
            dirty = 1;
        }
        if (k & 1u << B_SELECT && marked_count) { /* Fn1: clear the marks */
            for (unsigned i = 0; i < photo_count; ++i)
                photos[i].marked = 0;
            marked_count = marked_bytes = 0;
            dirty = 1;
        }
        if (k & 1u << B_START && photo_count) { /* Q: the marked photos, or the one under the cursor */
            mode = DEVICES;
            set_scan(1);
            pre_want = host->precopy ? 1 : 0;
            list_at = now;
            first_rx_logged = 0;
            dirty = 1;
        }
    } else if (mode == DEVICES) {
        unsigned n = device_count();
        if (k & 1u << B_UP) move(&device_cursor, n, -1);
        if (k & 1u << B_DOWN) move(&device_cursor, n, 1);
        if (k & 1u << B_A && n) {
            start_send();
            dirty = 1;
        }
        if (k & 1u << B_B) {
            if (preloading) {
                pre_log_end("pre-copy: list closed after (1/100 s)");
                stop_file();
            }
            preloading = pre_want = 0;
            mode = PHOTOS;
            set_scan(0);
            dirty = 1;
        }
    } else {
        int finished = *word(AW_L_DONE) == send_seq || !alive();
        if (k & (1u << B_A | 1u << B_B) && (finished || k & 1u << B_B)) {
            /* BACK while it runs stops feeding, and tells Linux to drop the upload (owner: stop did
               nothing while the upload hung) */
            if (!finished) {
                put_word(AW_R_STOP, send_seq);
                log_line("stopped, send", send_seq);
            }
            if (finished && alive() && *word(AW_L_STATE) == AW_DONE) { /* sent: the marks are done with */
                for (unsigned i = 0; i < photo_count; ++i)
                    photos[i].marked = 0;
                marked_count = marked_bytes = 0;
            }
            stop_file();
            mode = PHOTOS;
            set_scan(0);
            dirty = 1;
        }
    }
}

/* clock: 100 Hz. Returns 1 when the screen changed (the host then asks for the lines). */
static int step(uint32_t clock)
{
    now = clock;
    read_linux();
    int was_alive = alive();
    keys();
    if (up_stage != UP_DONE && up_stage != UP_FAILED && up_stage != UP_IDLE && mode != SENDING) {
        unsigned before = up_stage;
        bring_up();
        if (up_stage != before)
            dirty = 1;
    }
    /* Only until the service first beats: a service that beat and then stopped may mean Linux is
       gone, and the shell call would then never return (it blocked the worker and froze the screen
       at "Sending 1/2 3%" when the service stopped). */
    if (up_stage == UP_DONE && !alive() && !service_seen && mode != SENDING && host->version >= 2)
        read_up_status();
    /* Camera e84/e85: the owner saw the screen glitch where the upload stalled; no record said why.
       While sending: the longest gap between two UI ticks (the UI task held), how often the
       service looked stopped (that redraw changes three text lines) and the longest beat pause,
       and the redraws; logged once when the send ends. */
    static uint32_t ui_last, ui_gap_max, ui_drops, ui_beat_max, ui_draws, ui_drop_pct;
    static int ui_logged;
    if (mode == SENDING) {
        if (ui_last && clock - ui_last > ui_gap_max)
            ui_gap_max = clock - ui_last;
        if (service_seen && now - beat_clock > ui_beat_max)
            ui_beat_max = now - beat_clock;
        if (!was_alive && service_seen && !ui_drops++)
            ui_drop_pct = total ? (uint32_t)((uint64_t)*word(AW_L_UP) * 100 / total) : 0;
        int fin = *word(AW_L_DONE) == send_seq;
        if (fin && !ui_logged) {
            log_line("send ui: longest tick gap (1/100 s)", ui_gap_max);
            log_line("send ui: ticks looking stopped, at percent", ui_drops << 8 | ui_drop_pct);
            log_line("send ui: longest beat pause (1/100 s)", ui_beat_max);
            log_line("send ui: redraws", ui_draws);
            ui_logged = 1;
        }
        ui_last = clock;
    } else {
        if (ui_last && !ui_logged) { /* left the send screen before the end: stopped, failed or hung */
            log_line("send ui (left early): longest tick gap (1/100 s)", ui_gap_max);
            log_line("send ui (left early): ticks looking stopped, at percent", ui_drops << 8 | ui_drop_pct);
            log_line("send ui (left early): longest beat pause (1/100 s)", ui_beat_max);
            log_line("send ui (left early): redraws", ui_draws);
        }
        ui_last = ui_gap_max = ui_drops = ui_beat_max = ui_draws = ui_drop_pct = 0;
        ui_logged = 0;
    }
    if (mode == DEVICES) {
        if (alive() && !device_count()) {   /* animate the ellipsis while the list is empty */
            static uint32_t dev_anim;
            uint32_t a = (now / 25u) & 3u;
            if (a != dev_anim) { dev_anim = a; dirty = 1; }
        }
        if (pre_want && up_stage == UP_DONE && alive()) {
            pre_want = 0;
            start_precopy();
        }
        if (!first_rx_logged && device_count()) {
            first_rx_logged = 1;
            log_line("list: first receiver after (1/100 s)", now - list_at);
        }
        if (preloading) {
            if (pre_last && now - pre_last > pre_gap)
                pre_gap = now - pre_last;
            pre_last = now;
            uint32_t st = pre_state();
            if (st == AW_PRE_COMPLETE)
                pre_log_end("pre-copy: complete after (1/100 s)");
            if (st == AW_PRE_COPYING || st == AW_PRE_COMPLETE)
                feed();
            else if (st == AW_PRE_REFUSED || st == AW_PRE_FAILED) {
                log_line("pre-copy dropped by Linux, state", st);
                preloading = 0;
                stop_file();
            }
        }
    }
    if (mode == SENDING) {
        uint32_t state = *word(AW_L_STATE), bytes = *word(AW_L_BYTES), up = *word(AW_L_UP);
        static uint32_t last_state, last_bytes, last_up;
        /* one redraw a percent while reading or uploading */
        uint32_t step = total / 100 + 1;
        if (state != last_state || bytes / step != last_bytes / step || up / step != last_up / step)
            dirty = 1;
        last_state = state;
        last_bytes = bytes;
        last_up = up;
        feed();
    }
    static int last_alive;
    if (was_alive != last_alive)
        dirty = 1;
    last_alive = was_alive;
    if (!dirty)
        return 0;
    dirty = 0;
    if (mode == SENDING)
        ui_draws++;
    draw();
    return 1;
}

static int init(const uint8_t *services, uint32_t bytes, uint64_t date, uint32_t clock)
{
    (void)date;
    host = (const struct airdrop_host *)services;
    if (bytes < sizeof *host || host->magic != AIRDROP_HOST_MAGIC || !host->window)
        return 1;
    now = beat_clock = clock;
    mode = PHOTOS;
    photo_cursor = photo_top = device_cursor = 0;
    fd = -1;
    pre_want = preloading = 0;
    service_seen = 0;
    flush(0, AW_DATA);
    send_seq = *word(AW_R_SEND);
    put_word(AW_R_SCAN, 0);
    put_word(AW_R_MAGIC, AW_RT);
    scan_photos();
    up_powered = 0;
    up_stage = host->version >= 2 && host->shell ? UP_PROBE : UP_DONE;
    up_fd = -1;
    up_file = up_tries = mc_bytes = mc_sent = 0;
    up_dir_made = 0;
    up_note[0] = up_line[0] = 0;
    up_line_at = clock - 300;
    for (unsigned y = 0; y < HEIGHT; ++y)
        shadow_bytes[y] = 0;
    dirty = 1;
    return 0;
}

/* --- lines, as gb-gfx/payload.c gives them --- */

static uint8_t *put_run(uint8_t *o, uint32_t colour, unsigned pixels)
{
    o[0] = (uint8_t)colour;
    o[1] = (uint8_t)(colour >> 8);
    o[2] = (uint8_t)(colour >> 16);
    o[3] = (uint8_t)(colour >> 24);
    o[4] = (uint8_t)(pixels - 1);
    return o + 5;
}

static unsigned encode_line(unsigned y, uint8_t *out, int force)
{
    if (y >= HEIGHT)
        return 0;
    /* Runs of equal colour, at most 256 pixels each (the run's length byte). Once a line is
       close to its room, the rest goes out in runs of 256 (never seen with this font: about
       1500 bytes for a full line of text). */
    uint8_t *o = out, *end = out + LINE_BYTES - 5 * (WIDTH / 256 + 1);
    unsigned x = 0;
    /* While sending, the bar and the status line change every percent. Their lines go out in a
       layout that never changes (only colours do), as the Game Boy's do (card-all-gb4): a line
       whose run lengths change, rewritten word by word in the plane on screen, shows white
       lines and grain when the LCD reads it half old, half new (owner, card-airdrop-e37). */
    unsigned grid_end = 0, fine_end = 0;
    if (mode == SENDING && y >= BAR_Y && y < BAR_Y + BAR_H)
        grid_end = WIDTH; /* runs of 4: the bar's edges sit on multiples of 4 */
    else if (mode == SENDING && y >= STATUS_Y && y < STATUS_Y + FONT_H)
        grid_end = WIDTH, fine_end = STATUS_FINE; /* single pixels under the text, then 4s */
    if (grid_end) {
        for (; x < fine_end; ++x)
            o = put_run(o, screen[y][x], 1);
        for (; x < grid_end; x += 4)
            o = put_run(o, screen[y][x], 4);
    }
    while (x < WIDTH) {
        uint32_t c = screen[y][x];
        unsigned run = 1;
        while (x + run < WIDTH && run < 256 && (o >= end || screen[y][x + run] == c))
            ++run;
        o = put_run(o, c, run);
        x += run;
    }
    unsigned n = (unsigned)(o - out);
    if (!force && n == shadow_bytes[y] && !memcmp(out, shadow[y], n))
        return 0;
    memcpy(shadow[y], out, n);
    shadow_bytes[y] = (uint16_t)n;
    return n;
}

/* No sound, no save. */
static unsigned no_audio_avail(void) { return 0; }
static unsigned no_audio(int16_t *to, unsigned frames) { (void)to; (void)frames; return 0; }
static uint8_t *no_save(uint32_t *bytes) { *bytes = 0; return 0; }
static uint32_t no_writes(void) { return 0; }
static uint32_t counters(uint32_t *more) { more[0] = more[1] = more[2] = 0; return 0; }

struct gb_payload {
    uint32_t magic, version;
    const char *load_end, *bss_end;
    int (*init)(const uint8_t *, uint32_t, uint64_t, uint32_t);
    int (*step)(uint32_t);
    void (*key_down)(int);
    void (*key_up)(int);
    unsigned (*line)(unsigned, uint8_t *, int);
    unsigned (*audio_avail)(void);
    unsigned (*audio)(int16_t *, unsigned);
    uint8_t *(*save)(uint32_t *);
    uint32_t (*save_writes)(void);
    const char *(*log)(unsigned *);
    uint32_t log_bytes;
    uint32_t lines, line_bytes, scale;
    uint32_t (*counters)(uint32_t *);
};
#define PAYLOAD_SECTION                /* one image: airdrop.c references airdrop_payload directly */

/* Magic "ADGB": the Game Boy's header shape, a different app. */
const struct gb_payload airdrop_payload = {
    0x42474441, 1, 0, 0, init, step, key_down, key_up, encode_line,
    no_audio_avail, no_audio, no_save, no_writes, payload_log, LOG_BYTES, HEIGHT, LINE_BYTES,
    SCALE, counters,
};
