#include "include/x70_glyphs.h"

#include <limits.h>

/* A build that selects no font backend can still measure cached text. */
__attribute__((weak)) const struct x70_glyph_rasterizer *x70_glyphs_rasterizer(void)
{
    return 0;
}

static int max_int(int a, int b)
{
    return a > b ? a : b;
}

static void clear_padding(struct x70_glyphs *g, unsigned int page,
                      unsigned int x, unsigned int y,
                      unsigned int w, unsigned int h)
{
    unsigned int row, column;
    unsigned int first = y * X70_GLYPHS_PAGE + x;
    unsigned int last = (y + h + 1) * X70_GLYPHS_PAGE + x;
    for (column = 0; column < w + 2; ++column) {
        g->pages[page][first + column] = 0;
        g->pages[page][last + column] = 0;
    }
    for (row = 1; row < h + 1; ++row) {
        unsigned int offset = (y + row) * X70_GLYPHS_PAGE + x;
        g->pages[page][offset] = 0;
        g->pages[page][offset + w + 1] = 0;
    }
}

void x70_glyphs_init_deferred(struct x70_glyphs *g, int tracking)
{
    unsigned int i;
    if (!g) return;
    for (i = 0; i < X70_GLYPHS_MAX; ++i)
        g->glyphs[i] = (struct x70_glyph){0};
    g->count = 0;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i) {
        g->page_state[i] = (struct x70_glyph_page){0};
        g->dirty_bounds[i].left = g->dirty_bounds[i].top = 0;
        g->dirty_bounds[i].right = g->dirty_bounds[i].bottom = 0;
    }
    g->page = 0;
    g->dirty = 0;
    g->access = 0;
    g->frames_begun = 0;
    g->frames_ended = 0;
    g->evictions = 0;
    g->tracking = tracking;
}

int x70_glyphs_read_begin(struct x70_glyphs *g)
{
    unsigned int value;
    for (;;) {
        value = g->access;
        if (value & (X70_GLYPHS_WRITER | X70_GLYPHS_RETIRED)) return 0;
        if (__sync_bool_compare_and_swap(&g->access, value, value + 1)) return 1;
    }
}

void x70_glyphs_read_end(struct x70_glyphs *g)
{
    __sync_fetch_and_sub(&g->access, 1);
}

int x70_glyphs_write_begin(struct x70_glyphs *g)
{
    return __sync_bool_compare_and_swap(&g->access, 0u, X70_GLYPHS_WRITER);
}

void x70_glyphs_write_end(struct x70_glyphs *g)
{
    __sync_fetch_and_and(&g->access, ~X70_GLYPHS_WRITER);
}

int x70_glyphs_retire(struct x70_glyphs *g)
{
    __sync_fetch_and_or(&g->access, X70_GLYPHS_RETIRED);
    return (__sync_fetch_and_add(&g->access, 0u) & ~X70_GLYPHS_RETIRED) == 0 &&
        __sync_fetch_and_add(&g->frames_begun, 0u) == __sync_fetch_and_add(&g->frames_ended, 0u);
}

int x70_glyphs_frame_begin(struct x70_glyphs *g)
{
    if (!x70_glyphs_read_begin(g)) return 0;
    __sync_fetch_and_add(&g->frames_begun, 1);
    return 1;
}

void x70_glyphs_frame_end(struct x70_glyphs *g)
{
    __sync_fetch_and_add(&g->frames_ended, 1);
}

void x70_glyphs_mark_pages(struct x70_glyphs *g, unsigned int pages)
{
    unsigned int i;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i)
        if (pages & (1u << i)) g->page_state[i].used = g->frames_begun;
}

void x70_glyphs_init(struct x70_glyphs *g, int tracking)
{
    unsigned int page, i;
    if (!g) return;
#ifdef X70_GLYPHS_EXTERNAL_PAGES
    if (g->pages)
#endif
    for (page = 0; page < X70_GLYPHS_PAGES; ++page)
        for (i = 0; i < X70_GLYPHS_PAGE * X70_GLYPHS_PAGE; ++i)
            g->pages[page][i] = 0;
    x70_glyphs_init_deferred(g, tracking);
}

static unsigned int glyph_index(const struct x70_glyphs *g,
                                 unsigned int code, unsigned int size)
{
    unsigned int first = 0, end = g->count;
    while (first < end) {
        unsigned int middle = first + (end - first) / 2;
        const struct x70_glyph *glyph = &g->glyphs[middle];
        if (glyph->size < size || (glyph->size == size && glyph->code < code))
            first = middle + 1;
        else end = middle;
    }
    return first;
}

const struct x70_glyph *x70_glyphs_find(const struct x70_glyphs *g,
                                         unsigned int code, unsigned int size)
{
    unsigned int index = glyph_index(g, code, size);
    if (index < g->count && g->glyphs[index].code == code &&
        g->glyphs[index].size == size) return &g->glyphs[index];
    return 0;
}

/* Packs a cell onto the page's shelves: 1 with its pixel origin in (*x, *y)
 * when it fits, advancing the shelves; 0 and no change otherwise. */
static int pack_cell(struct x70_glyphs *g, unsigned int page,
                     unsigned int w, unsigned int h,
                     unsigned int *x, unsigned int *y)
{
    struct x70_glyph_page *state = &g->page_state[page];
    unsigned int sx = state->shelf_x, sy = state->shelf_y;
    unsigned int sh = state->shelf_height;
    unsigned int cell_w = w + 2, cell_h = h + 2;

    if (sx + cell_w > X70_GLYPHS_PAGE) {
        sx = 0;
        sy += sh;
        sh = 0;
    }
    if (sy + cell_h > X70_GLYPHS_PAGE) return 0;
    *x = sx + 1;
    *y = sy + 1;
    state->shelf_x = sx + cell_w;
    state->shelf_y = sy;
    state->shelf_height = (unsigned int)max_int((int)sh, (int)cell_h);
    return 1;
}

static int any_page_in_state(const struct x70_glyphs *g, unsigned int state)
{
    unsigned int i;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i)
        if (g->page_state[i].state == state) return 1;
    return 0;
}

unsigned int x70_glyphs_free_pages(const struct x70_glyphs *g)
{
    unsigned int i, free = 0;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i)
        free += g->page_state[i].state == X70_GLYPH_PAGE_FREE;
    return free;
}

/* The lowest FREE page, else a RETIRING page no frame in flight may still
 * use; -1 when there is none. */
static int fill_page_choice(const struct x70_glyphs *g)
{
    unsigned int i;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i)
        if (g->page_state[i].state == X70_GLYPH_PAGE_FREE) return (int)i;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i) {
        const struct x70_glyph_page *state = &g->page_state[i];
        if (state->state == X70_GLYPH_PAGE_RETIRING &&
            (int)(g->frames_ended - state->reuse_after) >= 0) return (int)i;
    }
    return -1;
}

static void start_fill_page(struct x70_glyphs *g, unsigned int page)
{
    g->page = page;
    g->page_state[page] = (struct x70_glyph_page){0};
}

/* Drops every entry on the page and retires it. Pixels stay until reuse. */
static void evict_page(struct x70_glyphs *g, unsigned int page)
{
    struct x70_glyph_page *state = &g->page_state[page];
    unsigned int i, kept = 0;
    for (i = 0; i < g->count; ++i)
        if (g->glyphs[i].page != page) g->glyphs[kept++] = g->glyphs[i];
    g->count = kept;
    g->dirty &= ~(1u << page);
    g->dirty_bounds[page].left = g->dirty_bounds[page].top = 0;
    g->dirty_bounds[page].right = g->dirty_bounds[page].bottom = 0;
    state->state = X70_GLYPH_PAGE_RETIRING;
    state->reuse_after = g->frames_begun;
    state->shelf_x = 0;
    state->shelf_y = 0;
    state->shelf_height = 0;
    ++g->evictions;
}

int x70_glyphs_clear_idle(struct x70_glyphs *g)
{
    if (!x70_glyphs_write_begin(g)) return 0;
    const int idle = g->frames_begun == g->frames_ended;
    unsigned int page;
    if (idle)
        for (page = 0; page < X70_GLYPHS_PAGES; ++page)
            if (g->page_state[page].state == X70_GLYPH_PAGE_FILLED)
                evict_page(g, page);
    x70_glyphs_write_end(g);
    return idle;
}

/* Evicts the least recently used FILLED page, never the page being filled
 * or one the latest frame used. 0 when there is no such page. */
static int evict_victim(struct x70_glyphs *g)
{
    unsigned int i, victim = X70_GLYPHS_PAGES;
    for (i = 0; i < X70_GLYPHS_PAGES; ++i) {
        const struct x70_glyph_page *state = &g->page_state[i];
        if (i == g->page || state->state != X70_GLYPH_PAGE_FILLED ||
            state->used == g->frames_begun) continue;
        if (victim == X70_GLYPHS_PAGES ||
            (int)(state->used - g->page_state[victim].used) < 0) victim = i;
    }
    if (victim == X70_GLYPHS_PAGES) return 0;
    evict_page(g, victim);
    return 1;
}

int x70_glyphs_insert(struct x70_glyphs *g, unsigned int code, unsigned int size,
                      const unsigned char *alpha, unsigned int w, unsigned int h,
                      int left, int top, unsigned int advance)
{
    unsigned int page, x, y, index, i, row, column;
    struct x70_glyph *glyph;
    int existing;

    if (!g || size > USHRT_MAX || w > X70_GLYPHS_PAGE - 2 ||
        h > X70_GLYPHS_PAGE - 2 || advance > UCHAR_MAX ||
        left < SCHAR_MIN || left > SCHAR_MAX || top < SCHAR_MIN || top > SCHAR_MAX ||
        ((w && h) && !alpha)) return -1;
#ifdef X70_GLYPHS_EXTERNAL_PAGES
    if (!g->pages) return -1;
#endif

    if (!x70_glyphs_find(g, code, size) && g->count >= X70_GLYPHS_MAX &&
        !evict_victim(g)) return X70_GLYPHS_FULL;

    page = g->page;
    int packed = pack_cell(g, page, w, h, &x, &y);
    if (!packed) {
        /* A previous fill page can still have room for a smaller cell.
         * Reuse its shelf before evicting any glyphs. */
        unsigned int other;
        for (other = 0; other < X70_GLYPHS_PAGES; ++other)
            if (other != page && g->page_state[other].state == X70_GLYPH_PAGE_FILLED &&
                pack_cell(g, other, w, h, &x, &y)) {
                page = other;
                packed = 1;
                break;
            }
    }
    if (!packed) {
        int fill = fill_page_choice(g);
        if (fill < 0) {
            if (any_page_in_state(g, X70_GLYPH_PAGE_RETIRING)) return X70_GLYPHS_BUSY;
            if (!evict_victim(g)) return X70_GLYPHS_FULL;
            /* With no frame in flight, the page just evicted is reusable. */
            if (g->frames_ended == g->frames_begun) fill = fill_page_choice(g);
            if (fill < 0) return X70_GLYPHS_BUSY;
        }
        page = (unsigned int)fill;
        start_fill_page(g, page);
        /* An empty page always holds a cell this small. */
        if (!pack_cell(g, page, w, h, &x, &y)) return X70_GLYPHS_BUSY;
    }
    g->page = page;

    clear_padding(g, page, x - 1, y - 1, w, h);
    for (row = 0; row < h; ++row) {
        unsigned int offset = (y + row) * X70_GLYPHS_PAGE + x;
        for (column = 0; column < w; ++column)
            g->pages[page][offset + column] = alpha[row * w + column];
    }

    /* Eviction above may have removed this glyph or shifted the table. */
    index = glyph_index(g, code, size);
    existing = index < g->count && g->glyphs[index].code == code &&
        g->glyphs[index].size == size;
    if (!existing) {
        for (i = g->count; i > index; --i) g->glyphs[i] = g->glyphs[i - 1];
    }
    glyph = &g->glyphs[index];
    glyph->code = code;
    glyph->size = (unsigned short)size;
    glyph->page = (unsigned char)page;
    glyph->x = (unsigned char)x;
    glyph->y = (unsigned char)y;
    glyph->w = (unsigned char)w;
    glyph->h = (unsigned char)h;
    glyph->left = (signed char)left;
    glyph->top = (signed char)top;
    glyph->advance = (unsigned char)advance;

    if (!existing) ++g->count;
    g->page_state[page].state = X70_GLYPH_PAGE_FILLED;
    g->page_state[page].used = g->frames_begun;
    if (!(g->dirty & (1u << page))) {
        g->dirty_bounds[page].left = (unsigned short)(x - 1);
        g->dirty_bounds[page].top = (unsigned short)(y - 1);
        g->dirty_bounds[page].right = (unsigned short)(x + w + 1);
        g->dirty_bounds[page].bottom = (unsigned short)(y + h + 1);
    } else {
        if (x - 1 < g->dirty_bounds[page].left)
            g->dirty_bounds[page].left = (unsigned short)(x - 1);
        if (y - 1 < g->dirty_bounds[page].top)
            g->dirty_bounds[page].top = (unsigned short)(y - 1);
        if (x + w + 1 > g->dirty_bounds[page].right)
            g->dirty_bounds[page].right = (unsigned short)(x + w + 1);
        if (y + h + 1 > g->dirty_bounds[page].bottom)
            g->dirty_bounds[page].bottom = (unsigned short)(y + h + 1);
    }
    g->dirty |= 1u << page;

    if (!any_page_in_state(g, X70_GLYPH_PAGE_FREE) &&
        !any_page_in_state(g, X70_GLYPH_PAGE_RETIRING))
        (void)evict_victim(g);
    return 0;
}

/* The cache checks and publication every target shares. A backend only
 * supplies the font-specific raster of one code point. */
int x70_glyphs_ensure(struct x70_glyphs *g, const char *utf8,
                      unsigned int length, unsigned int size)
{
    const struct x70_glyph_rasterizer *rasterizer = x70_glyphs_rasterizer();
    const char *cursor = utf8, *end = utf8 + length;
    struct x70_glyph_bitmap bitmap, *cell;
    void *context = 0;
    unsigned int code;
    int result = 0, missing = 0, ending, artwork;

    if (!g || !utf8 || size > USHRT_MAX || !X70_GLYPH_HEIGHT(size) ||
        X70_GLYPH_HEIGHT(size) > 100u ||
        X70_GLYPH_WIDTH(size) > X70_GLYPH_HEIGHT(size)) return -1;
    while (cursor < end)
        if (!x70_glyphs_find(g, x70_utf8_next(&cursor, end), size)) {
            missing = 1;
            break;
        }
    if (!missing) return 0;
    if (!rasterizer) return -1;
    result = rasterizer->begin(utf8, length, size, &context);
    if (result) return result;
    cursor = utf8;
    while (cursor < end) {
        code = x70_utf8_next(&cursor, end);
        if (x70_glyphs_find(g, code, size)) continue;
        bitmap = (struct x70_glyph_bitmap){0};
        cell = &bitmap;
        artwork = x70_glyphs_artwork ? x70_glyphs_artwork(code, size, &cell) : 0;
        if (artwork < 0 || (!artwork && rasterizer->rasterize(code, size, &cell, context))) {
            result = -1;
            break;
        }
        if (!cell || cell->width > X70_GLYPHS_PAGE - 2u ||
            cell->height > X70_GLYPHS_PAGE - 2u ||
            (cell->width && !cell->height) || (cell->height && !cell->width) ||
            cell->advance > UCHAR_MAX || cell->left < SCHAR_MIN ||
            cell->left > SCHAR_MAX || cell->top < SCHAR_MIN ||
            cell->top > SCHAR_MAX ||
            ((cell->width && cell->height) && !cell->alpha)) {
            result = -1;
            break;
        }
        /* Readers never wait: a frame in flight gets the existing cell. */
        if (!x70_glyphs_write_begin(g)) {
            result = X70_GLYPHS_BUSY;
            break;
        }
        result = x70_glyphs_insert(g, code, size, cell->alpha,
                                   cell->width, cell->height,
                                   cell->left, cell->top, cell->advance);
        x70_glyphs_write_end(g);
        if (result) break;
    }
    ending = rasterizer->end(context);
    return ending ? ending : result;
}

unsigned int x70_utf8_encode(char *out, unsigned int code)
{
    unsigned int count;
    if (code < 0x80u) count = 1;
    else if (code < 0x800u) count = 2;
    else if (code < 0x10000u) count = 3;
    else if (code <= 1114111u) count = 4;   /* U+10FFFF */
    else { out[0] = 0; return 0; }
    if (count == 1) out[0] = (char)code;
    else {
        unsigned int i;
        for (i = count - 1; i > 0; --i) { out[i] = (char)(0x80u | (code & 0x3fu)); code >>= 6; }
        out[0] = (char)((0xf00u >> count) | code);
    }
    out[count] = 0;
    return count;
}

unsigned int x70_utf8_next(const char **text, const char *end)
{
    const unsigned char *p = (const unsigned char *)*text;
    const unsigned char *limit = (const unsigned char *)end;
    const unsigned char *start = p;
    unsigned int first, value, need, minimum, i;

    if (p >= limit) return 0;
    first = *p++;
    if (first < 0x80u) {
        *text = (const char *)p;
        return first;
    }
    if (first >= 0xc2u && first <= 0xdfu) {
        value = first & 0x1fu;
        need = 1;
        minimum = 0x80u;
    } else if (first >= 0xe0u && first <= 0xefu) {
        value = first & 0x0fu;
        need = 2;
        minimum = 0x800u;
    } else if (first >= 0xf0u && first <= 0xf4u) {
        value = first & 0x07u;
        need = 3;
        minimum = 0x10000u;
    } else {
        *text = (const char *)p;
        return 0xfffdu;
    }

    for (i = 0; i < need; ++i) {
        unsigned int next;
        if (p >= limit || (*p & 0xc0u) != 0x80u) {
            *text = (const char *)(start + 1);
            return 0xfffdu;
        }
        next = *p++;
        value = (value << 6) | (next & 0x3fu);
    }
    *text = (const char *)p;
    if (value < minimum || value > 0x10ffffu ||
        (value >= 0xd800u && value <= 0xdfffu)) return 0xfffdu;
    return value;
}

int x70_glyphs_advance(const struct x70_glyphs *g, const struct x70_glyph *glyph,
                       int letter_spacing)
{
    return glyph->advance ? (int)glyph->advance + g->tracking + letter_spacing : 0;
}

int x70_glyphs_measure(const struct x70_glyphs *g, const char *utf8,
                       unsigned int length, unsigned int size, int letter_spacing)
{
    if (!length) return 0;
    if (!g || !utf8) return -1;
    const char *cursor = utf8;
    const char *end = utf8 + length;
    int width = 0;

    while (cursor < end) {
        unsigned int code = x70_utf8_next(&cursor, end);
        const struct x70_glyph *glyph = x70_glyphs_find(g, code, size);
        int advance;
        if (!glyph) return -1;
        advance = x70_glyphs_advance(g, glyph, letter_spacing);
        if ((advance > 0 && width > INT_MAX - advance) ||
            (advance < 0 && width < INT_MIN - advance)) return -1;
        width += advance;
    }
    return width;
}
