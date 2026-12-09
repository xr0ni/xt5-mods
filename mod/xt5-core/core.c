/* Fuji Xcape core (SD card image, APP_A card region): loads FUJIMOD\XCAPE.BIN into the top of the
 * kernel page-table arena and forwards the menu lookup to it.
 *
 * The SD card loader stub (loader/loader.S, in the APP_A cave) maps this region and branches
 * menu_registry_lookup's entry here. On the first lookup with MENU open the core:
 *   1. checks the arena: the kernel's table allocator (0x58bc0) hands out 0xbe000 + index * 0x1000
 *      from the bottom; the index ([0xa4338]) must leave GUARD bytes below BASE, and every word of
 *      [BASE, BASE + SIZE) must be zero (no one has used it);
 *   2. reads XCAPE.BIN (A:, then B:): header, hook words, image; the image straight to BASE;
 *   3. installs the words like the loader: every word must hold its old or new value, the pages are
 *      mapped RWX before any write, still-old words are written, then D-cache clean (0x14c9780,
 *      whole-cache clean) and I-cache invalidate (0x5b890);
 *   4. forwards this and every later lookup to the image's lookup (header), re-checking the words on
 *      lookups with MENU open (stock code can be restored behind us);
 *   5. hands the image its re-check (rehook below) through the slot the header's last word names, so
 *      hooks the section 5 reload puts back are installed again without anyone opening MENU.
 * Any failure leaves the camera stock (the static MOD MENU row opens POWER MANAGEMENT's id 191 page,
 * whose leaves then answer stock) and is not retried until the next boot.
 * docs/research-heap-allocator.md: 0x400000..0x600000 is one EL1 RWX write-back block. */
#include <stdbool.h>
#include <stdint.h>
#include "x70mod.h"
#include "fm_target.h"

struct menu_registry_row {
    int id;
    int reserved;
    void *node;
};
extern const struct menu_registry_row menu_registry[];
extern const volatile unsigned char menu_cursor[];
int fs_file_open(const char *path, int mode, int *fd);
int fs_file_read(int fd, unsigned size, void *buffer, unsigned *done);
int fs_file_write(int fd, unsigned size, const void *buffer, unsigned *done);
int fs_file_close(int fd);
int fs_path_unlink(const char *path);             /* 0 when a directory entry was removed */

/* BOOT DIAG (temp): the boot auto-load tick (id==-1) runs on the UI mode task (loader.S mode_entry) when
 * ui_commit_pending_frame_mode commits a mode. These counters persist across its calls so the load verdict
 * can be written to FUJIMOD\BOOT.TXT. recv==0 in the file => the tick never ran (trigger/stage-1 problem);
 * recv>0 => it ran, and rec/tries/status (fm_core_status: 1 open,2 hdr,3 arena,4 read,5 install, 0 ok)
 * show why the fs load did or didn't take. This is diagnostic logging only (no probe/badge/compositor). */
#ifndef FM_BOOT_DIAG_OFF
#define FM_BOOT_DIAG_OFF 0
#endif
extern uint32_t fm_core_status;       /* defined below; forward-declared for boot_diag */
static unsigned fm_boot_recv, fm_boot_rec, fm_boot_tries;
/* BOOT DIAG: line "recv rec tries status". */
static void boot_diag(void)
{
#if FM_BOOT_DIAG_OFF
    return;                                   /* fm_target.h: no BOOT.TXT write at all (SD card writes at boot) */
#endif
    static const char paths[2][24] = {"A:\\FUJIMOD\\BOOT.TXT", "B:\\FUJIMOD\\BOOT.TXT"};
    char b[64];
    unsigned k = 0, dec[4] = { fm_boot_recv, fm_boot_rec, fm_boot_tries, fm_core_status };
    for (int i = 0; i < 4; ++i) {
        unsigned v = dec[i]; char t[10]; int n = 0;
        do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (n) b[k++] = t[--n];
        b[k++] = ' ';
    }
    b[k++] = '\n';
    for (unsigned p = 0; p < 2; ++p) {
        int fd;
        /* MODE_CREATE adds a directory entry even when the name exists (camera: four BOOT.TXT entries for one
         * file), so remove every copy first, as menu.c's write_file does. */
        for (unsigned n = 0; n < 32 && !fs_path_unlink(paths[p]); ++n)
            ;
        if (fs_file_open(paths[p], 1, &fd))   /* MODE_CREATE */
            continue;
        unsigned done = 0;
        int failed = fs_file_write(fd, k, b, &done);
        if (!fs_file_close(fd) && !failed && done == k)
            return;
    }
}

typedef int (*mapper_fn)(uintptr_t address, uint64_t size, unsigned flags);
typedef void (*cache_fn)(void);
#define MAPPER ((mapper_fn)(uintptr_t)FM_MAPPER_ADDR)
#define DCACHE_CLEAN ((cache_fn)(uintptr_t)FM_DCACHE_CLEAN_ADDR)
#define ICACHE_SYNC ((cache_fn)(uintptr_t)FM_ICACHE_SYNC_ADDR)

enum {
    BASE = 0x400000, SIZE = 0xbc000, GUARD = 0x10000, MAX_WORDS = 64,
    TABLE_INDEX = FM_TABLE_INDEX_ADDR, TABLE_FIRST = FM_TABLE_FIRST, PAGE = 0x1000, RWX = 7, MAGIC = 0x31504358 /* "XCP1" */
};

struct xcape_header {                 /* builder/build_xcape.py */
    uint32_t magic, version;
    uint64_t base;
    uint32_t image_bytes, region_bytes;
    uint64_t lookup;
    uint32_t words, reserved;
};
_Static_assert(sizeof(struct xcape_header) == 40, "header");

struct xcape_word {
    uint64_t address;
    uint32_t old, new_;
};

typedef void *(*lookup_fn)(int id, unsigned flags);

static struct xcape_word words[MAX_WORDS];
static uint32_t word_count;
static lookup_fn image_lookup;
static enum { NOT_TRIED, LOADED, FAILED } state;
uint32_t fm_core_status;             /* last failure step (0 none), for a future log */

static bool menu_open(void)
{
    return *(const volatile uint32_t *)(menu_cursor + FM_MENU_OPEN_OFFSET) != 0;
}

/* Boot auto-load (loader.S mode_entry hooks ui_commit_pending_frame_mode): true when the camera is in, or
 * is committing to, REC / live view. ui_mode base 0x25f4f18: current (+0) is the OLD mode at the hook (it
 * runs before the pending->current rotation), pending (+0xc) is the mode being committed. REC == 3 (osd.c).
 * Check both so the settle-into-REC commit at boot (pending==3) is caught as well as later in-REC commits. */
static bool rec_mode(void)
{
    const volatile uint32_t *m = (const volatile uint32_t *)(uintptr_t)FM_UI_MODE_ADDR;
    return m[0] == FM_UI_MODE_REC || m[3] == FM_UI_MODE_REC;   /* current (+0) or pending (+0xc) == REC */
}

static bool arena_free(void)
{
    uint32_t index = *(const volatile uint32_t *)TABLE_INDEX;
    if (index > 1023 || TABLE_FIRST + (uint64_t)index * PAGE + GUARD > BASE)
        return false;
    for (const volatile uint64_t *p = (const volatile uint64_t *)BASE; p < (const volatile uint64_t *)(BASE + SIZE); ++p)
        if (*p)
            return false;
    return true;
}

/* After the file read: the arena check left the range's lines in the D-cache; a DMA read would leave
 * them stale. Clean+invalidate is right for a CPU copy (dirty lines) and a DMA read alike. */
static void flush_range(uintptr_t start, uintptr_t end)
{
    for (uintptr_t a = start & ~(uintptr_t)63; a < end; a += 64)
        __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static bool read_all(int fd, void *buffer, unsigned size)
{
    unsigned done = 0;
    return !fs_file_read(fd, size, buffer, &done) && done == size;
}

static bool install(void)
{
    for (unsigned i = 0; i < word_count; ++i) {
        uint32_t now = *(const volatile uint32_t *)words[i].address;
        if (now != words[i].old && now != words[i].new_)
            return false;
    }
    for (unsigned i = 0; i < word_count; ++i)
        if (MAPPER(words[i].address & ~(uintptr_t)(PAGE - 1), PAGE, RWX))
            return false;
    for (unsigned i = 0; i < word_count; ++i) {
        volatile uint32_t *site = (volatile uint32_t *)words[i].address;
        if (*site == words[i].old)
            *site = words[i].new_;
    }
    DCACHE_CLEAN();
    ICACHE_SYNC();
    return true;
}

/* Section 5 reload. The camera puts APP_B (0x28eb000..0x3400000) back from flash about 21.5-25 s after
 * power-on, and maybe later (x70view payload runtime, "Re-check after the section 5 reload": camera
 * FFLDR logs see it), and 14 of the hook words are there: the Xcape open and input hooks, the menu entry
 * words and every still hook. The image calls rehook on each OSD frame (its hook there is APP_A, which is
 * never reloaded), the boot tick on each UI mode commit. A word read back at its stock value in two
 * checks in a row has the whole install run again: every word must read stock or ours, pages mapped
 * before the writes, only stock words written, then the caches. A word that is neither (a reload caught
 * mid-copy, or code we do not know) makes install refuse and write nothing; the next check tries again.
 * One install at a time: the GUI, UI and mode tasks can all get here. */
static volatile uint32_t install_busy, stock_checks;
uint32_t fm_core_rehooks, fm_core_rehook_refused;   /* reinstalls done / refused (some word neither) */

static bool any_stock(void)
{
    for (unsigned i = 0; i < word_count; ++i)
        if (*(const volatile uint32_t *)words[i].address == words[i].old)
            return true;
    return false;
}

static bool install_once(void)
{
    if (__atomic_exchange_n(&install_busy, 1, __ATOMIC_ACQUIRE))
        return false;                             /* another task is installing: it writes the same words */
    bool ok = install();
    __atomic_store_n(&install_busy, 0, __ATOMIC_RELEASE);
    if (ok)
        ++fm_core_rehooks;
    else
        ++fm_core_rehook_refused;
    return ok;
}

/* 0 every word ours, 1 a stock word seen once (wait for the next check), 2 installed again, 3 refused. */
static uint32_t rehook(void)
{
    if (state != LOADED || !any_stock()) {
        stock_checks = 0;
        return 0;
    }
    if (++stock_checks < 2)
        return 1;
    stock_checks = 0;
    return install_once() ? 2 : 3;
}

static bool load(void)
{
    static const char paths[2][24] = {"A:\\FUJIMOD\\XCAPE.BIN", "B:\\FUJIMOD\\XCAPE.BIN"};
    int fd = -1;
    unsigned p = 0;
    for (; p < 2 && fs_file_open(paths[p], 0, &fd); ++p)
        ;
    fm_core_status = 1;
    if (p == 2)
        return false;
    struct xcape_header h;
    bool ok = false;
    do {
        fm_core_status = 2;
        if (!read_all(fd, &h, sizeof h) || h.magic != MAGIC || h.version != 1 || h.base != BASE ||
            h.image_bytes > h.region_bytes || h.region_bytes > SIZE || h.words > MAX_WORDS ||
            h.lookup < BASE || h.lookup >= BASE + h.image_bytes)
            break;
        fm_core_status = 3;
        if (MAPPER(BASE, SIZE, RWX) || !arena_free())
            break;
        fm_core_status = 4;
        if (!read_all(fd, words, h.words * (unsigned)sizeof words[0]) || !read_all(fd, (void *)BASE, h.image_bytes))
            break;
        flush_range(BASE, BASE + SIZE);
        word_count = h.words;
        /* The image's rehook slot (its last header word: offset from BASE, 0 = an image without one). */
        if (h.reserved && !(h.reserved & 7) && (uint64_t)h.reserved + 8 <= h.region_bytes)
            *(volatile uint64_t *)(BASE + h.reserved) = (uintptr_t)rehook;
        ok = true;
    } while (0);
    fs_file_close(fd);
    if (!ok)
        return false;
    fm_core_status = 5;
    if (!install())
        return false;
    image_lookup = (lookup_fn)h.lookup;
    fm_core_status = 0;
    return true;
}

static void *stock_lookup(int id)
{
    for (const struct menu_registry_row *row = menu_registry; row->node; ++row)
        if (row->id == id)
            return row->node;
    return 0;
}

void *menu_registry_lookup(int id, unsigned flags)
{
    if (id == -1) {                               /* boot auto-load tick (loader.S mode_entry, each UI mode commit): load only, NO lookup */
        if (state == NOT_TRIED) {
            ++fm_boot_recv;                        /* BOOT DIAG: this tick ran (mode_entry fired + stage-1 ok) */
            if (rec_mode()) {                      /* ui_mode current(+0) or pending(+0xc) == REC */
                fm_boot_rec = 1;                   /* BOOT DIAG: REC gate passed */
                ++fm_boot_tries;                   /* mode commits are sparse -> attempt immediately, retry next commit */
                if (load())
                    state = LOADED;
            }
        } else {
            rehook();                              /* section 5 reload: checked on each mode commit too */
        }
#if FM_BOOT_DIAG_ONCE
        /* fm_target.h: write BOOT.TXT once, after the load attempt. Rewriting it on every mode commit is SD card
         * I/O on the UI mode task at every REC/PLAY/MENU change and at power-off (X-E5 camera, 2026-12-06: ~1 s
         * slower, 10 s black first playback, a lost JPG, 30+ s shutdown). */
        static bool diag_written;
        if (fm_boot_tries && !diag_written) {
            diag_written = true;
            boot_diag();
        }
#else
        boot_diag();                               /* BOOT DIAG: log state every mode commit (even after load) */
#endif
        return 0;                                  /* never a real registry id -> no menu side effects, no flicker */
    }
    if (state == NOT_TRIED && menu_open()) {
        state = load() ? LOADED : FAILED;         /* menu path (fallback): fs is ready, commit the verdict */
        boot_diag();                               /* BOOT DIAG: write the boot auto-load counters (temp) */
    }
    if (state != LOADED)
        return stock_lookup(id);
    if (menu_open() && any_stock())
        install_once();
    return image_lookup(id, flags);
}
X70_OVERRIDE(menu_registry_lookup);
