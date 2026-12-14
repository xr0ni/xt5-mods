#ifndef FM_XT5_TRACE_H
#define FM_XT5_TRACE_H
/* Hang trace: a ring of timestamped events in RAM, for freezes that leave nothing on the card.
 *
 * A freeze is a hang, not a fault: no handler runs, and the SD card is often the thing that is stuck, so
 * nothing can be written at the moment it happens. Instead every risky step logs a begin and an end event
 * here; after a freeze the ring is read live over USB (tools/trace/read_trace.py, FF80 ReadMemory, see
 * USBDEBUG below) and the last begin without its end is where the camera stopped.
 *
 * The log is the symbol fm_trace_log (address in mods.sym.txt). Its layout is part of the host decoder's
 * contract: change FM_TRACE_VERSION with it. Event names come from FM_TRACE_EVENTS below, which the
 * decoder parses from this file, so add new events at the END only.
 *
 * Card guard: fm_card_busy() is true while a still is being processed, then until a card's free space has
 * changed and settled for FM_CARD_SETTLE_MS (the file is on the card), at most FM_CARD_QUIET_SECONDS after
 * its last hooked step (the camera is still writing the RAF/JPEG then; opening card files meanwhile hung
 * the menu task, sidecar.c camera run 2). Menu-side card I/O checks it and is postponed (fm_card_defer)
 * or skipped. */
#include <stdbool.h>
#include <stdint.h>

#define FM_TRACE_EVENTS(X)                                                                          \
    X(BOOT)            /* first OSD frame after power-on: a = FM_TRACE_VERSION                   */   \
    X(STILL_IN)        /* still hook entered: a = site 'B' (effects) / 'A' (encode), b = component */ \
    X(STILL_OUT)       /* still hook leaving: a = site, b = depth after                            */ \
    X(FX)              /* still effect starting: a = FM_FX_* id                                    */ \
    X(FX_DONE)         /* still effect finished: a = FM_FX_* id                                    */ \
    X(KEY)             /* input hook: a = event code, b = phase                                    */ \
    X(XC_OPEN)         /* XMOD menu opened                                                          */ \
    X(XC_CLOSE)        /* XMOD menu closed                                                          */ \
    X(STOCK_OP)        /* stock UI operation fired: a = op (23 MENU, 30 BACK), b = code            */ \
    X(STOCK_OP_DONE)   /* stock UI operation returned                                               */ \
    X(MENU_SESSION)    /* menu lookup, new session: a = id, b = busy                               */ \
    X(MENU_CLOSE)      /* menu lookup with MENU closed after a session                             */ \
    X(FS_OPEN)         /* file open: a,b = last 8 chars of the path                                */ \
    X(FS_OPEN_DONE)    /* a = result (0 ok), b = mode                                               */ \
    X(FS_READ)         /* a = fd, b = bytes asked                                                   */ \
    X(FS_READ_DONE)    /* a = result, b = bytes read                                                */ \
    X(FS_WRITE)        /* a = fd, b = bytes                                                         */ \
    X(FS_WRITE_DONE)   /* a = result, b = bytes written                                             */ \
    X(FS_CLOSE)        /* a = fd                                                                    */ \
    X(FS_CLOSE_DONE)   /* a = result                                                                */ \
    X(FS_UNLINK)       /* a,b = last 8 chars of the path                                            */ \
    X(FS_UNLINK_DONE)  /* a = result                                                                */ \
    X(FS_MKDIR)        /* a,b = last 8 chars of the path                                            */ \
    X(FS_MKDIR_DONE)   /* a = result                                                                */ \
    X(CARD_DEFER)      /* card work postponed while busy: a = FM_CARD_* job                        */ \
    X(CARD_SKIP)       /* card work skipped while busy (diagnostics): a = FM_CARD_* job            */ \
    X(CARD_FLUSH)      /* postponed card work run: a = FM_CARD_* job                               */ \
    X(LUT_LOAD)        /* LUT table read: a = slot, b = 1 on the still task                        */ \
    X(LUT_LOAD_DONE)   /* a = slot, b = status                                                      */ \
    X(USB_DEBUG_ON)    /* FF80 memory read enabled (config byte 0xf7 set): a = old value           */ \
    X(UI_STATE)        /* stock UI state: a = pending (0x25f4f24), b = ui_mode (0x25f4f18)         */ \
    X(XC_REFUSED)      /* XMOD push left to stock: a = why (2 screen change pending, 3 camera MENU open, 4 not shooting mode), b = pending */ \
    X(FX_SKIPPED)      /* a still's effects skipped: the previous still was still encoding, a = depth */ \
    X(RECIPE_APPLY)    /* recipe applied live (camera property writes + preview refresh): a = writes */ \
    X(RECIPE_APPLY_DONE) \
    X(HANG_DUMP)       /* hang dump to the card started (hangdump.c): a = reason (1 stuck UI request, 2 BACK x5) */ \
    X(HANG_DUMP_DONE)  /* a = 0 written / nonzero failed, b = bytes */ \
    X(ALIAS_SETUP)     /* cached plane view set up (plane_alias.c): a = status (0 on), b = slot | region << 8 */ \
    X(ALIAS)           /* this shot's cached view: a = 0 on (b = slot), else why it is off */ \
    X(ALIAS_END)       /* cached lines dropped after the effects: a = KB read through the view */ \
    X(XC_PAINT)        /* first XMOD frame drawn after an open: a = OSD frames since the push */ \
    X(STOCK_MENU_UP)   /* the stock menu flag (cursor +0x1ab8) first seen set after an open */ \
    X(SAVE_TASKS)      /* stock writer tasks changed: a = bit per task not suspended (wtcache1, wtcache2, filecont1, filecont2), b = their 4 states, a byte each */ \
    X(MEDIA_A)         /* card slot 1 record changed: a = hash of its 0x68 bytes, b = state word +0x48 */ \
    X(SMP_SETUP)       /* worker pool set up (smp_pool.c): a = status (0 on), b = worker mask (bit 0 = core 1) */ \
    X(SMP)             /* a row pass on the pool: a = chunks lane 0 | lane 1 << 16, b = lane 2 | lane 3 << 16 */ \
    X(SMP_LATE)        /* workers not done within the wait limit: a = worker mask, b = pass */ \
    X(CARD_FREE)       /* a card slot's free-sector count changed: a = slot 1, b = slot 2 */ \
    X(CARD_SAVED)      /* card guard released by the save signal: a = ms since the last still step */ \
    X(REHOOK)          /* hook words put back after the section 5 reload: a = 2 installed again, 3 refused, b = OSD frame */ \
    X(LUTFILM)         /* LUT FILM row acted on (lutfilm.c): a = value, b = fm_film_status */

#define FM_TRACE_ENUM(name) FM_EV_##name,
enum fm_trace_event { FM_TRACE_EVENTS(FM_TRACE_ENUM) FM_EV_COUNT };
#undef FM_TRACE_ENUM

/* FX ids (FX / FX_DONE a), in the order fm_still_probe_resize runs them. */
enum { FM_FX_JPEG = 1, FM_FX_LUT, FM_FX_HALATION, FM_FX_LEAKS, FM_FX_GRAIN_TONE, FM_FX_GRAIN, FM_FX_TONE,
       FM_FX_MATTE, FM_FX_BORDERS, FM_FX_STAMP, FM_FX_STOCK_RESIZE, FM_FX_STOCK_ENCODE,
       FM_FX_EXIF_STOCK,           /* still_exif_build (save stage, after the encodes) */
       FM_FX_EXIF_PATCH,           /* our Exif edits: b = 1 recipe comment | 2 crop | 4 desqueeze; DONE b = result */
       FM_FX_STALL };              /* STALL.TXT test: hook B waits b ms in place of the effects (still_probe.c) */

/* Card jobs (CARD_* a). */
enum { FM_CARD_SETTINGS = 1, FM_CARD_RATIO, FM_CARD_LUT, FM_CARD_DIAG, FM_CARD_ATLAS, FM_CARD_SIDECARS,
       FM_CARD_LUT_NAMES, FM_CARD_LUTTIME };

enum { FM_TRACE_VERSION = 1, FM_TRACE_ENTRIES = 768, FM_CARD_QUIET_SECONDS = 10, FM_CARD_SETTLE_MS = 1000 };

struct fm_trace_entry {            /* 24 bytes */
    uint64_t ticks;                /* cntvct_el0 */
    uint32_t seq;                  /* 1-based; 0 = never written */
    uint16_t event;                /* enum fm_trace_event */
    uint16_t still_depth;          /* still hooks in progress when logged */
    uint32_t a, b;
};

struct fm_trace_log {
    char magic[8];                 /* "FMTRACE\0" */
    uint32_t version, entries, entry_size;
    volatile uint32_t next;        /* total events logged; the newest is entry[(next - 1) % entries] */
    uint64_t hz;                   /* tick rate the decoder should use (measured, or 10 MHz) */
    volatile uint64_t now;         /* ticks at the last heartbeat (any event or OSD frame) */
    volatile uint64_t still_last;  /* ticks at the last still hook entry/exit; 0 = no still yet */
    volatile uint64_t osd_last;    /* ticks at the last OSD frame: stops when the display stops */
    volatile uint64_t key_last;    /* ticks at the last key event: stops when input stops */
    volatile uint32_t still_depth; /* still hooks in progress */
    volatile uint32_t osd_frames, keys, stills;
    volatile uint32_t deferred;    /* bit per FM_CARD_* job waiting for the card to go quiet */
    volatile uint32_t skipped, flushed;
    volatile uint32_t usb_debug;   /* 1 when FUJIMOD\USBDEBUG.TXT asked for FF80 reads, 2 once set */
    struct fm_trace_entry entry[FM_TRACE_ENTRIES];
};

extern struct fm_trace_log fm_trace_log;

void fm_trace(unsigned event, uint32_t a, uint32_t b);
void fm_trace_still_enter(char site, uint32_t component);
void fm_trace_still_leave(char site);
void fm_trace_still_mark(void);           /* a later save stage ran (Exif): restarts the card quiet window */
void fm_trace_osd_frame(bool shooting);   /* osd.c, every converted frame */
void fm_save_watch(void);                 /* stock writer tasks + card slot 1, logged on change (measurement) */

bool fm_card_busy(void);
bool fm_card_busy_at(uint64_t now);       /* fm_card_busy at a given cntvct time (emulator checks) */
/* For the saving spinner (credits.c): false when the card is quiet, else true with *phase counting
 * `per_second` steps a second (free-running, the caller takes it modulo its frame count). */
bool fm_card_busy_phase(unsigned per_second, unsigned *phase);
void fm_card_defer(unsigned job);         /* remember a job (FM_CARD_*) to run once the card is quiet */
bool fm_card_skip(unsigned job);          /* true (and logged) when busy: the caller skips its card work */
void fm_card_flush(void);                 /* run postponed jobs if quiet; menu/input task only */

/* Traced wrappers of the stock file wrappers (api.h); same arguments and results. */
int fm_fs_open(const char *path, int mode, int *fd);
int fm_fs_read(int fd, unsigned size, void *buffer, unsigned *done);
int fm_fs_write(int fd, unsigned size, const void *buffer, unsigned *done);
int fm_fs_close(int fd);
int fm_fs_unlink(const char *path);
int fm_fs_mkdir(const char *path);

/* Hang dump (hangdump.c): writes FUJIMOD\HANG.BIN when the camera looks frozen; called on every key press. */
extern volatile bool fm_trace_fs_mute;
void fm_hang_key(unsigned code, unsigned phase);
uint32_t fm_hang_build(void *buf, uint32_t cap, uint32_t reason);   /* the dump into memory (emulator) */
#endif
