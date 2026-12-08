/* Vendored unchanged from FujiMod decomp/mods/lib/halation (x70view), built with the mod flags. */
/* Light-source halation (x70_halation.h). Definitions mirror the NumPy
 * model in tests/oracle.py; compiled pixels equal the model's exactly. */
#include "x70_halation.h"
#include "fm_color.h"

/* X-T5: the still plane is uncached; tile rows are read through the cached view (scratch.h). */
const volatile void *fm_plane_alias_of(const volatile void *src, unsigned int bytes);
void fm_scratch_cache(const volatile void *p, unsigned int bytes, int inval);

typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef unsigned long long u64;
typedef __UINTPTR_TYPE__ address;
typedef long long s64;

#define EINVAL_RESULT (-22)
#define NOINLINE __attribute__((noinline))
#if defined(__arm__) && !defined(__clang__)
#define SMALL __attribute__((optimize("Os")))   /* set-up code: the camera build favors size */
#else
#define SMALL
#endif
#define ENOMEM_RESULT (-12)

static int overlap(address a, u32 an, address b, u32 bn) { return a < b + bn && b < a + an; }

/* extract_row.S */
void x70_halo_extract_row(const u32 *row, u32 *sum_e, u32 *sum_b, u32 cells, u32 words, const u32 *table);

/* ---- Table math: integer log2 / exp2 (prepare only). ---- */

/* log2(n), Q24, for n >= 1. */
static s32 log2_q24(u32 n)
{
    u32 p = 31, i;
    u64 m;
    s32 result;
    while (!(n >> p)) --p;
    m = p <= 30 ? (u64)n << (30 - p) : (u64)n >> 1;      /* [1, 2) in Q30 */
    result = (s32)(p << 24);
    for (i = 0; i < 24; ++i) {
        m = (m * m) >> 30;
        if (m >= (2ull << 30)) { m >>= 1; result += 1 << (23 - i); }
    }
    return result;
}

/* 2^(2^-i) in Q30, i = 1..24. */
static const u32 root_powers[24] = {
    1518500250u, 1276901417u, 1170923762u, 1121280436u, 1097253708u, 1085434106u,
    1079572136u, 1076653033u, 1075196443u, 1074468888u, 1074105294u, 1073923544u,
    1073832680u, 1073787251u, 1073764537u, 1073753181u, 1073747502u, 1073744663u,
    1073743244u, 1073742534u, 1073742179u, 1073742001u, 1073741913u, 1073741868u
};

/* round(65535 * 2^y) for y <= 0 in Q24. */
static u32 exp2_q16(s32 y)
{
    u32 whole = (u32)((-(s64)y + (1 << 24) - 1) >> 24), fraction, i;
    u64 r = 1ull << 30;
    if (whole > 40) return 0;
    fraction = (u32)(y + (s32)(whole << 24));             /* [0, 2^24) */
    for (i = 0; i < 24; ++i)
        if (fraction & (1u << (23 - i))) r = (r * root_powers[i]) >> 30;
    r >>= whole;
    return (u32)((r * 65535 + (1u << 29)) >> 30);
}

/* Nearest code: the largest code whose lower midpoint (code - 0.5) is <= v. */
static u32 encode(const u16 *linear, u32 v)
{
    u32 low = 0, high = 255;
    while (low < high) {
        u32 code = (low + high + 1) >> 1;
        if (linear[2 * code - 1] <= v) low = code; else high = code - 1;
    }
    return low;
}

/* Linear basis colors, Q8 (tests/oracle.py CORE_COLOR, RED_COLOR): the core
 * is orange, the outer halo red; film's red layer lies nearest the base. */
static const u32 core_color[3] = {256, 108, 26}, red_color[3] = {256, 26, 0};

/* RED has less green in both lobes; WARM bases stay byte-for-byte unchanged. */
static const u32 red_core_color[3] = {256, 26, 0}, red_outer_color[3] = {256, 0, 0};

static int config_valid(const struct x70_halo_config *c)
{
    return c->threshold >= 128 && c->threshold <= 250 && c->pool >= 16 && c->pool <= 256 &&
        c->ring >= 1 && c->ring <= 64 && c->surround_dark < c->surround_bright && c->surround_bright <= 255 &&
        c->core_radius >= 1 && c->core_radius <= 16 && c->halo_radius >= 1 && c->halo_radius <= 16 &&
        c->red_radius >= 1 && c->red_radius <= 16 && c->core_weight <= 1024 && c->halo_weight <= 1024 &&
        c->red_weight <= 1024 && c->gain <= 1024 && c->floor <= 65535 && c->tint <= X70_HALO_TINT_RED &&
        c->reduction >= 4 && c->reduction <= 64 && !(c->reduction & 3) &&
        c->dark_radius >= 1 && c->dark_radius <= 16 && (!c->scale || (c->scale >= 64 && c->scale <= 512)) &&
        (!c->spread || (c->spread >= 64 && c->spread <= 256));
}

int x70_halo_prepare(const struct x70_halo_config *c, struct x70_halo_tables *t)
{
    u32 k, i, b, span, d;
    s32 base;
    if (!c || !t || (((address)c | (address)t) & 3) || (address)t > ~(address)0 - sizeof(*t) ||
        overlap((address)c, sizeof(*c), (address)t, sizeof(*t)) || !config_valid(c))
        return EINVAL_RESULT;
    t->ready = 0;
    /* sRGB: v/12.92 up to 0.04045, else ((v + 0.055)/1.055)^2.4, v = k/510. */
    base = log2_q24(53805);
    for (k = 0; k <= 510; ++k)
        t->linear[k] = k <= 20 ? (u16)((k * 6553500u + 329460u) / 658920u) :
            (u16)exp2_q16((log2_q24(100 * k + 2805) - base) * 12 / 5);
    t->linear[511] = 65535;
    span = 255 - c->threshold;
    for (i = 0; i < 256; ++i) {
        u32 e = i > c->threshold ? i - c->threshold : 0;
        u32 excess = (e * e * 255 + span * span / 2) / (span * span);
        u32 linear = (t->linear[2 * i] * 255u + 32767u) / 65535u;
        t->extract[i] = excess << 16 | linear;
    }
    base = log2_q24(255);
    t->pool[0] = 0;
    for (i = 1; i < 256; ++i)
        t->pool[i] = (u16)exp2_q16((s32)(((s64)(log2_q24(i) - base) * (s32)c->pool) >> 8));
    d = c->surround_bright - c->surround_dark;
    for (i = 0; i < 256; ++i) {
        u32 n = i >= c->surround_bright ? 0 : i <= c->surround_dark ? d : c->surround_bright - i;
        t->weight[i] = (u16)((n * n * 65535u + d * d / 2) / (d * d));
    }
    for (k = 0; k <= X70_HALO_TINT_STEPS; ++k) {
        u32 rgb[3], code[3], lum, yg;
        struct fm_color_ycbcr8 ycbcr;
        if (c->tint == X70_HALO_TINT_NEUTRAL) { t->tint[k][0] = t->tint[k][1] = 0; continue; }
        for (i = 0; i < 3; ++i)
            rgb[i] = (X70_HALO_TINT_STEPS - k) *
                (c->tint == X70_HALO_TINT_RED ? red_core_color[i] : core_color[i]) + k *
                (c->tint == X70_HALO_TINT_RED ? red_outer_color[i] : red_color[i]);
        lum = (2126 * rgb[0] + 7152 * rgb[1] + 722 * rgb[2] + 5000) / 10000;
        for (i = 0; i < 3; ++i)
            code[i] = encode(t->linear, (16384 * rgb[i] + lum / 2) / lum);
        ycbcr = fm_color_rgb_to_ycbcr601(code[0], code[1], code[2]);
        yg = ycbcr.y;
        t->tint[k][0] = (short)(((s32)code[2] - (s32)yg) * 145 / (s32)yg);
        t->tint[k][1] = (short)(((s32)code[0] - (s32)yg) * 183 / (s32)yg);
    }
    /* Keep every glow code: pairing codes here creates two-code contours
     * in dark gradients after bilinear interpolation. */
    for (i = 0; i < 256; ++i) {
        u32 code = 0;
        for (b = 0; b < 256; ++b) {
            u32 v = (u32)t->linear[2 * i] + t->linear[2 * b];
            /* Same <= midpoint tie as encode(), including repeated midpoints. */
            while (code < 255 && t->linear[2 * code + 1] <= v)
                ++code;
            t->add[i][b] = (unsigned char)(code > i ? code - i : 0);
        }
    }
    t->config = *c;
    t->ready = 1;
    return 0;
}

/* ---- Geometry and validation. ---- */

static u32 shift_of(u32 r) { u32 s = 0; while ((1u << s) < r) ++s; return s; }

static int raster_valid(const struct x70_halo_raster *p)
{
    return p && !((address)p & 3) && p->data && !((address)p->data & 3) && p->width && p->height &&
        p->width <= 8192 && p->height <= 8192 && !(p->width & 1) && !(p->stride & 3) &&
        p->stride >= p->width * 2 && p->stride <= 65536 && (address)p->data <= ~(address)0 - p->height * p->stride;
}

int x70_halo_cells(const struct x70_halo_raster *p, const struct x70_halo_tables *t,
    u32 *columns, u32 *rows)
{
    u32 r;
    if (!raster_valid(p) || !t || ((address)t & 3) || t->ready != 1 || !columns || !rows)
        return EINVAL_RESULT;
    r = t->config.reduction;
    *columns = (p->width + r - 1) / r;
    *rows = (p->height + r - 1) / r;
    return 0;
}

static int workspace_valid(const struct x70_halo_raster *p, const struct x70_halo_tables *t,
    const struct x70_halo_workspace *w, u32 cells, u32 columns)
{
    u32 i, j, raster = p->height * p->stride;
    if (!w || ((address)w & 3) || !w->columns || ((address)w->columns & 3)) return EINVAL_RESULT;
    if (w->cells < cells || w->column_capacity < columns) return ENOMEM_RESULT;
    if ((address)w->columns > ~(address)0 - columns * 4 || overlap((address)w->columns, columns * 4, (address)p->data, raster) ||
        overlap((address)w->columns, columns * 4, (address)t, sizeof(*t))) return EINVAL_RESULT;
    for (i = 0; i < 4; ++i) {
        address a = (address)w->plane[i];
        if (!a || (a & 3) || a > ~(address)0 - cells * 2 || overlap(a, cells * 2, (address)p->data, raster) ||
            overlap(a, cells * 2, (address)t, sizeof(*t)) || overlap(a, cells * 2, (address)w, sizeof(*w)) ||
            overlap(a, cells * 2, (address)w->columns, columns * 4)) return EINVAL_RESULT;
        for (j = 0; j < i; ++j)
            if (overlap(a, cells * 2, (address)w->plane[j], cells * 2)) return EINVAL_RESULT;
    }
    return 0;
}

/* ---- Extraction: every other row, one read of each word. ---- */

int x70_halo_extract(const struct x70_halo_raster *p, const struct x70_halo_tables *t,
    const struct x70_halo_workspace *w, u32 first, u32 count, u32 *accumulators)
{
    u32 mw, mh, r, full, full_cells, by, bx, y, x;
    int status = x70_halo_cells(p, t, &mw, &mh);
    if (status) return status;
    if ((status = workspace_valid(p, t, w, mw * mh, mw))) return status;
    if (first > mh || count > mh - first || !accumulators || ((address)accumulators & 3) ||
        (address)accumulators > ~(address)0 - mw * 8 ||
        overlap((address)accumulators, mw * 8, (address)p->data, p->height * p->stride)) return EINVAL_RESULT;
    for (x = 0; x < 4; ++x)
        if (overlap((address)accumulators, mw * 8, (address)w->plane[x], mw * mh * 2)) return EINVAL_RESULT;
    r = t->config.reduction;
    full = 2 * shift_of(r) - 1;                             /* log2(r * r / 2) */
    full_cells = p->width / r;
    for (by = first; by < first + count; ++by) {
        u32 *sum_e = accumulators, *sum_b = accumulators + mw;
        u32 y_end = by * r + r > p->height ? p->height : by * r + r, sample_rows;
        for (bx = 0; bx < mw; ++bx) sum_e[bx] = sum_b[bx] = 0;
        for (y = by * r; y < y_end; y += 2) {
            const u32 *row = (const u32 *)(p->data + y * p->stride);
            x70_halo_extract_row(row, sum_e, sum_b, full_cells, r >> 1, t->extract);
            for (bx = full_cells; bx < mw; ++bx) {
                u32 x_end = bx * r + r > p->width ? p->width : bx * r + r, sum = 0;
                for (x = bx * r; x < x_end; x += 2) {
                    u32 pixel = row[x >> 1];
                    u32 cb = (pixel >> 16) & 255, cr = pixel >> 24;
                    u32 a = cb > 128 ? cb - 128 : 128 - cb;
                    u32 b = cr > 128 ? cr - 128 : 128 - cr;
                    u32 weight = 256 - 2 * (a > b ? a : b);
                    u32 v0 = t->extract[pixel & 255], v1 = t->extract[(pixel >> 8) & 255];
                    if (weight < 64) weight = 64;
                    sum += (((v0 >> 16) * weight) >> 8) << 16 | (v0 & 65535);
                    sum += (((v1 >> 16) * weight) >> 8) << 16 | (v1 & 65535);
                }
                sum_e[bx] += sum >> 16;
                sum_b[bx] += sum & 0xffff;
            }
        }
        sample_rows = (y_end - by * r + 1) >> 1;
        for (bx = 0; bx < mw; ++bx) {
            u32 columns = bx * r + r > p->width ? p->width - bx * r : r, n = sample_rows * columns;
            u32 at = by * mw + bx;
            if (n == (1u << full)) {
                w->plane[0][at] = (u16)((sum_e[bx] << 8) >> full);
                w->plane[1][at] = (u16)((sum_b[bx] << 8) >> full);
            } else {
                w->plane[0][at] = (u16)((sum_e[bx] << 8) / n);
                w->plane[1][at] = (u16)((sum_b[bx] << 8) / n);
            }
        }
    }
    return 0;
}

/* ---- Mask stage (reduced resolution). ---- */

static u32 reciprocal(u32 n) { return (65536 + n / 2) / n; }

static u32 valid_count(u32 at, u32 radius, u32 n)
{
    u32 low = at > radius ? at - radius : 0, high = at + radius >= n ? n - 1 : at + radius;
    return high - low + 1;
}

/* Zero-padded box mean, radius `radius`: rows src -> temporary, columns
 * temporary -> dst. dst may equal src. */
static void box(const u16 *src, u16 *dst, u16 *temporary, u32 mw, u32 mh, u32 radius, u32 *columns)
{
    u32 d = (32768 + (2 * radius + 1) / 2) / (2 * radius + 1), x, y;
    for (y = 0; y < mh; ++y) {
        const u16 *in = src + y * mw;
        u16 *out = temporary + y * mw;
        u32 sum = 0;
        for (x = 0; x < radius && x < mw; ++x) sum += in[x];
        for (x = 0; x < mw; ++x) {
            u32 v;
            if (x + radius < mw) sum += in[x + radius];
            v = (sum * d + 16384) >> 15;
            out[x] = (u16)(v > 65535 ? 65535 : v);
            if (x >= radius) sum -= in[x - radius];
        }
    }
    for (x = 0; x < mw; ++x) columns[x] = 0;
    for (y = 0; y < radius && y < mh; ++y)
        for (x = 0; x < mw; ++x) columns[x] += temporary[y * mw + x];
    for (y = 0; y < mh; ++y) {
        u16 *out = dst + y * mw;
        const u16 *add = y + radius < mh ? temporary + (y + radius) * mw : 0;
        const u16 *remove = y >= radius ? temporary + (y - radius) * mw : 0;
        for (x = 0; x < mw; ++x) {
            u32 v;
            if (add) columns[x] += add[x];
            v = (columns[x] * d + 16384) >> 15;
            out[x] = (u16)(v > 65535 ? 65535 : v);
            if (remove) columns[x] -= remove[x];
        }
    }
}

/* Zero-padded box mean of fractional radius `q8` (r + f/256, f > 0): the 2r + 1 inner taps weigh 256 and
 * the two next ones f, divided by 256 (2r + 1) + 2f. Rows src -> temporary, columns temporary -> dst. */
static u32 fractional_mean(u32 inner, u32 ends, u32 f, u32 m)
{
    u32 v = (u32)(((u64)(inner * 256u + f * ends) * m + (1u << 30)) >> 31);
    return v > 65535 ? 65535 : v;
}

static void box_fraction(const u16 *src, u16 *dst, u16 *temporary, u32 mw, u32 mh, u32 q8, u32 *columns)
{
    u32 r = q8 >> 8, f = q8 & 255, x, y;
    u32 m = (u32)(((1ull << 31) + (256u * (2 * r + 1) + 2 * f) / 2) / (256u * (2 * r + 1) + 2 * f));
    for (y = 0; y < mh; ++y) {
        const u16 *in = src + y * mw;
        u16 *out = temporary + y * mw;
        u32 sum = 0;
        for (x = 0; x < r && x < mw; ++x) sum += in[x];
        for (x = 0; x < mw; ++x) {
            u32 ends = (x > r ? in[x - r - 1] : 0) + (x + r + 1 < mw ? in[x + r + 1] : 0);
            if (x + r < mw) sum += in[x + r];
            out[x] = (u16)fractional_mean(sum, ends, f, m);
            if (x >= r) sum -= in[x - r];
        }
    }
    for (x = 0; x < mw; ++x) columns[x] = 0;
    for (y = 0; y < r && y < mh; ++y)
        for (x = 0; x < mw; ++x) columns[x] += temporary[y * mw + x];
    for (y = 0; y < mh; ++y) {
        u16 *out = dst + y * mw;
        const u16 *add = y + r < mh ? temporary + (y + r) * mw : 0;
        const u16 *remove = y >= r ? temporary + (y - r) * mw : 0;
        const u16 *before = y > r ? temporary + (y - r - 1) * mw : 0;
        const u16 *after = y + r + 1 < mh ? temporary + (y + r + 1) * mw : 0;
        for (x = 0; x < mw; ++x) {
            if (add) columns[x] += add[x];
            out[x] = (u16)fractional_mean(columns[x], (before ? before[x] : 0u) + (after ? after[x] : 0u), f, m);
            if (remove) columns[x] -= remove[x];
        }
    }
}

/* A box of radius q8 / 256 cells: the integer box when the radius is whole. */
static void box_q8(const u16 *src, u16 *dst, u16 *temporary, u32 mw, u32 mh, u32 q8, u32 *columns)
{
    if (q8 & 255)
        box_fraction(src, dst, temporary, mw, mh, q8, columns);
    else
        box(src, dst, temporary, mw, mh, q8 >> 8, columns);
}

static void blur4(const u16 *src, u16 *dst, u16 *temporary, u32 mw, u32 mh, u32 q8, u32 *columns)
{
    box_q8(src, dst, temporary, mw, mh, q8, columns);
    box_q8(dst, dst, temporary, mw, mh, q8, columns);
    box_q8(dst, dst, temporary, mw, mh, q8, columns);
    box_q8(dst, dst, temporary, mw, mh, q8, columns);
}

/* A spread's box radius in Q8 cells: the radius times the spread scale and the glow size, at least 1/256. */
static u32 spread_q8(u32 radius, u32 scale, u32 spread)
{
    u32 v = radius * scale;
    if (spread)
        v = (v * spread + 128) >> 8;
    return v ? v : 1;
}

/* A whole-cell radius scaled by the config's spread scale, rounded, at least 1. */
static u32 scaled_cells(u32 radius, u32 scale)
{
    u32 v = (radius * scale + 128) >> 8;
    return v ? v : 1;
}

int x70_halo_mask(const struct x70_halo_raster *p, const struct x70_halo_tables *t,
    const struct x70_halo_workspace *w)
{
    const struct x70_halo_config *c;
    u32 mw, mh, x, y, R, D, lit = 0, interior, scale;
    u16 *source, *bright, *horizontal, *light;
    int status = x70_halo_cells(p, t, &mw, &mh);
    if (status) return status;
    if ((status = workspace_valid(p, t, w, mw * mh, mw))) return status;
    c = &t->config;
    scale = c->scale ? c->scale : 256;
    R = scaled_cells(c->ring, scale);
    source = w->plane[0]; bright = w->plane[1]; horizontal = w->plane[2]; light = w->plane[3];
    D = scaled_cells(c->dark_radius, scale);
    interior = reciprocal(2 * D + 1);
    /* Pooled source, and in-frame horizontal means of linear luma over D
     * cells (Q8 extra bits). */
    for (y = 0; y < mh; ++y) {
        u16 *e = source + y * mw;
        const u16 *b = bright + y * mw;
        u16 *h = horizontal + y * mw;
        u32 sum = 0;
        for (x = 0; x < mw; ++x) e[x] = t->pool[e[x] >> 8];
        for (x = 0; x < D && x < mw; ++x) sum += b[x] >> 8;
        for (x = 0; x < mw; ++x) {
            if (x + D < mw) sum += b[x + D] >> 8;
            h[x] = (u16)((sum * (x >= D && x + D < mw ? interior : reciprocal(valid_count(x, D, mw)))) >> 8);
            if (x >= D) sum -= b[x - D] >> 8;
        }
    }
    /* Vertical means: each cell's area brightness, the in-frame mean over
     * (2D+1)^2 cells (plane 3), so small dark details on a bright surface
     * do not count as a dark surround. */
    for (x = 0; x < mw; ++x) w->columns[x] = 0;
    for (y = 0; y < D && y < mh; ++y)
        for (x = 0; x < mw; ++x) w->columns[x] += horizontal[y * mw + x];
    for (y = 0; y < mh; ++y) {
        u32 ry = y >= D && y + D < mh ? interior : reciprocal(valid_count(y, D, mh));
        for (x = 0; x < mw; ++x) {
            u32 mean;
            if (y + D < mh) w->columns[x] += horizontal[(y + D) * mw + x];
            mean = (u32)(((u64)w->columns[x] * ry) >> 24);
            light[y * mw + x] = (u16)(mean > 255 ? 255 : mean);
            if (y >= D) w->columns[x] -= horizontal[(y - D) * mw + x];
        }
    }
    /* Surround: the darkest area within R cells (row minima into plane 2,
     * then column minima). A source glows by how dark the dark side of its
     * boundary is: point lights and the edges of windows or a flashlight's
     * hot spot against darker surroundings, not the interior of a large
     * clipped area or a bright surface among bright ones. */
    for (y = 0; y < mh; ++y) {
        const u16 *a = light + y * mw;
        u16 *h = horizontal + y * mw;
        for (x = 0; x < mw; ++x) {
            u32 k = x > R ? x - R : 0, end = x + R < mw ? x + R : mw - 1, m = 255;
            for (; k <= end; ++k)
                if (a[k] < m) m = a[k];
            h[x] = (u16)m;
        }
    }
    for (y = 0; y < mh; ++y) {
        u32 k0 = y > R ? y - R : 0, k1 = y + R < mh ? y + R : mh - 1;
        u16 *e = source + y * mw;
        for (x = 0; x < mw; ++x) {
            u32 k, m = 255;
            for (k = k0; k <= k1; ++k)
                if (horizontal[k * mw + x] < m) m = horizontal[k * mw + x];
            e[x] = (u16)((e[x] * (u32)t->weight[m] + 32768) >> 16);
        }
    }
    /* Denoise the reduced source before spreading. Dark-surround weights
     * already use area means; no full-resolution noise enters those weights. */
    box_q8(source, source, horizontal, mw, mh, scale, w->columns);
    /* Spreads: red -> plane 1, halo -> plane 3, core -> plane 0 (temporary 2). */
    blur4(source, bright, horizontal, mw, mh, spread_q8(c->red_radius, scale, c->spread), w->columns);
    blur4(source, light, horizontal, mw, mh, spread_q8(c->halo_radius, scale, c->spread), w->columns);
    blur4(source, source, horizontal, mw, mh, spread_q8(c->core_radius, scale, c->spread), w->columns);
    for (x = 0; x < mw * mh; ++x) {
        u32 cp = (source[x] * c->core_weight) >> 8;
        u32 hp = (light[x] * c->halo_weight + bright[x] * c->red_weight) >> 8;
        /* Bound the broad lobes before gain: dense strings of sources cannot
         * accumulate an arbitrarily bright veil. Keep the narrow core. */
        hp = (hp * 512u) / (hp + 512u);
        u32 total = cp + hp, code, tint;
        u32 raw = (total * c->gain) >> 8;
        u32 ly = raw ? (u32)((u64)raw * raw / (raw + c->floor)) : 0;
        if (!ly) { horizontal[x] = 0; continue; }
        if (ly > 65535) ly = 65535;
        code = encode(t->linear, (u32)ly);
        if (!code) { horizontal[x] = 0; continue; }
        tint = (hp * X70_HALO_TINT_STEPS + total / 2) / total;
        horizontal[x] = (u16)(code | tint << 8);
        lit += code != 0;
    }
    return (int)lit;
}

/* ---- Compositing: lit tiles only. ---- */

static u32 clip8(s32 v)
{
#if defined(__arm__)
    u32 r;
    __asm__("usat %0, #8, %1" : "=r"(r) : "r"(v));
    return r;
#else
    return v < 0 ? 0 : v > 255 ? 255 : (u32)v;
#endif
}

/* Cubic B-spline interpolation of the cell light: smooth to the second
 * derivative (no plateau at a cell center, no crease at a cell edge, so the
 * glow keeps no trace of the cell grid) and never negative (it does not ring).
 *
 * Between four samples V0..V3 the curve is the cubic
 * f(u) = (A u^3 + B u^2 + C u + D) / 6, A = -V0 + 3V1 - 3V2 + V3,
 * B = 3V0 - 6V1 + 3V2, C = 3V2 - 3V0, D = V0 + 4V1 + V2, walked by forward
 * differences from u0 = 1/(2r) one pixel at a time: three adds a pixel. The
 * walk's start (f and three differences) is linear in V, so per tile each
 * cell row's start is computed once and walked down the tile the same way;
 * each pixel row takes its start from there. Down the tile the k-th
 * difference is carried << (0, L - 1, 2L - 2, 3L - 4) bits (2^L <= r): its
 * rounding stays far below a code at the end of a row (0.06 at r = 32) and
 * every value within half the s32 range. The light's color, a
 * slowly varying ratio, is the spline's at the tile's corners, interpolated
 * linearly in between. */
static void spline_weights(s32 *w, u32 r)        /* Q8 weights of the four cells at u0 */
{
    u32 u = 32768u / r, v = 65536 - u;
    u32 u2 = (u * u) >> 16, u3 = (u2 * u) >> 16, v2 = (v * v) >> 16, v3 = (v2 * v) >> 16;
    w[0] = (s32)((v3 * 256 + 196608) / 393216);  /* (1-u)^3/6 */
    w[3] = (s32)((u3 * 256 + 196608) / 393216);  /* u^3/6 */
    w[1] = (s32)(((3 * u3 + 4 * 65536 - 6 * u2) * 256 + 196608) / 393216);
    w[2] = 256 - w[0] - w[1] - w[3];
}

/* k[i] = n_i / (48 r^3) 2^scale, rounded: f(u0) from D, C, B, A; the first
 * difference from C, B, A; the second from B, A; the third from A. */
NOINLINE static void constants(s32 *k, u32 r, u32 scale)
{
    static const unsigned char power[10] = {3, 2, 1, 0, 2, 1, 0, 1, 0, 0};   /* n = factor r^power */
    static const unsigned char factor[10] = {8, 4, 2, 1, 8, 16, 26, 16, 72, 48};
    u32 i, j, d = 48 * r * r * r;
    for (i = 0; i < 10; ++i) {
        u64 n = factor[i];
        for (j = 0; j < power[i]; ++j) n *= r;
        k[i] = (s32)(((n << scale) + d / 2) / d);
    }
}

/* The walk's start d[0..3] from four samples: along a row from codes << 8
 * (products >> 16: << 23), down a tile from those (products >> 23: unscaled). */
NOINLINE static void walk_across(s32 *d, const s32 *k, s32 v0, s32 v1, s32 v2, s32 v3)
{
    s32 a = v3 - v0 + 3 * (v1 - v2), b = 3 * (v0 - 2 * v1 + v2), c = 3 * (v2 - v0), e = v0 + 4 * v1 + v2;
    d[0] = (s32)(((s64)e * k[0] + (s64)c * k[1] + (s64)b * k[2] + (s64)a * k[3] + 32768) >> 16);
    d[1] = (s32)(((s64)c * k[4] + (s64)b * k[5] + (s64)a * k[6] + 32768) >> 16);
    d[2] = (s32)(((s64)b * k[7] + (s64)a * k[8] + 32768) >> 16);
    d[3] = (s32)(((s64)a * k[9] + 32768) >> 16);
}

NOINLINE SMALL static void walk_down(s32 *d, const s32 *k, s64 v0, s64 v1, s64 v2, s64 v3)
{
    /* k[i] multiplies term[use[i]] (e, c, b, a) into d[out[i]]: one loop keeps the 64-bit code small. */
    static const unsigned char use[10] = {0, 1, 2, 3, 1, 2, 3, 2, 3, 3}, out[10] = {0, 0, 0, 0, 1, 1, 1, 2, 2, 3};
    s64 term[4], sum[4] = {1 << 22, 1 << 22, 1 << 22, 1 << 22};
    u32 i;
    term[0] = v0 + 4 * v1 + v2; term[1] = 3 * (v2 - v0); term[2] = 3 * (v0 - 2 * v1 + v2); term[3] = v3 - v0 + 3 * (v1 - v2);
    for (i = 0; i < 10; ++i) sum[out[i]] += term[use[i]] * k[i];
    for (i = 0; i < 4; ++i) d[i] = (s32)(sum[i] >> 23);
}

#define STEP(d) ((d)[0] += (d)[1], (d)[1] += (d)[2], (d)[2] += (d)[3])

/* A tile's walks (pairs.S reads these offsets): v[k] walks the row's k-th
 * difference down the tile, carried << carry[k - 1]; the color b, c (Q16
 * tint) and its per-pair steps sb, sr, each stepped per row by d*; the dither
 * hash's x term of the first pixel written and y term of the first row; the
 * pairs of the row before the first written (the frame's left edge). */
struct tile_walk {
    s32 v[4][4];
    u32 carry[3];
    s32 b, sb, c, sr, db, dsb, dc, dsr;
    u32 xh, yh, skip;
};

#if defined(__arm__)
void x70_halo_tile(u32 *row, u32 stride, u32 rows, u32 pairs, const unsigned char *add, struct tile_walk *w);
#else
/* The model of pairs.S: per row, the luma walk along it (Q8 codes << 15) a
 * pixel at a time and the color a pair at a time. */
static void x70_halo_tile(u32 *row, u32 stride, u32 rows, u32 pairs, const unsigned char *add, struct tile_walk *w)
{
    for (; rows; --rows, row = (u32 *)((unsigned char *)row + stride)) {
        s32 h0 = w->v[0][0], h1 = w->v[1][0] >> w->carry[0], h2 = w->v[2][0] >> w->carry[1];
        s32 h3 = w->v[3][0] >> w->carry[2], b = w->b, c = w->c, k;
        u32 xh = w->xh, yh = w->yh, *p = row, *end = row + pairs, i;
        /* reads through the cached view when there is one (lines dropped first: earlier passes wrote the
         * plane); writes stay on the plane. Each pixel is read once, before its own write. */
        const volatile void *view = fm_plane_alias_of(row, pairs * 4);
        const u32 *rd = row;
        if (view) {
            fm_scratch_cache(view, pairs * 4, 1);
            rd = (const u32 *)(address)view;
        }
        for (k = 0; k < 4; ++k) { w->v[k][0] += w->v[k][1]; w->v[k][1] += w->v[k][2]; w->v[k][2] += w->v[k][3]; }
        w->b += w->db; w->c += w->dc;
        for (i = w->skip; i; --i) { h0 += h1; h1 += h2; h2 += h3; h0 += h1; h1 += h2; h2 += h3; b += w->sb; c += w->sr; }
        for (; p < end; ++p) {
            u32 pixel = rd[p - row], v0 = pixel & 255, v1 = (pixel >> 8) & 255;
            /* Coordinate hash: no mutable random state, so range/core
             * splits produce identical pixels. Sub-code dither only. */
            u32 n0 = xh ^ yh, n1 = (xh + 0x1f123bb5u) ^ yh, c0, c1, d0, d1, sum;
            n0 ^= n0 >> 16; n1 ^= n1 >> 16;
            c0 = clip8(((h0 >> 7) + (s32)(n0 & 65535)) >> 16);
            h0 += h1; h1 += h2; h2 += h3;
            c1 = clip8(((h0 >> 7) + (s32)(n1 & 65535)) >> 16);
            h0 += h1; h1 += h2; h2 += h3;
            d0 = add[v0 << 8 | c0]; d1 = add[v1 << 8 | c1]; sum = d0 + d1;
            if (sum) {
                s32 kbp = (b + 32768) >> 16, krp = (c + 32768) >> 16;
                *p = (v0 + d0) | (v1 + d1) << 8 |
                    clip8((s32)((pixel >> 16) & 255) + (((s32)sum * kbp + 256) >> 9)) << 16 |
                    clip8((s32)(pixel >> 24) + (((s32)sum * krp + 256) >> 9)) << 24;
            }
            b += w->sb; c += w->sr;
            xh += 2 * 0x1f123bb5u;
        }
        w->sb += w->dsb; w->sr += w->dsr;
        w->yh += 0x5f356495u;
    }
}
#endif

/* Per-tile set-up only (the pixels are x70_halo_tile's): compiled for size. */
SMALL int x70_halo_composite(const struct x70_halo_raster *p, const struct x70_halo_tables *t,
    const struct x70_halo_workspace *w, u32 first, u32 count)
{
    u32 mw, mh, r, ti, tj, lit = 0, i, j, m, step, L, carry[4];
    s32 w0[4], across[10], down[10];
    const u16 *light;
    int status = x70_halo_cells(p, t, &mw, &mh);
    if (status) return status;
    if ((status = workspace_valid(p, t, w, mw * mh, mw))) return status;
    if (first > mh + 1 || count > mh + 1 - first) return EINVAL_RESULT;
    r = t->config.reduction;
    for (L = 0; (2u << L) <= r; ++L) {}
    carry[0] = 0; carry[1] = L - 1; carry[2] = 2 * L - 2; carry[3] = 3 * L - 4;
    spline_weights(w0, r);
    constants(across, r, 31);      /* code << 8 -> << 23 */
    constants(down, r, 23);        /* unscaled */
    step = 65536 / r;              /* Q16 1/r: the color's step per row; per pair 2/r */
    light = w->plane[2];
    for (ti = first; ti < first + count; ++ti) {
        s32 top = (s32)(ti * r) - (s32)(r / 2);             /* row of cell row ti-1's center */
        u32 ys = top < 0 ? 0 : (u32)top, ye = top + (s32)r > (s32)p->height ? p->height : (u32)(top + (s32)r);
        const u16 *rows[5];
        if (ys >= ye) continue;
        for (i = 0; i < 5; ++i) {
            s32 cy = (s32)ti - 2 + (s32)i;
            rows[i] = light + (cy < 0 ? 0 : cy >= (s32)mh ? mh - 1 : (u32)cy) * mw;
        }
        for (tj = 0; tj <= mw; ++tj) {
            s32 left = (s32)(tj * r) - (s32)(r / 2);
            u32 xs = left < 0 ? 0 : (u32)left, xe = left + (s32)r > (s32)p->width ? p->width : (u32)(left + (s32)r);
            u32 col[5], y, any = 0;
            struct tile_walk tw;
            for (i = 0; i < 5; ++i) {
                s32 cx = (s32)tj - 2 + (s32)i;
                col[i] = cx < 0 ? 0 : cx >= (s32)mw ? mw - 1 : (u32)cx;
            }
            for (i = 0; i < 4; ++i)
                any |= rows[i][col[0]] | rows[i][col[1]] | rows[i][col[2]] | rows[i][col[3]];
            if (!(any & 255) || xs >= xe) continue;
            ++lit;
            {
                /* Luma: each cell row's walk along it, then each difference k walked down the tile. */
                s32 h[4][4], T[5][5][2], edge[5][4], corner[2][4];
                for (i = 0; i < 4; ++i) {
                    const u16 *c = rows[i];
                    walk_across(h[i], across, (s32)(c[col[0]] & 255) << 8, (s32)(c[col[1]] & 255) << 8,
                        (s32)(c[col[2]] & 255) << 8, (s32)(c[col[3]] & 255) << 8);
                }
                for (j = 0; j < 4; ++j)
                    walk_down(tw.v[j], down, (s64)h[0][j] << carry[j], (s64)h[1][j] << carry[j],
                        (s64)h[2][j] << carry[j], (s64)h[3][j] << carry[j]);
                /* Color: each cell's Cb, Cr; per cell row at this tile's first column and the next's (Q8),
                 * then the corners (Q16): corner[0] at the tile's first row, [1] at the next tile row's, each
                 * Cb here, Cb next, Cr here, Cr next. */
                for (i = 0; i < 5; ++i)
                    for (m = 0; m < 5; ++m) {
                        const short *k = t->tint[rows[i][col[m]] >> 8];
                        T[i][m][0] = k[0]; T[i][m][1] = k[1];
                    }
                for (i = 0; i < 5; ++i)
                    for (j = 0; j < 4; ++j) {
                        u32 n = j & 1, ch = j >> 1;
                        edge[i][j] = T[i][n][ch] * w0[0] + T[i][n + 1][ch] * w0[1] + T[i][n + 2][ch] * w0[2] +
                            T[i][n + 3][ch] * w0[3];
                    }
                for (i = 0; i < 2; ++i)
                    for (j = 0; j < 4; ++j)
                        corner[i][j] = edge[i][j] * w0[0] + edge[i + 1][j] * w0[1] + edge[i + 2][j] * w0[2] +
                            edge[i + 3][j] * w0[3];
                /* Bilinear: the start and the per-pair step of each row, each stepped down the rows. */
                tw.b = corner[0][0]; tw.c = corner[0][2];
                tw.sb = (s32)(((s64)(corner[0][1] - corner[0][0]) * step) >> 15);
                tw.sr = (s32)(((s64)(corner[0][3] - corner[0][2]) * step) >> 15);
                tw.db = (s32)(((s64)(corner[1][0] - corner[0][0]) * step) >> 16);
                tw.dc = (s32)(((s64)(corner[1][2] - corner[0][2]) * step) >> 16);
                tw.dsb = (s32)(((s64)((s32)(((s64)(corner[1][1] - corner[1][0]) * step) >> 15) - tw.sb) * step) >> 16);
                tw.dsr = (s32)(((s64)((s32)(((s64)(corner[1][3] - corner[1][2]) * step) >> 15) - tw.sr) * step) >> 16);
            }
            for (y = (u32)((s32)ys - top); y; --y) {            /* the frame's top edge: half a tile */
                for (j = 0; j < 4; ++j) STEP(tw.v[j]);
                tw.b += tw.db; tw.sb += tw.dsb; tw.c += tw.dc; tw.sr += tw.dsr;
            }
            tw.carry[0] = carry[1]; tw.carry[1] = carry[2]; tw.carry[2] = carry[3];
            tw.skip = (xs - (u32)left) >> 1;
            tw.xh = xs * 0x1f123bb5u; tw.yh = ys * 0x5f356495u;
            x70_halo_tile((u32 *)(p->data + ys * p->stride) + (xs >> 1), p->stride, ye - ys, (xe - xs + 1) >> 1,
                &t->add[0][0], &tw);
        }
    }
    return (int)lit;
}

int x70_halo_process(const struct x70_halo_raster *p, const struct x70_halo_tables *t,
    const struct x70_halo_workspace *w, u32 *accumulators)
{
    u32 mw, mh;
    int status = x70_halo_cells(p, t, &mw, &mh), lit;
    if (status) return status;
    if (!t->config.gain) return 0;
    if ((status = x70_halo_extract(p, t, w, 0, mh, accumulators))) return status;
    if ((lit = x70_halo_mask(p, t, w)) <= 0) return lit;
    status = x70_halo_composite(p, t, w, 0, mh + 1);
    return status < 0 ? status : lit;
}
