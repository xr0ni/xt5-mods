/* ASPECT RATIO (COMPOSE row): JPEG stills cropped from the stock 3:2 frame to 17:6, 65:24 (XPAN),
 * 2.39:1, 2.35:1, 1.85:1 or 7:6 (x70view aspect-ratio's ratios that the X-T5 lacks natively), at the
 * encoder, with no pixel of the 40 MP plane read or written (camera-verified at L, M and S).
 *
 * The capture stays an ordinary stock 3:2 shot (shot counts, AF, development, RAF untouched).
 *   - Crop rectangle (fm_aspect_rect): a ratio wider than 3:2 keeps the full width and a centered band
 *     of rows (a multiple of 8, one JPEG MCU row); 7:6 keeps a centered band of columns whose left edge is a multiple of 64 px (128 bytes: the alignment the
 *     row crops already gave the encoder on the camera), the height then trimmed to the exact ratio.
 *   - Hook A (still_probe.c: still_compress -> still_jpeg_encode_start, one call per component): the
 *     primary (component 0, image 0) of a stock 3:2 L/M/S plane gets a private copy of the 48-byte
 *     descriptor: start moved to (left, top), width and height cut, pitch kept. The encoder reads +0x08
 *     address, +0x20 pitch, +0x24 width bytes, +0x28 height and pads each row by pitch/2 - width.
 *   - The encode's quality lookup (BL 0x2d14ce4 -> jpeg_profile_select) gets the STOCK size: the stock
 *     3:2 profile, never the miss path (profile 54) nor the profile-0 trap.
 *   - Thumbnail (160x120) and preview (640x480): stock size; the parts outside the crop are set black.
 *   - Hook B (fm_xpan_band_plane): FILM BORDERS and DATE STAMP draw on the crop rectangle.
 *   - Exif: after step 0x30's header build, PixelX/YDimension are rewritten to the crop size.
 * Everything else (native 16:9 / 1:1 / 4:3 / 5:4, the RAF and its preview, other sizes) fails the size
 * gate and passes through untouched. */
#include <stdbool.h>
#include <stdint.h>
#include "x70mod.h"
#include "fm_target.h"
#include "fm_color.h"
#include "xpan.h"
#include "leaks.h"
#include "scratch.h"
#include "trace.h"

uint32_t fm_item_value(unsigned item);
extern int still_jpeg_encode_start(void *shot, const unsigned *component, const void *plane, ...);
extern int still_exif_head(void *ctx, unsigned image, unsigned sub);
extern uint64_t still_exif_build(void *shot, void *info, void *buffer, uint64_t x3, uint64_t x4, uint64_t x5,
                                 uint64_t x6, uint64_t x7);
extern int jpeg_profile_select(int kind, unsigned width, unsigned height, int format, int slot, int arg5,
                               void *limits, void *state, void *out);

#ifndef FM_STILL_SETTINGS_GATE
#define FM_STILL_SETTINGS_GATE 0                 /* still_probe.c */
#endif
#if FM_STILL_SETTINGS_GATE
bool fm_settings_loaded(void);
#endif

volatile uint32_t fm_xpan_crops, fm_xpan_lookups, fm_xpan_letterboxes, fm_xpan_refused;
volatile uint32_t fm_xpan_last[6];
volatile uint32_t fm_xpan_exif_patched, fm_xpan_exif[4];
volatile uint32_t fm_xpan_dsq;              /* DESQUEEZE: primary planes resampled (height compressed) */
volatile uint32_t fm_xpan_focal_patched, fm_xpan_comments;

enum { LINE = 64, LEFT_STEP = 64 };
enum { REFUSE_NONE, REFUSE_OFF, REFUSE_SIZE, REFUSE_LAYOUT, REFUSE_STREAM };

/* Ratios by ASPECT RATIO value (items.c order, widest first); value 0 is OFF. */
static const uint16_t ratios[FM_ASPECT_VALUES][2] = {
    {0, 0}, {17, 6}, {65, 24}, {239, 100}, {47, 20}, {37, 20}, {7, 6}, {0, 0},   /* CUSTOM: fm_aspect_custom */
};

/* CUSTOM (value 7): width : height in hundredths, set in the XMOD menu and kept in RATIO.TXT (menu.c). */
volatile uint16_t fm_aspect_custom[2] = {220, 100};

int fm_ratio_parse(const char *s, unsigned n, uint16_t out[2])
{
    unsigned v[2] = {0, 0}, side = 0, frac = 0, digits = 0, i = 0;
    int dot = 0;
    for (; i < n && (s[i] == ' ' || s[i] == '\t'); ++i)
        ;
    for (; i < n; ++i) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            if (dot) {
                if (frac >= 2) continue;                 /* a third decimal is ignored */
                ++frac;
            } else if (++digits > 2) {
                return 0;                                /* 100 or more: out of range */
            }
            v[side] = v[side] * 10 + (unsigned)(c - '0');
        } else if (c == '.' && !dot) {
            dot = 1;
        } else if (c == ' ' || c == '\t') {
            continue;
        } else if ((c == ':' || c == 'x' || c == 'X' || c == '/') && side == 0) {
            for (; frac < 2; ++frac) v[0] *= 10;
            side = 1, dot = 0, frac = 0, digits = 0;
        } else {
            break;                                       /* end of the ratio (newline, a note) */
        }
    }
    if (side != 1)
        return 0;
    for (; frac < 2; ++frac) v[1] *= 10;
    if (!v[0] || !v[1] || v[0] > 9999 || v[1] > 9999)
        return 0;
    out[0] = (uint16_t)v[0], out[1] = (uint16_t)v[1];
    return 1;
}

static unsigned put_hundredths(char *o, unsigned v)
{
    unsigned k = 0;
    if (v >= 1000) o[k++] = (char)('0' + v / 1000);
    o[k++] = (char)('0' + v / 100 % 10);
    if (v % 100) {
        o[k++] = '.', o[k++] = (char)('0' + v / 10 % 10);
        if (v % 10) o[k++] = (char)('0' + v % 10);
    }
    return k;
}

unsigned fm_ratio_format(char *out, unsigned w, unsigned h)
{
    unsigned k = put_hundredths(out, w);
    out[k++] = ':';
    k += put_hundredths(out + k, h);
    out[k] = 0;
    return k;
}

/* Stock 3:2 still planes (JPEG profile list 0x56a0668 rows 4..6: L, M, S). */
static const uint16_t stock_sizes[3][2] = {{7728, 5152}, {5472, 3648}, {3888, 2592}};

/* jpeg_profile_select's first instruction (stp x29, x30, [sp, #-0x50]!). p6 stream code is loaded by
 * the OS from flash (card-fcb carries p6 zeroed), so the build cannot hash it: check it here. */
#ifndef FM_JPEG_PROFILE_FIRST_WORD
#define FM_JPEG_PROFILE_FIRST_WORD 0xa9bb7bfdu    /* X-T5 4.31; other targets: fm_target.h */
#endif
#define LOOKUP_FIRST_WORD FM_JPEG_PROFILE_FIRST_WORD

/* Plane descriptor words (48 bytes; research-still-plane-hook.md section 2, camera probe run 1). */
enum { D_ADDR_LO = 2, D_ADDR_HI = 3, D_SIZE = 6, D_PITCH = 8, D_BYTES = 9, D_HEIGHT = 10, D_FLAGS = 11, D_WORDS = 12 };

/* Nearest multiple of `step` to num / den. */
static unsigned nearest(unsigned long long num, unsigned long long den, unsigned step)
{
    return (unsigned)((num * 2 + den * step) / (den * step * 2) * step);
}

struct fm_aspect_rect fm_aspect_rect(unsigned value, unsigned width, unsigned height)
{
    struct fm_aspect_rect r = {0, 0, width, height};
    if (value == 0 || value >= FM_ASPECT_VALUES || !width || !height)
        return r;
    unsigned long long rw = ratios[value][0], rh = ratios[value][1];
    if (value == FM_ASPECT_CUSTOM)
        rw = fm_aspect_custom[0], rh = fm_aspect_custom[1];
    if (!rw || !rh)
        return r;
    bool plane = height >= 1000;             /* else a thumbnail / preview canvas (see letterbox) */
    if (rw * height > rh * width) {          /* wider than the frame: a band of rows */
        unsigned keep = plane ? nearest(width * rh, rw, 8) : nearest(width * rh, rw, 2);
        if (keep && keep < height)
            r.height = keep, r.top = ((height - keep) / 2) & ~1u;
    } else if (rw * height < rh * width) {   /* taller: a band of columns */
        unsigned long long excess = width * rh - height * rw;          /* 2 * (crop width) * rh, in px*rh */
        unsigned step = plane ? LEFT_STEP : 2;
        unsigned left = (unsigned)((excess + 2 * rh * step - 1) / (2 * rh * step)) * step;
        if (2 * left >= width)
            return r;
        r.left = left, r.width = width - 2 * left;
        unsigned keep = plane ? nearest(r.width * rh, rw, 8) : height;
        if (keep && keep < height)
            r.height = keep, r.top = ((height - keep) / 2) & ~1u;
    }
    return r;
}

/* DIGITAL CROP factors in hundredths, by value (items.c order). */
static const uint16_t dcrop_factors[FM_DCROP_VALUES] = {100, 125, 140, 160, 200};

unsigned fm_dcrop_factor(unsigned value)
{
    return value < FM_DCROP_VALUES ? dcrop_factors[value] : 100;
}

/* DIGITAL CROP's centered window of the frame's own shape: width / factor with the left edge on the
 * alignment step (64 px on a plane, 2 on a canvas), rows to keep the shape (a multiple of 8 on a plane). */
static struct fm_aspect_rect dcrop_rect(unsigned value, unsigned width, unsigned height)
{
    struct fm_aspect_rect r = {0, 0, width, height};
    unsigned factor = fm_dcrop_factor(value);
    if (factor <= 100 || !width || !height)
        return r;
    bool plane = height >= 1000;
    unsigned step = plane ? LEFT_STEP : 2;
    unsigned want = (unsigned)((unsigned long long)width * 100 / factor);
    unsigned left = ((width - want) / 2 + step / 2) / step * step;
    if (!left || 2 * left >= width)
        return r;
    r.left = left, r.width = width - 2 * left;
    unsigned keep = nearest((unsigned long long)r.width * height, width, plane ? 8 : 2);
    if (keep && keep < height)
        r.height = keep, r.top = ((height - keep) / 2) & ~1u;
    return r;
}

struct fm_aspect_rect fm_picture_rect(unsigned aspect, unsigned dcrop, unsigned width, unsigned height)
{
    struct fm_aspect_rect d = dcrop_rect(dcrop, width, height);
    struct fm_aspect_rect a = fm_aspect_rect(aspect, d.width, d.height);
    a.left += d.left, a.top += d.top;
    return a;
}

/* MATTE border width in tenths of a percent of the picture width, by size (items.c: THIN, MEDIUM, THICK). */
static const uint16_t matte_border[3] = {30, 60, 100};

bool fm_shot_geometry(unsigned width, unsigned height, struct fm_shot_geometry *g)
{
    unsigned aspect = fm_item_value(FM_ITEM_ASPECT), dcrop = fm_item_value(FM_ITEM_DCROP);
    unsigned matte = fm_item_value(FM_ITEM_MATTE);
    if (aspect >= FM_ASPECT_VALUES) aspect = 0;
    if (dcrop >= FM_DCROP_VALUES) dcrop = 0;
    if (matte > 6) matte = 0;
    g->aspect = aspect, g->dcrop = dcrop, g->matte = matte;
    if ((!aspect && !dcrop && !matte) || !width || !height)
        return false;
    g->picture = g->window = g->photo = fm_picture_rect(aspect, dcrop, width, height);
    if (!matte)
        return true;
    /* MATTE: keep the picture's height; the photo is the picture scaled so the side borders equal the top
     * and bottom ones (b); the canvas narrows to photo + 2b, trimmed on the 64 px step (a plane) so the
     * encoder start stays aligned; the photo width follows the trimmed canvas and its height the shape. */
    const struct fm_aspect_rect pic = g->picture;
    bool plane = height >= 1000;
    unsigned step = plane ? LEFT_STEP : 2;
    unsigned b = (unsigned)((unsigned long long)pic.width * matte_border[(matte - 1) % 3] / 1000) & ~1u;
    if (b < 2) b = 2;
    if (4 * b >= pic.height || 4 * b >= pic.width)
        return true;
    /* An even border all round needs the canvas narrower than the picture by 2 trim, where the border is
     * b = H trim / (W - H) (H - (Wc - 2b) H / W = 2b with Wc = W - 2 trim). trim is a whole number of
     * alignment steps (at least one): pick the one nearest the chosen border, then b follows from it. */
    if (pic.width <= pic.height)
        return true;
    unsigned long long span = pic.width - pic.height;
    unsigned steps = (unsigned)(((unsigned long long)b * span * 2 + (unsigned long long)pic.height * step) /
                                (2ull * pic.height * step));
    if (!steps)
        steps = 1;
    unsigned trim = steps * step;
    b = (unsigned)(((unsigned long long)pic.height * trim + span) / (2 * span)) * 2;
    if (2 * trim >= pic.width || b < 2 || 4 * b >= pic.width - 2 * trim)
        return true;
    struct fm_aspect_rect win = {pic.left + trim, pic.top, pic.width - 2 * trim, pic.height};
    unsigned pw = win.width - 2 * b;
    unsigned ph = (unsigned)(((unsigned long long)pw * pic.height + pic.width) / (2ull * pic.width)) * 2;
    if (!pw || !ph || ph > pic.height)
        return true;
    g->window = win;
    g->photo = (struct fm_aspect_rect){win.left + b, pic.top + (((pic.height - ph) / 2) & ~1u), pw, ph};
    return true;
}

static bool stock_3_2(uint32_t width, uint32_t height)
{
    for (unsigned i = 0; i < 3; ++i)
        if (width == stock_sizes[i][0] && height == stock_sizes[i][1])
            return true;
    return false;
}

/* A plane the crop may use: packed 8-bit YCbCr 4:2:2 ((flags & 0xff0fff) == 0x100402, the primary's
 * format; the preview copy step 0x26 makes ORs 0x08000000), a stock 3:2 size, sane pitch and size. */
static unsigned check(const volatile uint32_t *d)
{
    uint64_t addr = d[D_ADDR_LO] | (uint64_t)d[D_ADDR_HI] << 32;
    uint32_t pitch = d[D_PITCH], bytes = d[D_BYTES], height = d[D_HEIGHT];
    if (!stock_3_2(bytes / 2, height) || (bytes & 3))
        return REFUSE_SIZE;
    if ((d[D_FLAGS] & 0xff0fffu) != 0x100402u || !addr || (addr & 63) || (pitch & 127) || pitch < bytes ||
        (uint64_t)pitch * height > d[D_SIZE])
        return REFUSE_LAYOUT;
    return REFUSE_NONE;
}

/* The geometry of a shot on main plane d (a stock 3:2 L/M/S plane), or false: every setting OFF, the
 * plane refused, or the lookup code not as expected (then no crop can be done safely). */
static bool shot_geometry(const volatile uint32_t *d, struct fm_shot_geometry *g)
{
    if (!fm_shot_geometry(d ? d[D_BYTES] / 2 : 0, d ? d[D_HEIGHT] : 0, g)) {
        if (fm_xpan_refused != REFUSE_STREAM)
            fm_xpan_refused = REFUSE_OFF;
        return false;
    }
    unsigned why = check(d);
    if (why != REFUSE_NONE) {
        fm_xpan_refused = why;
        return false;
    }
    if (*(const volatile uint32_t *)(uintptr_t)&jpeg_profile_select != LOOKUP_FIRST_WORD) {
        fm_xpan_refused = REFUSE_STREAM;
        return false;
    }
    return true;
}

static bool same_rect(struct fm_aspect_rect r, unsigned width, unsigned height)
{
    return r.left == 0 && r.top == 0 && r.width == width && r.height == height;
}

bool fm_xpan_plane_ok(const void *plane)
{
    return plane && check(plane) == REFUSE_NONE;
}

/* The shot's main plane descriptor: S+0x39b8 == 1 ? S+0x30c8 : S+0x2ee8 (still_compress and step 0x26
 * pick the same slot; research-still-plane-hook.md section 2, VERIFIED). */
#ifndef FM_STILL_PLANE_SELECT_OFFSET
#define FM_STILL_PLANE_SELECT_OFFSET 0x39b8      /* X-T5 4.31; other targets: fm_target.h */
#define FM_STILL_PLANE_ALT_OFFSET    0x30c8
#define FM_STILL_PLANE_MAIN_OFFSET   0x2ee8
#endif
static const volatile uint32_t *main_plane(const void *shot)
{
    const volatile uint8_t *s = shot;
    return (const volatile uint32_t *)(s + (*(const volatile uint32_t *)(s + FM_STILL_PLANE_SELECT_OFFSET) == 1 ?
                                            FM_STILL_PLANE_ALT_OFFSET : FM_STILL_PLANE_MAIN_OFFSET));
}

static void cache_rows(uintptr_t start, uintptr_t bytes, bool clean_only)
{
    for (uintptr_t a = start & ~(uintptr_t)(LINE - 1); a < start + bytes; a += LINE) {
        if (clean_only)
            __asm__ volatile("dc cvac, %0" ::"r"(a) : "memory");
        else
            __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
    }
}

/* A copy of descriptor d cut to rectangle r (start at (left, top), pitch kept). */
static const void *cut(uint32_t *copy, const volatile uint32_t *d, struct fm_aspect_rect r)
{
    for (unsigned i = 0; i < D_WORDS; ++i)
        copy[i] = d[i];
    uint64_t offset = (uint64_t)r.top * d[D_PITCH] + (uint64_t)r.left * 2;
    uint64_t addr = (d[D_ADDR_LO] | (uint64_t)d[D_ADDR_HI] << 32) + offset;
    copy[D_ADDR_LO] = (uint32_t)addr;
    copy[D_ADDR_HI] = (uint32_t)(addr >> 32);
    copy[D_SIZE] = d[D_SIZE] - (uint32_t)offset;        /* the tail of the same buffer */
    copy[D_BYTES] = r.width * 2;
    copy[D_HEIGHT] = r.height;
    return copy;
}

/* Thumbnail (160x120) / preview (640x480) canvas: the stock 3:2 picture fills the width and rows
 * centered (preview 24..455, thumbnail 6..113: 27/40 of the width). Black outside the saved window: the
 * picture rectangle worked out in canvas coordinates (DIGITAL CROP and ASPECT RATIO), or with MATTE the
 * plane window scaled to the canvas (the matte border itself is already in the plane the canvas was made
 * from). The rows outside the picture are black already. */
static void letterbox(const volatile uint32_t *d, const struct fm_shot_geometry *g, unsigned plane_w, unsigned plane_h,
                      unsigned width, unsigned height)
{
    uint64_t addr = d[D_ADDR_LO] | (uint64_t)d[D_ADDR_HI] << 32;
    uint32_t pitch = d[D_PITCH];
    if (d[D_BYTES] != width * 2 || d[D_HEIGHT] != height || !addr || (addr & 3) || pitch < width * 2 ||
        (uint64_t)pitch * height > d[D_SIZE])
        return;
    unsigned picture = width * 27 / 40;
    struct fm_aspect_rect r = fm_picture_rect(g->aspect, g->dcrop, width, picture);   /* in picture coordinates */
    if (g->matte && plane_w && plane_h) {
        r.left = (unsigned)((uint64_t)g->window.left * width / plane_w) & ~1u;
        r.width = ((unsigned)((uint64_t)(g->window.left + g->window.width) * width / plane_w) & ~1u) - r.left;
        r.top = (unsigned)((uint64_t)g->window.top * picture / plane_h);
        r.height = (unsigned)((uint64_t)(g->window.top + g->window.height) * picture / plane_h) - r.top;
    }
    if (same_rect(r, width, picture))
        return;
    unsigned row0 = (height - picture) / 2;
    const uint32_t black = FM_COLOR_RGB_TO_YUYV601_WORD(0, 0, 0);
    for (unsigned y = 0; y < height; ++y) {
        bool row_in = r.height == picture ? true : (y >= row0 + r.top && y < row0 + r.top + r.height);
        unsigned x0 = row_in ? r.left : width, x1 = row_in ? r.left + r.width : width;   /* kept [x0, x1) */
        if (row_in && x0 == 0 && x1 == width)
            continue;
        uintptr_t row = (uintptr_t)addr + (uintptr_t)y * pitch;
        cache_rows(row, width * 2u, false);
        volatile uint32_t *p = (volatile uint32_t *)row;
        for (unsigned x = 0; x < width; x += 2)
            if (x < x0 || x >= x1)
                p[x / 2] = black;
        cache_rows(row, width * 2u, true);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    ++fm_xpan_letterboxes;
}

/* --- DESQUEEZE (compress the JPEG height to correct an anamorphic shot) --------------------------- */

/* Cap on the plane desqueeze will resample. 42M covers L (7728x5152 = 39.8M), the largest still plane, so
 * anamorphic now corrects S, M and L. The resampler shrinks height in place (output rows < input, same
 * width/pitch) so it cannot overflow the plane; reads go through the batched scratch reader. */
#define DESQUEEZE_MAX_PIXELS 42000000u

/* The squeeze ratio*100 for DESQUEEZE value (items.c order), or 0 (OFF). */
static unsigned desqueeze_ratio(void)
{
    static const uint16_t by_value[FM_DESQUEEZE_VALUES] = {0, 125, 133, 150, 160, 180, 200};
    unsigned v = fm_item_value(FM_ITEM_DESQUEEZE);
    return v < FM_DESQUEEZE_VALUES ? by_value[v] : 0;
}

/* The desqueezed height for `h` at `ratio` (ratio*100), aligned down to a JPEG MCU row (multiple of 8);
 * 0 if it would not shrink. */
static unsigned reduced_height(unsigned h, unsigned ratio)
{
    unsigned v = (h * 100u + ratio / 2u) / ratio;
    v = (v + 4u) & ~7u;
    return (v && v < h) ? v : 0;
}

/* jpeg_profile_select's stream code must be present (as selected(): p6 flash code the build cannot hash). */
static int stream_ok(void)
{
    if (*(const volatile uint32_t *)(uintptr_t)&jpeg_profile_select == LOOKUP_FIRST_WORD)
        return 1;
    fm_xpan_refused = REFUSE_STREAM;
    return 0;
}

/* Vertically compress rows [y, y + in_h) of the packed Y0,Y1,Cb,Cr plane into [y, y + out_h) in place,
 * averaging source rows by coverage (ported from x70view desqueeze-jpeg). out_h < in_h, so output row n
 * only overwrites source rows already consumed -> no scratch buffer. `stride`/`x` in bytes/pixels.
 * Non-static: the emulator (emu_mod_menu.py desqueeze_check) calls it directly on a small buffer. */
void fm_desqueeze_resample(unsigned char *src, unsigned stride, unsigned x, unsigned y, unsigned width,
                           unsigned in_h, unsigned out_h)
{
    unsigned words = width / 2u;            /* width px * 2 bytes / 4 bytes per Y0Y1CbCr word */
    const unsigned char *base = src + (uintptr_t)y * stride + (uintptr_t)x * 2u;
    for (unsigned oy = 0; oy < out_h; ++oy) {
        unsigned start = oy * in_h, end = (oy + 1u) * in_h;
        unsigned first = start / out_h, last = (end + out_h - 1u) / out_h, n = last - first;
        unsigned wt[3], total = 0;
        if (n > 3)
            return;
        for (unsigned iy = 0; iy < n; ++iy) {
            unsigned sy = first + iy;
            unsigned lo = start > sy * out_h ? start : sy * out_h;
            unsigned hi = end < (sy + 1u) * out_h ? end : (sy + 1u) * out_h;
            if (iy + 1u == n) {
                wt[iy] = 256u - total;
            } else {
                wt[iy] = ((hi - lo) * 256u + in_h / 2u) / in_h;
                if (wt[iy] > 256u - total)
                    wt[iy] = 256u - total;
            }
            total += wt[iy];
            /* Read each source row ONCE through the batched 128-byte uncached reader into a cached scratch
             * row (fm_plane_read), instead of per-word volatile loads straight off the uncached plane --
             * the dominant cost at L (scratch.h: a full-frame uncached read is ~2 s with narrow loads).
             * n <= 3 (guarded above) <= FM_SCRATCH_ROWS; the averaging below is byte-for-byte unchanged.
             * out_h < in_h so each written output row index < every source row still to be read (the
             * desqueeze invariant), and each source row is captured in scratch before any write -> safe. */
            fm_plane_read(fm_scratch[iy], base + (uintptr_t)sy * stride, words * 4u);
        }
        /* 32-bit word writes only (each Y0,Y1,Cb,Cr pair is one aligned word): the capture plane may be
         * non-cacheable device memory, where byte/unaligned access faults (osd.c notes the same for the
         * display planes). x*2 and stride are >= 4-aligned, so the words are aligned. Writes are cheap
         * (scratch.h: ~0.04 s a frame), so they stay direct. */
        volatile uint32_t *dst = (volatile uint32_t *)(src + (uintptr_t)(y + oy) * stride + (uintptr_t)x * 2u);
        for (unsigned w = 0; w < words; ++w) {
            unsigned s0 = 0, s1 = 0, s2 = 0, s3 = 0;
            for (unsigned iy = 0; iy < n; ++iy) {
                uint32_t v = ((const uint32_t *)fm_scratch[iy])[w];
                unsigned k = wt[iy];
                s0 += (v & 0xffu) * k, s1 += (v >> 8 & 0xffu) * k, s2 += (v >> 16 & 0xffu) * k, s3 += (v >> 24) * k;
            }
            dst[w] = ((s0 + 128u) >> 8) | ((s1 + 128u) >> 8 & 0xffu) << 8 | ((s2 + 128u) >> 8 & 0xffu) << 16 |
                     ((s3 + 128u) >> 8) << 24;
        }
    }
}

/* Apply DESQUEEZE to rectangle r of plane d (in place): resample its rows to the reduced height and set
 * r.height. No-op (returns 0) when OFF or it would not shrink; else 1. Cache maintained around the write. */
volatile uint32_t fm_xpan_dsq_ticks;             /* DIAG: cntvct ticks of the last desqueeze resample */

static uint64_t fm_xpan_ticks(void)
{
    uint64_t t;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t));
    return t;
}

static int desqueeze_rect(const volatile uint32_t *d, struct fm_aspect_rect *r, unsigned ratio)
{
    if (ratio <= 100 || r->height < 16)
        return 0;
    /* Size guard: skip planes larger than DESQUEEZE_MAX_PIXELS (42 MP, covers L). The resampler only
     * shrinks height in place, so it cannot overflow the plane at any supported size. */
    if ((uint64_t)r->width * r->height > DESQUEEZE_MAX_PIXELS)
        return 0;
    unsigned oh = reduced_height(r->height, ratio);
    if (!oh)
        return 0;
    uint64_t addr = d[D_ADDR_LO] | (uint64_t)d[D_ADDR_HI] << 32;
    unsigned char *src = (unsigned char *)(uintptr_t)addr;
    uint32_t pitch = d[D_PITCH];
    cache_rows((uintptr_t)(src + (uint64_t)r->top * pitch), (uint64_t)r->height * pitch, false);
    uint64_t dsq_t0 = fm_xpan_ticks();
    fm_desqueeze_resample(src, pitch, r->left, r->top, r->width, r->height, oh);
    fm_xpan_dsq_ticks = (uint32_t)(fm_xpan_ticks() - dsq_t0);
    cache_rows((uintptr_t)(src + (uint64_t)r->top * pitch), (uint64_t)oh * pitch, true);
    r->height = oh;
    ++fm_xpan_dsq;
    return 1;
}

static uint32_t crop_copy[D_WORDS];
static volatile uint32_t crop_width, crop_height;   /* nonzero only during the primary's stock call */

const void *fm_xpan_before(const void *shot, uint32_t component, uint32_t index, const void *plane)
{
    crop_width = crop_height = 0;
    if (!plane || !shot || index != 0 || component > 2)
        return plane;
    const volatile uint32_t *main = component == 0 ? plane : main_plane(shot);
    struct fm_shot_geometry g;
    bool geo = shot_geometry(main, &g);          /* ASPECT RATIO + DIGITAL CROP + MATTE (incl. check + stream) */
    unsigned ratio = desqueeze_ratio();          /* DESQUEEZE */
    if (ratio && !geo && !stream_ok())           /* desqueeze alone still needs the stock profile lookup */
        ratio = 0;
    if (!geo && ratio <= 100)                    /* nothing applies (shot_geometry set fm_xpan_refused) */
        return plane;
    uint32_t width = main[D_BYTES] / 2, height = main[D_HEIGHT];
    if (component == 1 || component == 2) {       /* thumbnail / preview: crop/matte letterbox only (desqueeze
                                                   * corrects the main JPEG; the embedded previews stay stock) */
        if (geo) letterbox(plane, &g, width, height, component == 1 ? 160 : 640, component == 1 ? 120 : 480);
        return plane;
    }
    const volatile uint32_t *d = plane;
    struct fm_aspect_rect r = geo ? g.window : (struct fm_aspect_rect){0, 0, width, height};
    desqueeze_rect(d, &r, ratio);                 /* resample the (cropped) rect in place to the reduced height */
    if (same_rect(r, width, height))
        return plane;
    crop_width = width, crop_height = height;
    fm_xpan_last[0] = width, fm_xpan_last[1] = height, fm_xpan_last[2] = r.left;
    fm_xpan_last[3] = r.top, fm_xpan_last[4] = r.width, fm_xpan_last[5] = r.height;
    fm_xpan_refused = REFUSE_NONE;
    ++fm_xpan_crops;
    return cut(crop_copy, plane, r);
}

/* Hook B (still_probe.c, before the preview resize): FILM BORDERS and DATE STAMP of a shot the primary
 * crop will take are given the saved window as their plane (a descriptor copy, as the encoder's); TONE
 * the picture rectangle. */
static uint32_t band_copy[D_WORDS], picture_copy[D_WORDS];

const void *fm_xpan_band_plane(const void *plane)
{
    struct fm_shot_geometry g;
    if (!plane || !shot_geometry(plane, &g))
        return plane;
    const volatile uint32_t *d = plane;
    if (same_rect(g.window, d[D_BYTES] / 2, d[D_HEIGHT]))
        return plane;
    return cut(band_copy, d, g.window);
}

const void *fm_xpan_picture_plane(const void *plane)
{
    struct fm_shot_geometry g;
    if (!plane || !shot_geometry(plane, &g))
        return plane;
    const volatile uint32_t *d = plane;
    if (same_rect(g.picture, d[D_BYTES] / 2, d[D_HEIGHT]))
        return plane;
    return cut(picture_copy, d, g.picture);
}

void fm_xpan_after(void)
{
    crop_width = crop_height = 0;
}

/* The encode's quality lookup (still_jpeg_encode_start's only BL to jpeg_profile_select, 0x2d14ce4):
 * during a crop it is given the stock plane size; otherwise every argument passes through. The ninth
 * argument (an out pointer) is on the stack, so it is taken and passed on as a parameter. */
int fm_xpan_profile(int kind, unsigned width, unsigned height, int format, int slot, int arg5,
                    void *limits, void *state, void *out)
{
    if (crop_width && crop_height) {
        width = crop_width, height = crop_height;
        ++fm_xpan_lookups;
    }
    return jpeg_profile_select(kind, width, height, format, slot, arg5, limits, state, out);
}
X70_HOOK_CALL(still_jpeg_encode_start, jpeg_profile_select, 1, fm_xpan_profile);

/* ---- Exif PixelX/YDimension ----------------------------------------------------------------------- */

enum { EXIF_PATCHED = 1, EXIF_NO_SIGNATURE, EXIF_BAD_TIFF, EXIF_NO_TAGS, EXIF_MISMATCH, EXIF_BAD_BUFFER };
enum { EXIF_SCAN = 0x40, EXIF_SPAN = 0x10000 };

struct tiff { const volatile uint8_t *p; uint32_t limit; bool big; };

static bool tiff_u16(const struct tiff *t, uint32_t at, uint32_t *out)
{
    if (at > t->limit || t->limit - at < 2)
        return false;
    *out = t->big ? (uint32_t)t->p[at] << 8 | t->p[at + 1] : t->p[at] | (uint32_t)t->p[at + 1] << 8;
    return true;
}

static bool tiff_u32(const struct tiff *t, uint32_t at, uint32_t *out)
{
    uint32_t a, b;
    if (!tiff_u16(t, at, &a) || !tiff_u16(t, at + 2, &b))
        return false;
    *out = t->big ? a << 16 | b : b << 16 | a;
    return true;
}

/* Entry offset of `tag` in the IFD at `ifd`, or 0. Entries: tag u16, type u16, count u32, value 4 bytes. */
static uint32_t tiff_find(const struct tiff *t, uint32_t ifd, uint32_t tag)
{
    uint32_t n, id;
    if (!ifd || !tiff_u16(t, ifd, &n) || n == 0 || n > 256)
        return 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t e = ifd + 2 + i * 12;
        if (!tiff_u16(t, e, &id))
            return 0;
        if (id == tag)
            return e;
    }
    return 0;
}

/* A SHORT or LONG, count 1, value in the entry. */
static bool tiff_value(const struct tiff *t, uint32_t e, uint32_t *type, uint32_t *value)
{
    uint32_t count;
    if (!e || !tiff_u16(t, e + 2, type) || !tiff_u32(t, e + 4, &count) || count != 1)
        return false;
    if (*type == 3)
        return tiff_u16(t, e + 8, value);
    if (*type == 4)
        return tiff_u32(t, e + 8, value);
    return false;
}


static void tiff_put(const struct tiff *t, uint32_t e, uint32_t type, uint32_t value)
{
    volatile uint8_t *v = (volatile uint8_t *)(t->p + e + 8);
    if (type == 3) {
        v[t->big ? 0 : 1] = (uint8_t)(value >> 8), v[t->big ? 1 : 0] = (uint8_t)value;
    } else {
        for (unsigned i = 0; i < 4; ++i)
            v[t->big ? 3 - i : i] = (uint8_t)(value >> (8 * i));
    }
    cache_rows((uintptr_t)v, 4, true);
}

/* The header buffer's TIFF (after "Exif\0\0") and its Exif IFD, or a result code. */
static unsigned exif_open(const volatile uint32_t *buffer, struct tiff *t, uint32_t *exif_ifd)
{
    uint64_t addr = buffer[D_ADDR_LO] | (uint64_t)buffer[D_ADDR_HI] << 32;
    uint32_t span = buffer[D_SIZE];
    fm_xpan_exif[1] = (uint32_t)addr;
    if (!addr || addr < 0x1000000u || addr >= 0x100000000ull || span < 0x200)
        return EXIF_BAD_BUFFER;
    if (span > EXIF_SPAN)
        span = EXIF_SPAN;
    cache_rows((uintptr_t)addr, span, false);           /* stock's bytes to memory, then read them there */
    __asm__ volatile("dsb sy" ::: "memory");
    const volatile uint8_t *b = (const volatile uint8_t *)(uintptr_t)addr;
    uint32_t sig = 0;
    while (sig < EXIF_SCAN && !(b[sig] == 'E' && b[sig + 1] == 'x' && b[sig + 2] == 'i' && b[sig + 3] == 'f' &&
                                b[sig + 4] == 0 && b[sig + 5] == 0))
        ++sig;
    if (sig >= EXIF_SCAN)
        return EXIF_NO_SIGNATURE;
    *t = (struct tiff){b + sig + 6, span - sig - 6, false};
    if (sig >= 4 && b[sig - 4] == 0xff && b[sig - 3] == 0xe1) {       /* APP1 length bounds the TIFF, */
        uint32_t length = (uint32_t)b[sig - 2] << 8 | b[sig - 1];   /* if it is already filled in */
        if (length >= 64 && length - 8 <= t->limit)
            t->limit = length - 8;
    }
    uint32_t magic, ifd0, type;
    if (t->p[0] == 'M' && t->p[1] == 'M')
        t->big = true;
    else if (!(t->p[0] == 'I' && t->p[1] == 'I'))
        return EXIF_BAD_TIFF;
    if (!tiff_u16(t, 2, &magic) || magic != 42 || !tiff_u32(t, 4, &ifd0))
        return EXIF_BAD_TIFF;
    if (!tiff_value(t, tiff_find(t, ifd0, 0x8769), &type, exif_ifd) || type != 4)
        return EXIF_NO_TAGS;
    return 0;
}

/* PixelX/YDimension: stock's width x height -> the saved window's. */
static unsigned exif_size(const struct tiff *t, uint32_t exif_ifd, uint32_t width, uint32_t height,
                          uint32_t new_width, uint32_t new_height)
{
    uint32_t ex = tiff_find(t, exif_ifd, 0xa002), ey = tiff_find(t, exif_ifd, 0xa003);
    uint32_t tx, ty, x, y;
    if (!tiff_value(t, ex, &tx, &x) || !tiff_value(t, ey, &ty, &y))
        return EXIF_NO_TAGS;
    fm_xpan_exif[2] = x, fm_xpan_exif[3] = y;
    if (x != width || y != height || (tx == 3 && new_width > 0xffff) || (ty == 3 && new_height > 0xffff))
        return EXIF_MISMATCH;
    if (new_width != width)
        tiff_put(t, ex, tx, new_width);
    if (new_height != height)
        tiff_put(t, ey, ty, new_height);
    ++fm_xpan_exif_patched;
    return EXIF_PATCHED;
}

/* FocalLengthIn35mmFilm (a SHORT) times DIGITAL CROP's factor, as a teleconverter reports it. */
static void exif_focal(const struct tiff *t, uint32_t exif_ifd, unsigned factor)
{
    uint32_t e = tiff_find(t, exif_ifd, 0xa405), type, mm;
    if (factor <= 100 || !tiff_value(t, e, &type, &mm) || type != 3 || !mm)
        return;
    uint32_t scaled = (mm * factor + 50) / 100;
    if (scaled > 0xffff)
        return;
    tiff_put(t, e, type, scaled);
    ++fm_xpan_focal_patched;
}

/* UserComment (UNDEFINED, stock reserves 256 bytes): "ASCII\0\0\0" then the loaded recipe's text, the
 * rest zero. Written in place, never resized. */
static void exif_comment(const struct tiff *t, uint32_t exif_ifd)
{
    unsigned length = 0;
    const char *text = fm_recipe_exif_text(&length);
    uint32_t e = tiff_find(t, exif_ifd, 0x9286), type, count, offset;
    if (!text || !length || !e || !tiff_u16(t, e + 2, &type) || type != 7 || !tiff_u32(t, e + 4, &count) ||
        count < 16 || count > 4096 || !tiff_u32(t, e + 8, &offset) || offset > t->limit || t->limit - offset < count)
        return;
    volatile uint8_t *v = (volatile uint8_t *)(t->p + offset);
    static const char code[8] = {'A', 'S', 'C', 'I', 'I', 0, 0, 0};
    for (uint32_t i = 0; i < count; ++i)
        v[i] = i < 8 ? (uint8_t)code[i] : (i - 8 < length ? (uint8_t)text[i - 8] : 0);
    cache_rows((uintptr_t)v, count, true);
    ++fm_xpan_comments;
}

/* Step 0x30's header build (four call sites, one per branch). x0 = S (the shot), x1 = info (+4: the
 * step's image index), x2 = the header buffer's descriptor. After stock, for image 0: the recipe comment;
 * and for a stock 3:2 shot with a crop: the saved size, DIGITAL CROP's 35 mm focal length and the RAW
 * sidecar note. */
uint64_t fm_xpan_head(void *shot, void *info, void *buffer, uint64_t x3, uint64_t x4, uint64_t x5,
                      uint64_t x6, uint64_t x7)
{
    fm_trace_still_mark();
    fm_trace(FM_EV_FX, FM_FX_EXIF_STOCK, 0);
    uint64_t result = still_exif_build(shot, info, buffer, x3, x4, x5, x6, x7);
    fm_trace(FM_EV_FX_DONE, FM_FX_EXIF_STOCK, (uint32_t)result);
    fm_trace_still_mark();
    if (!shot || !info || !buffer || *(const volatile uint32_t *)((const uint8_t *)info + 4) != 0)
        return result;
#if FM_STILL_SETTINGS_GATE
    if (!fm_settings_loaded())                   /* still_probe.c: settings not read on a UI task yet */
        return result;
#endif
    unsigned length = 0;
    bool comment = fm_recipe_exif_text(&length) && length;
    const volatile uint32_t *main = main_plane(shot);
    struct fm_shot_geometry g;
    bool crop = shot_geometry(main, &g);
    unsigned ratio = desqueeze_ratio();          /* DESQUEEZE */
    if (ratio && !crop && !stream_ok())
        ratio = 0;
    bool dsq = ratio > 100;
    if (!comment && !crop && !dsq)
        return result;
    fm_trace(FM_EV_FX, FM_FX_EXIF_PATCH, (comment ? 1u : 0u) | (crop ? 2u : 0u) | (dsq ? 4u : 0u));
    struct tiff t;
    uint32_t exif_ifd = 0;
    unsigned why = exif_open(buffer, &t, &exif_ifd);
    if (why) {
        fm_xpan_exif[0] = why;
        fm_trace(FM_EV_FX_DONE, FM_FX_EXIF_PATCH, why);
        return result;
    }
    if (comment)
        exif_comment(&t, exif_ifd);
    if (crop || dsq) {
        uint32_t width = main[D_BYTES] / 2, height = main[D_HEIGHT];
        struct fm_aspect_rect win = crop ? g.window : (struct fm_aspect_rect){0, 0, width, height};
        if (dsq && win.height >= 16) {           /* desqueeze reduces the saved height (as fm_xpan_before) */
            unsigned oh = reduced_height(win.height, ratio);
            if (oh)
                win.height = oh;
        }
        if (!same_rect(win, width, height))
            fm_xpan_exif[0] = exif_size(&t, exif_ifd, width, height, win.width, win.height);
        if (crop && g.dcrop)
            exif_focal(&t, exif_ifd, fm_dcrop_factor(g.dcrop));
        if (crop && !same_rect(g.picture, width, height))
            fm_sidecar_note(shot, width, height, g.picture);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    fm_trace(FM_EV_FX_DONE, FM_FX_EXIF_PATCH, fm_xpan_exif[0]);
    return result;
}
X70_HOOK_CALL(still_exif_head, still_exif_build, 1, fm_xpan_head);
X70_HOOK_CALL(still_exif_head, still_exif_build, 2, fm_xpan_head);
X70_HOOK_CALL(still_exif_head, still_exif_build, 3, fm_xpan_head);
X70_HOOK_CALL(still_exif_head, still_exif_build, 4, fm_xpan_head);
