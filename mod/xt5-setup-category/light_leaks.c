/* Vendored unchanged from FujiMod decomp/mods/lib/light-leaks (x70view), built here with the mod flags
 * (-Os -mgeneral-regs-only): the library's -O2 build uses NEON, which stock tasks may not allow. */
/* Light leaks and the expired look: see x70_light_leaks.h. Integer only. */
#include "x70_light_leaks.h"
#include "fm_color.h"

typedef unsigned int u32;
typedef int s32;

#define EINVAL_RESULT (-22)
#define CELL X70_LEAK_CELL

/* ---- Random numbers: a seeded xorshift, mixed first so adjacent seeds differ. ---- */

struct rng { u32 state; };

static u32 mix32(u32 x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static u32 next(struct rng *r)
{
    u32 x = r->state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return r->state = x;
}

/* Uniform in lo..hi inclusive (the modulo bias of a 32-bit draw over a small range is negligible). */
static u32 between(struct rng *r, u32 lo, u32 hi)
{
    return lo + (next(r) >> 8) % (hi - lo + 1);
}

/* ---- Light colors ---- */

struct rgb { unsigned char r, g, b; };

static const struct rgb wheel[6] = {
    {255, 205, 70},     /* yellow */
    {255, 125, 25},     /* orange */
    {235, 35, 35},      /* red */
    {220, 40, 150},     /* magenta */
    {110, 50, 225},     /* violet */
    {40, 170, 225},     /* cyan */
};
static const struct rgb deep_red[3] = {{255, 90, 40}, {235, 30, 30}, {165, 15, 35}};

static void ycc(const struct rgb *c, short out[3])
{
    struct fm_color_ycbcr8 color = fm_color_rgb_to_ycbcr601(c->r, c->g, c->b);
    out[0] = (short)color.y;
    out[1] = (short)(color.cb - 128);
    out[2] = (short)(color.cr - 128);
}

static void ramp(struct x70_leak_blob *blob, const struct rgb *a, const struct rgb *b, const struct rgb *c)
{
    ycc(a, blob->ramp[0]); ycc(b, blob->ramp[1]); ycc(c, blob->ramp[2]);
}

/* ---- The plan ---- */

static void draw_blob(struct x70_leak_blob *blob, struct rng *r, u32 level, u32 color)
{
    /* Anchor: one of the four edges or four corners, with the center a little
     * outside the frame. Across-edge radii are small (a band), along-edge ones
     * large; corners are round. Inverse radii are drawn directly (Q8 of 1/fraction). */
    u32 side = between(r, 0, 7), outside = between(r, 0, 300), along = between(r, 300, 3800);
    u32 across = between(r, 560, 2100), long_axis = between(r, 300, 900);
    u32 corner = between(r, 560, 1300);
    s32 x, y;
    u32 ix, iy;
    switch (side) {
    case 0: x = -(s32)outside; y = (s32)along; ix = across; iy = long_axis; break;
    case 1: x = 4096 + (s32)outside; y = (s32)along; ix = across; iy = long_axis; break;
    case 2: x = (s32)along; y = -(s32)outside; ix = long_axis; iy = across; break;
    case 3: x = (s32)along; y = 4096 + (s32)outside; ix = long_axis; iy = across; break;
    default:
        x = (side & 1) ? 4096 + (s32)outside : -(s32)outside;
        y = (side & 2) ? 4096 + (s32)outside : -(s32)outside;
        ix = corner; iy = between(r, 560, 1300);
        break;
    }
    blob->center_x = x; blob->center_y = y;
    blob->inverse_x = ix; blob->inverse_y = iy;
    blob->strength = level == X70_LEAK_SUBTLE ? between(r, 85, 155) : between(r, 190, 256);
    if (color == X70_LEAK_RED) {
        ramp(blob, &deep_red[0], &deep_red[1], &deep_red[2]);
    } else if (color == X70_LEAK_RAINBOW) {
        u32 k = between(r, 0, 3);
        ramp(blob, &wheel[k], &wheel[k + 1], &wheel[k + 2]);
    } else if (between(r, 0, 2) == 0) {
        ramp(blob, &wheel[1], &wheel[2], &deep_red[2]);          /* orange to red */
    } else {
        ramp(blob, &wheel[0], &wheel[1], &wheel[2]);             /* yellow to orange to red */
    }
}

static u32 clamp_u8(s32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u32)v; }

/* The expired look: lifted blacks, flatter contrast, a little desaturation
 * and a small cast, all monotone maps. */
static void draw_expired(struct x70_leak_plan *plan, struct rng *r)
{
    /* Casts: yellow-green, magenta, cyan, warm, as (Cb, Cr) directions. */
    static const signed char cast[6][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}, {0, 1}, {1, 0}};
    u32 lift = between(r, 3, X70_LEAK_EXPIRED_LIFT_MAX);
    u32 contrast = between(r, 232, 252);                     /* Q8 slope about mid-gray */
    u32 saturation = between(r, X70_LEAK_EXPIRED_SAT_MIN, 240);
    u32 magnitude = between(r, 2, X70_LEAK_EXPIRED_CAST_MAX);
    u32 which = between(r, 0, 5), i;
    s32 cb = cast[which][0] * (s32)magnitude, cr = cast[which][1] * (s32)magnitude;
    u32 span = 255 - lift - lift / 3;                        /* black to `lift`, white to 255 - lift / 3 */
    plan->lift = lift;
    plan->saturation = saturation;
    plan->cast_cb = cb;
    plan->cast_cr = cr;
    for (i = 0; i < 256; ++i) {
        s32 base = (s32)lift + (s32)((i * span + 127) / 255);
        plan->luma[i] = (unsigned char)clamp_u8(128 + (((base - 128) * (s32)contrast) >> 8));
        plan->cb[i] = (unsigned char)clamp_u8(128 + ((((s32)i - 128) * (s32)saturation) >> 8) + cb);
        plan->cr[i] = (unsigned char)clamp_u8(128 + ((((s32)i - 128) * (s32)saturation) >> 8) + cr);
    }
}

static void identity(struct x70_leak_plan *plan)
{
    u32 i;
    for (i = 0; i < 256; ++i)
        plan->luma[i] = plan->cb[i] = plan->cr[i] = (unsigned char)i;
    plan->lift = 0; plan->saturation = 256; plan->cast_cb = plan->cast_cr = 0;
}

void x70_leak_plan_draw(struct x70_leak_plan *plan, u32 seed, u32 level, u32 color, u32 expired)
{
    struct rng r;
    u32 i, roll, n;
    plan->level = level < X70_LEAK_LEVELS ? level : X70_LEAK_OFF;
    plan->color = color < X70_LEAK_COLORS ? color : X70_LEAK_WARM;
    plan->expired = expired ? 1 : 0;
    plan->blobs = 0;
    r.state = mix32(seed ^ 0x6c657a6bu) | 1;
    identity(plan);
    if (plan->level != X70_LEAK_OFF) {
        /* One frame in six has no leak. Subtle leaks come one or two at a time, strong ones one to three. */
        if (between(&r, 0, 5)) {
            roll = between(&r, 0, 99);
            n = plan->level == X70_LEAK_SUBTLE ? (roll < 70 ? 1 : 2) : (roll < 30 ? 1 : roll < 80 ? 2 : 3);
            for (i = 0; i < n; ++i)
                draw_blob(&plan->blob[i], &r, plan->level, plan->color);
            plan->blobs = n;
        }
    }
    if (plan->expired)
        draw_expired(plan, &r);
}

int x70_leak_plan_active(const struct x70_leak_plan *plan)
{
    return plan->blobs || plan->expired;
}

/* ---- The light ---- */

#define ONE (1 << 24)                /* Q24: the leak's edge, in radii */
#define STEP_SHIFT (24 - 9)          /* X70_LEAK_STEPS (512) table entries over the squared radius 0..1 */
typedef long long s64;

static u32 smooth_q12(u32 q)        /* smoothstep of q in Q12, Q12 result */
{
    u32 square = (q * q) >> 12;
    return (square * (3 * 4096 - 2 * q)) >> 12;
}

static u32 isqrt32(u32 n)          /* floor of the square root */
{
    u32 root = 0, bit = 1u << 30;
    while (bit > n)
        bit >>= 2;
    while (bit) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else
            root >>= 1;
        bit >>= 2;
    }
    return root;
}

#define LIGHT_Y (X70_LEAK_LIGHT_MAX * 256)   /* the bounds of the summed light, Q8 */
#define LIGHT_C (127 * 256)

/* One leak's light at squared radius d (Q12, the center of each table step): the glow smoothstep(1 - d) times the
 * strength, with a color that runs smoothly from the core through the middle to the fringe (a quadratic Bezier in
 * d over the three ramp colors). Y, Cb and Cr in Q8 codes. */
static void glow_table(struct x70_leak_glow *glow, const struct x70_leak_blob *blob)
{
    u32 i;
    for (i = 0; i < X70_LEAK_STEPS; ++i) {
        s32 d = (s32)((2 * i + 1) * (4096 / (2 * X70_LEAK_STEPS))), e = 4096 - d, k, c[3];
        s32 g = (s32)(smooth_q12((u32)e) * blob->strength >> 12);                    /* Q8, <= 256 */
        s32 w0 = e * e >> 12, w1 = 2 * d * e >> 12, w2 = d * d >> 12;
        for (k = 0; k < 3; ++k)
            c[k] = (blob->ramp[0][k] * w0 + blob->ramp[1][k] * w1 + blob->ramp[2][k] * w2) >> 12;
        glow->y[i] = (unsigned short)(g * c[0] > LIGHT_Y ? LIGHT_Y : g * c[0]);
        glow->cb[i] = (short)(g * c[1] > LIGHT_C ? LIGHT_C : g * c[1] < -LIGHT_C ? -LIGHT_C : g * c[1]);
        glow->cr[i] = (short)(g * c[2] > LIGHT_C ? LIGHT_C : g * c[2] < -LIGHT_C ? -LIGHT_C : g * c[2]);
    }
}

int x70_leak_field_build(const struct x70_leak_plan *plan, u32 width, u32 height, struct x70_leak_field *field)
{
    u32 b;
    if (!width || !height || width > X70_LEAK_SIDE_MAX || height > X70_LEAK_SIDE_MAX)
        return EINVAL_RESULT;
    field->width = width;
    field->height = height;
    field->glows = plan->blobs;
    for (b = 0; b < plan->blobs; ++b) {
        const struct x70_leak_blob *blob = &plan->blob[b];
        struct x70_leak_glow *glow = &field->glow[b];
        /* Across the leak, in Q24 radii: u = (x / width * 4096 - center_x) * inverse_x / 256 / 4096, at the center
         * of pixel pair 0 (x = 1) and per pair; v likewise at the center of row 0 and per row. */
        s32 ku = (s32)((blob->inverse_x << 16) / width), kv = (s32)((blob->inverse_y << 16) / height);
        glow->u0 = ku - blob->center_x * (s32)blob->inverse_x * 16;
        glow->du = 2 * ku;
        glow->v0 = kv / 2 - blob->center_y * (s32)blob->inverse_y * 16;
        glow->dv = kv;
        glow_table(glow, blob);
    }
    return 0;
}

/* The pairs first..end-1 of row y inside a glow (d2 < 1), clipped to 0..pairs; 0 with no pair. `v2` gets the
 * row's squared distance (Q24). The half-width r is rounded up to Q12, so the pairs include every pair inside;
 * the per-pair test d2 < 1 drops the few outside. */
static int glow_pairs(const struct x70_leak_glow *glow, u32 y, u32 pairs, u32 *first, u32 *end, s32 *v2)
{
    s32 v = glow->v0 + (s32)y * glow->dv, low, high;
    s64 square = (s64)v * v >> 24;
    u32 r;
    if (square >= ONE)
        return 0;
    *v2 = (s32)square;
    r = (isqrt32((u32)(ONE - square)) + 1) << 12;           /* |u| < r inside */
    /* u0 + p du > -r and u0 + p du < r, du > 0. */
    low = -(s32)r - glow->u0;
    high = (s32)r - glow->u0;
    if (high <= 0)
        return 0;
    *first = low < 0 ? 0 : (u32)low / (u32)glow->du + 1;
    *end = ((u32)high + (u32)glow->du - 1) / (u32)glow->du;
    if (*end > pairs)
        *end = pairs;
    return *first < *end;
}

/* ---- Applying ---- */

static u32 clip8(s32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u32)v; }

struct row_glow { const struct x70_leak_glow *glow; s32 v2; u32 first, end; };

/* The light of pairs first..end-1 of one row from `count` glows that each reach all of them (Q8 Y, Cb, Cr per
 * pair, summed and bounded), then the pixels: Y += L (255 - Y) / 256 and Cb, Cr += C (255 - Y) / 256, dithered by
 * a coordinate hash (no mutable state, so any order or split of rows gives the same pixels), after the expired
 * maps. A glow's squared distance is (u / 4096)^2 + v2 in Q24: one multiply-accumulate per pair. The luma sum
 * needs no clip: the light is at most X70_LEAK_LIGHT_MAX * 256, so (light * (255 - v) + noise) >> 16 is at most
 * 255 - v. For a lone glow `count` and `expired` are literals, so its two copies have no per-pixel tests of
 * either. */
static inline __attribute__((always_inline)) void lit_pairs(u32 *row, const struct x70_leak_plan *plan,
    struct row_glow *const *active, u32 count, u32 first, u32 end, u32 y, int expired)
{
    s32 u[X70_LEAK_BLOBS_MAX], du[X70_LEAK_BLOBS_MAX], v2[X70_LEAK_BLOBS_MAX];
    const unsigned short *ty[X70_LEAK_BLOBS_MAX];
    const short *tb[X70_LEAK_BLOBS_MAX], *tr[X70_LEAK_BLOBS_MAX];
    u32 p, g, noise_x = 2 * first * 0x1f123bb5u, noise_y = y * 0x5f356495u;
    for (g = 0; g < count; ++g) {
        const struct x70_leak_glow *glow = active[g]->glow;
        du[g] = glow->du;
        u[g] = glow->u0 + (s32)first * du[g];
        v2[g] = active[g]->v2;
        ty[g] = glow->y; tb[g] = glow->cb; tr[g] = glow->cr;
    }
    for (p = first; p < end; ++p, noise_x += 2 * 0x1f123bb5u) {
        s32 ly = 0, lb = 0, lr = 0;
        u32 pixel = row[p], v0 = pixel & 255, v1 = (pixel >> 8) & 255;
        u32 cb = (pixel >> 16) & 255, cr = pixel >> 24;
        for (g = 0; g < count; ++g) {
            s32 t = u[g] >> 12;
            u32 d2 = (u32)(t * t + v2[g]);
            u[g] += du[g];
            if (d2 < ONE) {
                u32 i = d2 >> STEP_SHIFT;
                ly += ty[g][i]; lb += tb[g][i]; lr += tr[g][i];
            }
        }
        if (expired) {
            v0 = plan->luma[v0]; v1 = plan->luma[v1];
            cb = plan->cb[cb]; cr = plan->cr[cr];
        }
        if (ly | lb | lr) {
            s32 s0 = 255 - (s32)v0, s1 = 255 - (s32)v1, sc = 255 - (s32)((v0 + v1) >> 1);
            u32 noise0 = noise_x ^ noise_y, noise1, noise2;
            if (count > 1) {                    /* one glow's table is already bounded */
                if (ly > LIGHT_Y) ly = LIGHT_Y;
                lb = lb < -LIGHT_C ? -LIGHT_C : lb > LIGHT_C ? LIGHT_C : lb;
                lr = lr < -LIGHT_C ? -LIGHT_C : lr > LIGHT_C ? LIGHT_C : lr;
            }
            noise0 ^= noise0 >> 15; noise0 *= 0x2c1b3c6du; noise0 ^= noise0 >> 12;
            noise1 = noise0 >> 16;
            noise2 = (noise0 * 0x297a2d39u) >> 16;
            noise0 &= 65535;
            v0 += ((u32)ly * (u32)s0 + noise0) >> 16;
            v1 += ((u32)ly * (u32)s1 + noise1) >> 16;
            cb = clip8((s32)cb + ((lb * sc + (s32)noise2) >> 16));
            cr = clip8((s32)cr + ((lr * sc + (s32)(noise2 ^ 0x5555)) >> 16));
        } else if (!expired)
            continue;
        row[p] = v0 | v1 << 8 | cb << 16 | cr << 24;
    }
}

/* Pairs first..end-1 of one row under the expired look alone: the three maps. */
static void expired_pairs(u32 *row, const struct x70_leak_plan *plan, u32 first, u32 end)
{
    u32 p;
    for (p = first; p < end; ++p) {
        u32 pixel = row[p];
        row[p] = plan->luma[pixel & 255] | (u32)plan->luma[(pixel >> 8) & 255] << 8 |
                 (u32)plan->cb[(pixel >> 16) & 255] << 16 | (u32)plan->cr[pixel >> 24] << 24;
    }
}

/* The glows that reach row y, and the pairs first..end-1 any of them reaches: their count. */
static u32 row_glows(const struct x70_leak_field *field, u32 y, u32 pairs, struct row_glow *glows, u32 *first, u32 *end)
{
    u32 b, count = 0;
    *first = pairs;
    *end = 0;
    for (b = 0; b < field->glows; ++b) {
        struct row_glow *r = &glows[count];
        if (!glow_pairs(&field->glow[b], y, pairs, &r->first, &r->end, &r->v2))
            continue;
        r->glow = &field->glow[b];
        if (r->first < *first) *first = r->first;
        if (r->end > *end) *end = r->end;
        ++count;
    }
    return count;
}

/* Pairs first..end-1 of one row, split where a glow starts or ends, so each stretch runs the copy of the loop for
 * its number of glows. */
static void lit_row(u32 *row, const struct x70_leak_plan *plan, struct row_glow *glows, u32 n, u32 first,
                    u32 end, u32 pairs, u32 y)
{
    u32 cut[2 * X70_LEAK_BLOBS_MAX], cuts = 0, g, k, j;
    for (g = 0; g < n; ++g) {
        cut[cuts++] = glows[g].first;
        cut[cuts++] = glows[g].end;
    }
    for (k = 1; k < cuts; ++k)                  /* insertion sort of at most six */
        for (j = k; j && cut[j - 1] > cut[j]; --j) {
            u32 t = cut[j]; cut[j] = cut[j - 1]; cut[j - 1] = t;
        }
    if (plan->expired)
        expired_pairs(row, plan, 0, first);
    for (k = 0; k + 1 < cuts; ++k) {
        struct row_glow *active[X70_LEAK_BLOBS_MAX];
        u32 a = cut[k], b = cut[k + 1], m = 0;
        if (a == b)
            continue;
        for (g = 0; g < n; ++g)
            if (glows[g].first <= a && glows[g].end >= b)
                active[m++] = &glows[g];
        if (m == 1 && plan->expired)
            lit_pairs(row, plan, active, 1, a, b, y, 1);
        else if (m == 1)
            lit_pairs(row, plan, active, 1, a, b, y, 0);
        else if (m)                             /* overlapping leaks: rare, so one copy tests the look */
            lit_pairs(row, plan, active, m, a, b, y, (int)plan->expired);
        else if (plan->expired)
            expired_pairs(row, plan, a, b);
    }
    if (plan->expired)
        expired_pairs(row, plan, end, pairs);
}

/* xt5-mods addition: the pairs first..end-1 any glow reaches on row y (end 0: none), so a caller can read and
 * write only that stretch. Without the expired look x70_leak_rows touches no other pair. */
u32 x70_leak_row_range(const struct x70_leak_field *field, u32 y, u32 width, u32 *first, u32 *end)
{
    struct row_glow glows[X70_LEAK_BLOBS_MAX];
    u32 n = row_glows(field, y, width >> 1, glows, first, end);
    if (!n)
        *first = *end = 0;
    return n;
}

void x70_leak_rows(const struct x70_leak_plan *plan, const struct x70_leak_field *field, unsigned char *rows,
                   u32 stride, u32 width, u32 first, u32 count)
{
    u32 y, pairs = width >> 1;
    if (!x70_leak_plan_active(plan))
        return;
    for (y = first; y < first + count; ++y, rows += stride) {
        struct row_glow glows[X70_LEAK_BLOBS_MAX];
        u32 lit_first, lit_end, n = row_glows(field, y, pairs, glows, &lit_first, &lit_end);
        if (n)
            lit_row((u32 *)rows, plan, glows, n, lit_first, lit_end, pairs, y);
        else if (plan->expired)
            expired_pairs((u32 *)rows, plan, 0, pairs);
    }
}

/* The smallest |a + k d| for k = 0..n-1 (d > 0). */
static u32 nearest(s32 a, s32 d, u32 n)
{
    s32 b = a + (s32)(n - 1) * d;
    return a <= 0 && b >= 0 ? 0 : a > 0 ? (u32)a : (u32)-b;
}

int x70_leak_tiles(const struct x70_leak_plan *plan, const struct x70_leak_field *field, u32 width, u32 height)
{
    u32 tile_columns = (width + CELL - 1) / CELL, tile_rows = (height + CELL - 1) / CELL, ti, tj, b, tiles = 0;
    if (!x70_leak_plan_active(plan))
        return 0;
    if (plan->expired)
        return (int)(tile_columns * tile_rows);
    for (ti = 0; ti < tile_rows; ++ti)
        for (tj = 0; tj < tile_columns; ++tj) {
            u32 y0 = ti * CELL, rows = y0 + CELL > height ? height - y0 : CELL;
            u32 p0 = tj * CELL / 2, pairs = (tj * CELL + CELL > width ? width - tj * CELL : CELL) / 2;
            for (b = 0; b < field->glows && pairs; ++b) {
                const struct x70_leak_glow *glow = &field->glow[b];
                u32 u = nearest(glow->u0 + (s32)p0 * glow->du, glow->du, pairs) >> 12;
                u32 v = nearest(glow->v0 + (s32)y0 * glow->dv, glow->dv, rows) >> 12;
                if (u < 4096 && v < 4096 && u * u + v * v < ONE) {
                    ++tiles;
                    break;
                }
            }
        }
    return (int)tiles;
}

/* Whether any glow reaches a pair of row y. */
static int row_lit(const struct x70_leak_field *field, u32 y, u32 pairs)
{
    struct row_glow glows[X70_LEAK_BLOBS_MAX];
    u32 lit_first, lit_end;
    return row_glows(field, y, pairs, glows, &lit_first, &lit_end) != 0;
}

/* The rows where some glow's |v| < 1 (a few rows wider at each end), then trimmed to rows a glow reaches. */
void x70_leak_span(const struct x70_leak_plan *plan, const struct x70_leak_field *field, u32 width, u32 height,
                   u32 *first, u32 *end)
{
    u32 b, pairs = width >> 1, low = height, high = 0;
    *first = *end = 0;
    if (!x70_leak_plan_active(plan))
        return;
    if (plan->expired) {
        *end = height;
        return;
    }
    for (b = 0; b < field->glows; ++b) {
        const struct x70_leak_glow *glow = &field->glow[b];
        u32 lo, hi;                             /* v0 + y dv in -1..1, dv > 0 */
        if (glow->v0 >= ONE)
            continue;
        lo = glow->v0 >= -ONE ? 0 : (u32)(-ONE - glow->v0) / (u32)glow->dv;
        hi = (u32)(ONE - glow->v0) / (u32)glow->dv + 2;
        if (hi > height) hi = height;
        if (lo >= hi)
            continue;
        if (lo < low) low = lo;
        if (hi > high) high = hi;
    }
    while (low < high && !row_lit(field, low, pairs))
        ++low;
    while (high > low && !row_lit(field, high - 1, pairs))
        --high;
    if (low < high) {
        *first = low;
        *end = high;
    }
}

int x70_leak_apply(const struct x70_leak_raster *raster, const struct x70_leak_plan *plan, struct x70_leak_field *field)
{
    if (!raster || !raster->data || !raster->width || (raster->width & 1) || !raster->height ||
        (raster->stride & 3) || raster->stride < raster->width * 2 || ((unsigned long)raster->data & 3))
        return EINVAL_RESULT;
    if (!x70_leak_plan_active(plan))
        return 0;
    if (x70_leak_field_build(plan, raster->width, raster->height, field))
        return EINVAL_RESULT;
    x70_leak_rows(plan, field, raster->data, raster->stride, raster->width, 0, raster->height);
    return x70_leak_tiles(plan, field, raster->width, raster->height);
}
