/* X-T5 4.32 AirDrop host for the x70view PR #3235 AirDrop app (airdrop_app.c).
 *
 * The app (airdrop_payload) has no camera addresses: it asks the host for file/dir access, the
 * shared Linux window, cache flush, BLE advert and the Linux shell. This file is that host for
 * xt5-mods' XMOD menu, with the same architecture the X-M5/GFX100RF hosts use:
 *   - the worker task (created once from the display hook) owns every heavy operation:
 *     airdrop_payload.init/step and encoding all 640 rows into AW_SHADOW_PHYS;
 *   - the display hook only copies the already-encoded rows into the OSD plane;
 *   - the input task only maps the shared region, signals the worker and records key presses.
 *
 * X-T5 placement (airdrop_window.h): screen 0x24000000 (3 MiB), shadow 0x24300000 (3 MiB),
 * window 0x24600000 (64 KiB) + start pool to 0x246e0000, in free DRAM above the firmware's
 * APP_B BSS (0x037a6000..0x04e70000, which is live-view/still working data).
 * Every task that touches them maps them itself (the mapper's TLB update is per core/task).
 *
 * 4.32 addresses (firmware/xt5-432/fm_target.h, each derived by masked instruction match from the
 * 4.31 value against the 4.32 stock ffboot):
 *   task create 0x014c5dfc (4.31 0x014c5df4, +8), sleep 0x014c6320 (+8), tick 0x014c66b0 (+8),
 *   event post 0x014c68a0 (+8), Linux wake 0x02df3800 (4.31 0x02df3750, +0xb0),
 *   shell 0x02e2dc3c (4.31 0x02e2db6c, +0xd0), bridge word 0x03a800f0 (same), task pool
 *   0x023a94c8 (same). fs_dir_* / fs_file_* are unchanged in the 4.32 ledger.
 */
#include <stdint.h>
#include <stddef.h>
#include "fm_target.h"
#include "x70mod.h"
#include "osd.h"
#include "trace.h"
#include "airdrop.h"
#include "airdrop_window.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

extern volatile uint32_t fm_xc_live;
void fm_osd_repaint(void);   /* osd.c */

/* airdrop_app.c's payload table (same layout as gb_payload in the GFX100RF host). */
struct fm_gb_payload {
    u32 magic, version;
    const char *load_end, *bss_end;
    int (*init)(const u8 *, u32, u64, u32);
    int (*step)(u32);
    void (*key_down)(int);
    void (*key_up)(int);
    unsigned (*line)(unsigned, u8 *, int);
    unsigned (*audio_avail)(void);
    unsigned (*audio)(int16_t *, unsigned);
    u8 *(*save)(u32 *);
    u32 (*save_writes)(void);
    const char *(*log)(unsigned *);
    u32 log_bytes;
    u32 lines, line_bytes, scale;
    u32 (*counters)(u32 *);
};
extern const struct fm_gb_payload airdrop_payload;

/* ---- platform ------------------------------------------------------------------------------------ */
typedef int (*map_fn)(uintptr_t, uint64_t, unsigned);
#define MAP ((map_fn)(uintptr_t)FM_MAPPER_ADDR)
/* The stock Linux shell path: SYSTEM request 0x75 (timeout, cmd, results), called under lock 0x96
 * exactly as the stock wrapper 0x57c20e8 (4.31 0x57c1f34) does. The wrapper itself sits in the
 * late-loaded stream, so call SYSTEM directly. */
#define AIR_SYSTEM ((int (*)(int, const char *, char *))(uintptr_t)FM_AIR_SYSTEM)
#define AIR_LOCK ((int (*)(u32, int))(uintptr_t)FM_AIR_LOCK)
#define AIR_UNLOCK ((int (*)(u32))(uintptr_t)FM_AIR_UNLOCK)
#define AIR_ENDPOINT (*(const volatile u64 *)(uintptr_t)FM_AIR_ENDPOINT)
#define AIR_ISGC (*(const volatile u32 *)(uintptr_t)FM_AIR_ISGC)
/* The Wi-Fi handler's resource helpers (4.32 addresses of its BL targets; PIN1 = pinmux/function,
 * PIN2 = supply/clock gate, both under the stock resource lock). */
#define PIN1 ((void (*)(u32, u32))(uintptr_t)0x01380558u)
#define PIN2 ((void (*)(u32, u32))(uintptr_t)0x01380600u)
#define AIR_LINUX_WAKE ((void (*)(void))(uintptr_t)FM_AIR_LINUX_WAKE)
#define AIR_TASK_CREATE ((int (*)(void *))(uintptr_t)FM_AIR_TASK_CREATE)
#define AIR_SLEEP ((int (*)(int))(uintptr_t)FM_AIR_SLEEP)
#define DIR_OPEN ((int (*)(const char *, int *))(uintptr_t)0x011225b0u)
#define DIR_READ ((int (*)(int, int, void *))(uintptr_t)0x01122630u)
#define DIR_CLOSE ((int (*)(int))(uintptr_t)0x01122728u)

#define AD_SCREEN ((uintptr_t)AW_FB_PHYS)
#define AD_SHADOW ((uintptr_t)AW_SHADOW_PHYS)
#define AD_WIN    ((u8 *)(uintptr_t)AW_PHYS)

/* X-T5 4.32 BLE advert block at 0x021e8cd8 (same addresses as 4.31: the stock advert start handler
 * 0x14fe324 and re-arm 0x14fe4ec read these). +0x41 length, +0x42 data (31 B); +0x2d1 (0x21e8fa9)
 * is the stack-up byte the handler requires to be 1. 0x02570439 is the last LE Set Advertise Enable
 * value written by 0x151030c. HCI 0x2008 / 0x200a wrappers: 0x15102cc(len,data) / 0x151030c(on). */
#define AD_BLE_LEN_PTR  ((volatile u8 *)(uintptr_t)0x021e8d19u)
#define AD_BLE_DATA_PTR ((volatile u8 *)(uintptr_t)0x021e8d1au)
#define AD_BLE_STACK_UP ((const volatile u8 *)(uintptr_t)0x021e8fa9u)
#define AD_BLE_ADV_ON   ((const volatile u8 *)(uintptr_t)0x02570439u)
#define BLE_HCI_ADV_DATA   ((int (*)(u32, const void *))(uintptr_t)0x015102ccu)
#define BLE_HCI_ADV_ENABLE ((int (*)(u32))(uintptr_t)0x0151030cu)

static struct airdrop_host air_host;
static volatile u32 air_go;            /* open: the worker initialises and steps */
static volatile u32 air_active;        /* menu open; closed by fm_airdrop_close() */
static volatile u32 air_state;         /* 0 idle, 1 init running, 2 ready, 3 refused */
static volatile u32 air_created;
static volatile u32 air_mapped;
static volatile u32 air_disp_mapped;   /* the display task mapped the shadow too */
static volatile u32 air_frame_ready;
static volatile u32 air_need_present;  /* a rendered frame waits for the input task to request a present */
static volatile u32 air_want_linux;    /* app called linux_start(): wake Linux after the first frame is ready */
static u32 air_wake_at, air_wake_n;    /* retry the Linux event post while the bridge is still down */
static volatile char air_boot_rc = '-';  /* diagnostics: R created, c create failed, p no id */
static volatile u32 air_map_err;         /* which map failed (1..4) */
static u16 air_len[640];                 /* worker: encoded bytes per row */
static u8 line_buf[4096];                /* worker scratch for the app's encode_line */
static char shell_buf[0x800];            /* worker scratch for the Linux shell command */
static char shell_res[0x800];            /* worker scratch for the SYSTEM reply */
static u8 air_index[32768];              /* FUJIMOD\PHOTOS.IDX, read once by the worker before init */
unsigned read_file(const char *name, void *buf, unsigned cap);   /* menu.c, A:\FUJIMOD\<name> */
void write_file(const char *name, const void *data, unsigned size);   /* menu.c, A:\FUJIMOD\<name> */

/* Diagnostics: the worker appends what the Linux bring-up does to A:\FUJIMOD\AIRDROP.TXT (worker
 * task only, never the render hook). Guarded by fm_xc_live so the emulator checks do not touch FS. */
static char air_diag[16384];
static unsigned air_diag_n;
static void diag_s(const char *t)
{
    while (*t && air_diag_n + 1 < sizeof air_diag)
        air_diag[air_diag_n++] = *t++;
    air_diag[air_diag_n] = 0;
}
static void diag_c(char c)
{
    if (air_diag_n + 1 < sizeof air_diag) {
        air_diag[air_diag_n++] = c;
        air_diag[air_diag_n] = 0;
    }
}
static void diag_hex(const char *label, u64 v, unsigned nibbles)
{
    diag_s(label);
    diag_s("=0x");
    for (int i = (int)(nibbles * 4) - 4; i >= 0; i -= 4)
        diag_c("0123456789abcdef"[(v >> i) & 15]);
}
static void diag_dec(const char *label, u32 v)
{
    char t[12];
    unsigned k = sizeof t;
    t[--k] = 0;
    do { t[--k] = (char)('0' + v % 10); v /= 10; } while (v);
    diag_s(label);
    diag_s(&t[k]);
}
static u64 diag_ep(void) { return fm_xc_live ? (u64)AIR_ENDPOINT : 0; }
static u32 diag_isgc(void) { return fm_xc_live ? (u32)AIR_ISGC : 0; }
static unsigned air_diag_saved;
static void diag_flush(void)
{
    if (!fm_xc_live || !air_diag_n || air_diag_n == air_diag_saved)
        return;
    write_file("AIRDROP.TXT", air_diag, air_diag_n);
    air_diag_saved = air_diag_n;
}

/* 100 Hz clock for the app (its timeouts and UI ticks). Use the generic counter directly:
 * xt5-mods' trace.c already reads cntvct_el0/cntfrq_el0 from every task. (The old 4.31 AirDrop
 * wrapper called 0x14c66a8/0x14c66b0 as a function, but that address is the MIDDLE of a function:
 * entering there popped a frame that was never pushed and corrupted the worker's stack/registers.) */
static u32 air_tick(void)
{
    u64 c, hz;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    if (!hz)
        hz = 9808000u;                              /* same fallback as airdrop_app.c's counter_hz() */
    return (u32)(c / (hz / 100u));
}


/* The mapper cleans the whole 4 MiB page-table arena (0xbe000..0x4be000) and runs a global TLB
 * invalidate on every call. Calling it once per 4 KiB page for ~7 MiB cost ~7 GB of cache cleaning;
 * one call per 1 MiB chunk is 7 calls (well under the 2 MiB L2-block boundary crossings), with a
 * per-page fallback only if a chunk is refused. */
static int ad_map(uintptr_t addr, unsigned size)
{
    uintptr_t base = addr & ~(uintptr_t)0xfff;
    uintptr_t end = ((addr + size) + 0xfffu) & ~(uintptr_t)0xfffu;
    for (uintptr_t p = base; p < end; ) {
        uintptr_t next = (p & ~(uintptr_t)0xfffff) + 0x100000;   /* 1 MiB, never crosses a 2 MiB block */
        if (next > end)
            next = end;
        unsigned chunk = (unsigned)(next - p);
        if (MAP(p, chunk, 7) != 0 && MAP(p, chunk, 3) != 0) {
            for (uintptr_t q = p; q < next; q += 0x1000u)
                if (MAP(q, 0x1000, 7) && MAP(q, 0x1000, 3))
                    return 0;
        }
        p = next;
    }
    return 1;
}

/* Map every block AirDrop uses and broadcast the TLB update. Must run on every task that touches
 * them: a mapping made on one task did not carry to another (new page-table entries need a TLB
 * invalidate on each core). Returns 0 or 1..4 = which block failed.
 * The BLE advert block (0x021e8000) and advertise-enable byte (0x02570439) are in the main RAM
 * that is already directly mapped for the mod (like the input event word at 0x25e3760); they are
 * NOT passed through the mapper: mapping those pages made the worker's map fail and left the
 * AirDrop screen undrawn (stuck on live view). */
static int air_map_window(void)
{
    if (!ad_map(AD_SCREEN, AW_FB_SIZE))          return 1;
    if (!ad_map(AD_SHADOW, AW_SHADOW_SIZE))      return 2;
    if (!ad_map(AW_PHYS & ~0xfffu, AW_START_SIZE)) return 3;
    if (!ad_map(FM_AIR_ENDPOINT & ~0xfffu, 0x2000)) return 4; /* endpoint + isgc pages (0x3a7e/0x3a7f) */
    __asm__ volatile("dsb ishst" ::: "memory");
    __asm__ volatile("tlbi vmalle1is" ::: "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    __asm__ volatile("isb" ::: "memory");
    return 0;
}

static void cache_sync(unsigned long from, unsigned long to)
{
    for (unsigned long p = from & ~63UL; p < to; p += 64UL)
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

/* ---- host services ------------------------------------------------------------------------------- */
static unsigned char dir_drive[32];
static int dir_open(const char *path, int *dir)
{
    int d = -1;
    if (DIR_OPEN(path, &d) || d < 0)
        return -1;
    if (d >= 0 && d < (int)sizeof dir_drive)
        dir_drive[d] = (unsigned char)((path[0] | 32) == 'b' ? 1 : 0);
    *dir = d;
    return 0;
}
static int dir_read(int dir, unsigned char entry[0x50])
{
    unsigned drive = dir >= 0 && dir < (int)sizeof dir_drive ? dir_drive[dir] : 0;
    return DIR_READ((int)drive, dir, entry);
}
static int dir_close(int dir) { return DIR_CLOSE(dir); }

static int file_open(const char *path, int *fd)
{
    int f = -1;
    if (fm_fs_open(path, 0, &f))
        return -1;
    *fd = f;
    return 0;
}
static int file_read(int fd, unsigned size, void *buffer, unsigned *done)
{
    *done = 0;
    return fm_fs_read(fd, size, buffer, done);
}
static int file_close(int fd) { return fm_fs_close(fd); }

/* Linux announced itself once rpmsg-daemon set the endpoint pointer; SYSTEM sleeps forever
 * waiting for it, so never call before then. */
static int linux_ready(void)
{
    return AIR_ENDPOINT != 0 || AIR_ISGC != 0;
}

/* One command line in camera Linux: the stock SYSTEM request (rpmsg id 0x75), as the stock shell
 * wrapper calls it. Returns 0 with the reply in out (NUL-terminated), -1 while Linux is down. */
static int shell(const char *cmd, char *out, unsigned cap)
{
    if (!fm_xc_live)
        return -1;
    static char dcmd[16];
    static int dready = -1;
    static char dres[36];
    char sig[16];
    unsigned k = 0;
    while (cmd[k] && k < 15) { sig[k] = cmd[k]; ++k; }
    sig[k] = 0;
    int ready = linux_ready();
    int same_cmd = (dready == ready);
    for (unsigned i = 0; same_cmd && i <= k; ++i)
        if (sig[i] != dcmd[i])
            same_cmd = 0;
    if (!same_cmd) {
        for (unsigned i = 0; i <= k; ++i)
            dcmd[i] = sig[i];
        dready = ready;
        diag_s("shell ");
        for (unsigned i = 0; i < 12 && cmd[i]; ++i)
            diag_c(cmd[i]);
        diag_hex(" ep", diag_ep(), 16);
        diag_hex(" isgc", diag_isgc(), 8);
        diag_s(ready ? " up\n" : " not-ready\n");
        diag_flush();
    }
    if (!ready)
        return -1;
    unsigned n = 0;
    while (cmd[n] && n < sizeof shell_buf - 1)
        shell_buf[n] = cmd[n], ++n;
    shell_buf[n] = 0;
    shell_res[0] = 0;
    AIR_LOCK(0x96u, -1);
    int r = AIR_SYSTEM(0x640, shell_buf, shell_res);
    AIR_UNLOCK(0x96u);
    char res[36];
    unsigned q = 0;
    while (q < 35 && shell_res[q]) {
        char c = shell_res[q];
        res[q] = (c == '\n') ? ' ' : ((c >= 32 && c < 127) ? c : '.');
        ++q;
    }
    res[q] = 0;
    int same_res = 1;
    for (unsigned i = 0; i <= q; ++i)
        if (res[i] != dres[i])
            same_res = 0;
    if (!same_cmd || !same_res) {
        for (unsigned i = 0; i <= q; ++i)
            dres[i] = res[i];
        diag_dec("shell r", (u32)r);
        diag_s(" out ");
        diag_s(res);
        diag_s("\n");
        diag_flush();
    }
    if (r < 0)
        return -1;
    shell_res[sizeof shell_res - 1] = 0;
    k = 0;
    while (shell_res[k] && k + 1 < cap)
        out[k] = shell_res[k], ++k;
    out[k] = 0;
    return 0;
}
static void linux_start(void)
{
    air_want_linux = 1;   /* actual wake happens after the first frame is rendered */
    diag_s("linux_start\n");
    diag_flush();
}

/* X-T5 Wi-Fi/network module power-on: the same clock/rail/pinmux sequence the stock Wi-Fi handler
 * runs (4.32 @ 0x2c83f8c): set the network state 0, route the five interface clocks/pins to
 * alternate function 3, then enable the six supplies/clock gates (1), then the handler's refresh
 * hook. 4.31/4.32 addresses were taken from the same handler's BL targets. */
static void wifi_power(void)
{
    if (!fm_xc_live)
        return;
    diag_s("wifi_power\n");
    diag_flush();
    typedef void (*pin_fn)(u32, u32);
    ((void (*)(u32))(uintptr_t)0x02df3838u)(0);
    diag_s("wp state0\n");
    diag_flush();
    PIN1(0x00040009u, 3); PIN1(0x00040000u, 3); PIN1(0x00040001u, 3); PIN1(0x00040002u, 3); PIN1(0x00040003u, 3);
    diag_s("wp pin1\n");
    diag_flush();
    PIN2(0x00040008u, 1); PIN2(0x00040009u, 1); PIN2(0x00040000u, 1); PIN2(0x00040001u, 1); PIN2(0x00040002u, 1);
    PIN2(0x00040003u, 1);
    diag_s("wp pin2\n");
    diag_flush();
    ((void (*)(void))(uintptr_t)0x05795858u)();
    diag_s("wp refresh\n");
    diag_flush();
    AIR_SLEEP(5);                                     /* ~50 ms for the rails before Linux wake */
    diag_s("wp sleep\n");
    diag_flush();
}
/* True while the stock BLE stack is up and advertising (the GFX host's Bluetooth notice check). */
static int ble_ready(void)
{
    if (!fm_xc_live)
        return 1;
    return *AD_BLE_STACK_UP == 1 && *AD_BLE_ADV_ON == 1;
}

/* Swap the RTOS BLE advert buffer to Apple's AirDrop wake advert (27 B, the bytes the GFX100RF PASS
 * run verified: `02 01 06 17 ff 4c 00 05 12 00*8 01 00*8 00`), push it with HCI LE Set Advertising
 * Data and make sure advertising is on; restore the stock Fujifilm advert when the list closes. */
static u8 ble_stock_len, ble_stock_data[31], ble_have_stock;
static volatile u8 air_ble_apple;
static u32 air_ble_at;

static void ble_apply(int apple)
{
    volatile u8 *len = AD_BLE_LEN_PTR, *data = AD_BLE_DATA_PTR;
    if (!fm_xc_live || *AD_BLE_STACK_UP != 1)
        return;
    if (!ble_have_stock) {
        ble_stock_len = *len;
        if (ble_stock_len > 31)
            ble_stock_len = 31;
        for (unsigned i = 0; i < 31; ++i)
            ble_stock_data[i] = data[i];
        ble_have_stock = 1;
    }
    if (apple) {
        /* AirDrop BLE v3 (owly SPEC BLE-2/BLE-5, the "OS 26 shape"): the flag byte 0x40, a
         * rotating 3-byte tag, byte 8 = 0x03, zero contact hashes (wakes Everyone mode). v1
         * (byte 8 = 0x01, all-zero prefix) woke the Mac; current iPhones want this shape. */
        static u32 tag_state = 0x9e3779b9u;
        tag_state = tag_state * 1664525u + 1013904223u;
        u8 ad[27] = {
            0x02, 0x01, 0x06, 0x17, 0xff, 0x4c, 0x00, 0x05, 0x12,
            0x40,
            (u8)tag_state, (u8)(tag_state >> 8), (u8)(tag_state >> 16),
            0x00, 0x00, 0x00, 0x00,
            0x03,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00};
        for (unsigned i = 0; i < sizeof ad; ++i)
            data[i] = ad[i];
        *len = (u8)sizeof ad;
        BLE_HCI_ADV_DATA(sizeof ad, (const void *)data);
        if (*AD_BLE_ADV_ON != 1)
            BLE_HCI_ADV_ENABLE(1);
    } else {
        /* Restore the stock advert buffer only; the stock re-arm timer sends it. Do not push HCI
         * from the worker on exit (an HCI call at send completion hung the BLE stack/camera). */
        for (unsigned i = 0; i < 31; ++i)
            data[i] = ble_stock_data[i];
        *len = ble_stock_len;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void ble(int apple)
{
    air_ble_apple = apple ? 1 : 0;
    air_ble_at = air_tick();
    ble_apply(apple ? 1 : 0);
}

static void host_init(void)
{
    air_host.magic = AIRDROP_HOST_MAGIC;
    air_host.version = 2;
    air_host.window = AD_WIN;
    air_host.dir_open = dir_open;
    air_host.dir_read = dir_read;
    air_host.dir_close = dir_close;
    air_host.file_open = file_open;
    air_host.file_read = file_read;
    air_host.file_close = file_close;
    air_host.flush = cache_sync;
    air_host.ble = ble;
    air_host.shell = shell;
    air_host.linux_start = linux_start;
    air_host.wifi_power = wifi_power;
    air_host.ble_ready = ble_ready;
    air_host.index = air_index;
    air_host.index_len = 0;
    air_host.precopy = 0;          /* OWL-line adsend: no AW_R_PRE pre-copy */
}

/* ---- the app's worker task -----------------------------------------------------------------------
 * X-T5 4.32 creates kernel tasks with 0x014c5dfc(&cfg): cfg { u32 id; u32 pad; char *name; u32 priority;
 * u32 stack_size; void (*entry)(void); u64 exinf; u32 field28; u32 pad2; } (offsets 0, 8, 0x10, 0x14,
 * 0x18, 0x20, 0x28). The stack pool at 0x023a94c8 (16 bytes an id: +8 stack, +0x10 state) has free ids
 * in 0xB0..0xDF: 0xE8..0x105 is the kernel's dynamic region (photo-save workers), 0xA4..0xAC is the
 * file/record pipeline, 0x62 is the X70 Quick Share channel. */
#define AIR_TASK_PRIO 10
#define AIR_TASK_STACK 0x10000u
#define AIR_TSK_POOL 0x023a94c8u
#define AIR_ID_HI 0xDF
#define AIR_ID_LO 0xB0

struct air_task_cfg {
    u32 id;
    u32 pad;
    const char *name;
    u32 priority;
    u32 stack_size;
    void (*entry)(void);
    u64 exinf;
    u32 field28;
    u32 pad2;
};
_Static_assert(offsetof(struct air_task_cfg, name) == 8, "cfg name");
_Static_assert(offsetof(struct air_task_cfg, priority) == 0x10, "cfg priority");
_Static_assert(offsetof(struct air_task_cfg, stack_size) == 0x14, "cfg stack");
_Static_assert(offsetof(struct air_task_cfg, entry) == 0x18, "cfg entry");
_Static_assert(offsetof(struct air_task_cfg, exinf) == 0x20, "cfg exinf");
_Static_assert(offsetof(struct air_task_cfg, field28) == 0x28, "cfg field28");

static int air_pick_id(void)
{
    for (int id = AIR_ID_HI; id >= AIR_ID_LO; --id) {
        const volatile u64 *e = (const volatile u64 *)(uintptr_t)(AIR_TSK_POOL + (unsigned)(id - 1) * 16u);
        if (e[1] == 0 && *(const volatile u32 *)((uintptr_t)e + 0x10) == 0)
            return id;
    }
    return -1;
}

static void air_render_all(void)
{
    const u8 *shadow = (const u8 *)(uintptr_t)AW_SHADOW_PHYS;
    for (unsigned y = 0; y < 640; ++y) {
        unsigned n = airdrop_payload.line(y, line_buf, 1);   /* force: always encode; app copies to shadow[y] */
        if (n > AW_SHADOW_LINE)                              /* LINE_BYTES is now AW_SHADOW_LINE, so normally equal */
            n = AW_SHADOW_LINE;
        air_len[y] = (u16)n;
        /* airdrop_payload.line() writes the kept copy into AW_SHADOW_PHYS + y*LINE_BYTES; line_buf
         * is the caller scratch. Nothing else to copy. */
        (void)shadow;
    }
    __asm__ volatile("dsb ish" ::: "memory");          /* publish shadow[] + air_len[] before display reads */
    air_frame_ready = 1;
}

static void air_task(void)
{
    static int diag_open;
    static u32 diag_at;
    for (;;) {
        AIR_SLEEP(2);                                  /* 20 ms = two 100 Hz ticks */
        if (!air_go) {
            diag_open = 0;
            continue;
        }
        if (!diag_open) {
            diag_open = 1;
            diag_hex("open ep", diag_ep(), 16);
            diag_hex(" isgc", diag_isgc(), 8);
            diag_s("\n");
            diag_flush();
        }
        if (!air_mapped) {
            int m = air_map_window();
            if (m) {
                air_map_err = (u32)m;
                continue;                              /* retry: the mapper may fail before boot settles */
            }
            air_map_err = 0;
            air_mapped = 1;
            diag_s("mapped\n");
            diag_flush();
        }
        if (air_state == 0) {
            air_state = 1;
            /* FS work belongs here on the worker (menu.c read_file, the proven A:\FUJIMOD path):
             * scan_photos() used to walk A:\DCIM with fs_dir_* and hung this body's fs task. In the
             * emulator (fm_xc_live == 0) the test preloads air_index + air_host.index_len. */
            unsigned ilen = fm_xc_live ? read_file("PHOTOS.IDX", air_index, sizeof air_index)
                                       : air_host.index_len;
            air_host.index_len = ilen;
            diag_dec("index", ilen);
            diag_s("\n");
            diag_flush();
            __asm__ volatile("dsb ish" ::: "memory");
            int r = airdrop_payload.init((const u8 *)&air_host, sizeof air_host, 0, air_tick());
            diag_dec("init r", (u32)r);
            diag_s("\n");
            diag_flush();
            if (r) {
                air_state = 3;                         /* refused: keep the stock/XMOD screen */
                continue;
            }
            airdrop_payload.step(air_tick());          /* init left the screen dirty: draw it once */
            air_render_all();
            air_state = 2;
            air_need_present = 1;                      /* input task calls fm_osd_repaint (safe context) */
            diag_s("frame ready\n");
            diag_flush();
            diag_at = air_tick();
            if (air_want_linux) {
                air_want_linux = 0;
                if (fm_xc_live) {
                    AIR_LINUX_WAKE();                  /* wake Linux only after the frame is ready */
                    air_wake_at = air_tick();
                    air_wake_n = 1;
                    diag_dec("wake", air_wake_n);
                    diag_hex(" ep", diag_ep(), 16);
                    diag_hex(" isgc", diag_isgc(), 8);
                    diag_s("\n");
                    diag_flush();
                }
            }
            continue;
        }
        if (air_state == 2) {
            u32 now = air_tick();
            if (now - diag_at >= 500u) {               /* status every 5 s while active */
                diag_at = now;
                diag_dec("t", now);
                diag_hex(" ep", diag_ep(), 16);
                diag_hex(" isgc", diag_isgc(), 8);
                diag_dec(" wake", air_wake_n);
                if (fm_xc_live) {
                    const volatile u32 *w32 = (const volatile u32 *)(const void *)(uintptr_t)AW_PHYS;
                    diag_hex(" beat", w32[AW_L_BEAT / 4], 8);
                    diag_dec(" cnt", w32[AW_L_COUNT / 4]);
                    diag_dec(" seq", w32[AW_L_LIST_SEQ / 4]);
                    if (w32[AW_L_COUNT / 4]) {
                        const volatile u8 *d = (const volatile u8 *)(uintptr_t)(AW_PHYS + AW_L_DEV);
                        diag_s(" dev ");
                        for (unsigned i = 0; i < 30 && d[4 + i] >= 32 && d[4 + i] < 127; ++i)
                            diag_c((char)d[4 + i]);
                    }
                }
                static unsigned diag_pl_seen;
                unsigned pl = 0;
                const char *pt = airdrop_payload.log ? airdrop_payload.log(&pl) : 0;
                if (pt && pl && pl != diag_pl_seen) {
                    diag_pl_seen = pl;
                    diag_s(" | ");
                    unsigned lim = pl < 600 ? pl : 600;
                    for (unsigned i = 0; i < lim; ++i) {
                        char c = pt[i];
                        if (!c)
                            continue;
                        diag_c(c == '\n' ? '|' : (c >= 32 && c < 127 ? c : '.'));
                    }
                }
                diag_s("\n");
                diag_flush();
            }
            static u32 diag_lx_at;
            if (fm_xc_live && linux_ready() && now - diag_lx_at >= 300u) {
                diag_lx_at = now;
                char lb[600];
                if (!shell("tail -c 200 /tmp/ad/svc.log; echo ==O==; tail -c 250 /tmp/ad/owl.log; echo ==R==; cat /tmp/ad/retry.txt", lb, sizeof lb)) {
                    diag_s("LX ");
                    for (unsigned i = 0; lb[i] && i < 500; ++i) {
                        char c = lb[i];
                        diag_c(c == '\n' ? '|' : ((c >= 32 && c < 127) ? c : '.'));
                    }
                    diag_s("\n");
                    diag_flush();
                }
            }
            if (airdrop_payload.step(air_tick())) {    /* 1 when the screen changed */
                air_render_all();
                air_need_present = 1;
            }
            /* The Linux load task may not be waiting yet when the first post lands: post again once a
             * second until the guest announces its RPMsg endpoint (capped so a missing Linux never loops). */
            if (fm_xc_live && air_wake_n && air_wake_n < 30 && !linux_ready()) {
                if (now - air_wake_at >= 100u) {       /* 1 s at the app's 100 Hz clock */
                    AIR_LINUX_WAKE();
                    air_wake_at = air_tick();
                    air_wake_n++;
                    diag_dec("wake", air_wake_n);
                    diag_hex(" ep", diag_ep(), 16);
                    diag_hex(" isgc", diag_isgc(), 8);
                    diag_s("\n");
                    diag_flush();
                }
            }
        }
    }
}

/* Create the worker once, from the display hook (a steady context; no card I/O here). */
void fm_airdrop_boot(void)
{
    static int tried;
    if (tried || !fm_xc_live)
        return;
    tried = 1;
    /* No mapping here: the boot frame path stays cheap. fm_airdrop_open() maps the regions (range
     * calls) on the input task; the worker maps them again on its own task before touching them. */
    int id = air_pick_id();
    if (id <= 0) {
        air_boot_rc = 'p';
        return;
    }
    static struct air_task_cfg cfg;
    cfg.id = (u32)id;
    cfg.pad = 0;
    cfg.name = "adui";
    cfg.priority = AIR_TASK_PRIO;
    cfg.stack_size = AIR_TASK_STACK;
    cfg.entry = air_task;
    cfg.exinf = 0;
    cfg.field28 = 0;
    cfg.pad2 = 0;
    if (AIR_TASK_CREATE(&cfg) == 0) {
        air_created = 1;
        air_boot_rc = 'R';
    } else {
        air_boot_rc = 'c';
    }
}

void fm_airdrop_open(void)
{
    if (!fm_xc_live || air_active)
        return;
    if (!air_created)                                  /* boot has not run yet: no worker */
        return;
    int m = air_map_window();                          /* input task touches the window too */
    if (m) {
        air_map_err = (u32)m;
        return;
    }
    volatile u32 *w = (volatile u32 *)(uintptr_t)AW_PHYS;
    for (unsigned i = 0; i < AW_SIZE / 4u; ++i)
        w[i] = 0;                                      /* fresh window; Linux half may hold stale RAM */
    host_init();
    air_frame_ready = 0;
    air_state = 0;
    air_mapped = 0;
    air_disp_mapped = 0;
    air_need_present = 0;
    air_want_linux = 0;
    air_wake_at = 0;
    air_wake_n = 0;
    __asm__ volatile("dsb ish" ::: "memory");
    air_go = 1;
    air_active = 1;
    fm_osd_repaint();
}

void fm_airdrop_close(void)
{
    if (!air_active)
        return;
    air_go = 0;
    air_active = 0;
    air_frame_ready = 0;
    air_state = 0;
    air_mapped = 0;
    air_disp_mapped = 0;
    air_need_present = 0;
    air_want_linux = 0;
    air_wake_at = 0;
    air_wake_n = 0;
    fm_osd_repaint();
}

/* Called from the input hook (fm_input_hook, input task): the worker only sets air_need_present;
 * GUI_FLUSH must not be called from the worker's kernel-created task (it deadlocks the GUI task). */
void fm_airdrop_present_owed(void)
{
    if (air_active && air_need_present && air_state == 2) {
        air_need_present = 0;
        fm_osd_repaint();
    }
}

int fm_airdrop_active(void) { return air_active != 0; }
int fm_airdrop_ready(void) { return air_active && air_state == 2 && air_frame_ready; }

void fm_airdrop_button(int button)
{
    if (air_active)
        airdrop_payload.key_down(button);
}

/* Display hook: copy only the worker's encoded rows into the plane. Runs on the display task.
 * Each row is already 5-byte records {A,B,G,R,len-1}, the same shape as the X-T5 OSD plane. */
void fm_airdrop_draw(const struct fm_osd *osd)
{
    if (!fm_airdrop_ready())
        return;
    if (osd->width < 960 || osd->height < 640)
        return;
    if (!air_disp_mapped) {                 /* display task: map once; the mapper's tlbi is global */
        air_disp_mapped = 1;
        air_map_window();
    }
    const u8 *shadow = (const u8 *)(uintptr_t)AW_SHADOW_PHYS;
    for (unsigned y = 0; y < 640; ++y) {
        unsigned n = air_len[y];
        if (!n)
            continue;
        if (n > osd->stride)
            n = osd->stride;
        const u8 *src = shadow + (uintptr_t)y * AW_SHADOW_LINE;
        u8 *dst = osd->lines + (uintptr_t)y * osd->stride;
        for (unsigned i = 0; i < n; ++i)
            dst[i] = src[i];
        osd->lengths[y] = (u16)n;
    }
}
