#ifndef AIRDROP_WINDOW_H
#define AIRDROP_WINDOW_H
/* The window the AirDrop menu (RTOS) and its Linux service share: 64 KiB of RAM, which the RTOS
 * reaches at AW_PHYS and Linux through /dev/mem. Linux writes 0x000..0x7ff, the RTOS 0x800..0xfff,
 * each side reads the other's; photo chunks sit at 0x1000. All words little-endian u32. The Linux
 * side (adsend -B, win.rs) mirrors these offsets.
 *
 * X-T5 4.32 placement: the old 0x03800000..0x03f00000 range is firmware APP_B BSS (0x037a6000..
 * 0x04e70000, partition 5 BSS), which the camera uses while running (still JPEG source at
 * 0x038ab288, request at 0x03d985c0, LUT buffers 0x04ba5e08, ...): overwriting it froze live view
 * after leaving AirDrop. The buffers live in the free DRAM at 0x24000000..0x24700000 instead
 * (inside 0x20000000..0x25c44000, the range the card loader wrote harmlessly on a real X-T5;
 * below the movie display buffers at 0x2c638000):
 *   screen 0x24000000 (3 MiB), shadow 0x24300000 (3 MiB), window 0x24600000 (64 KiB).
 * The Linux binaries must be patched to AW_PHYS: 0x24600000. */
enum {
    AW_PHYS = 0x24600000u, AW_SIZE = 0x10000,
    AW_FB_PHYS = 0x24000000u, AW_FB_SIZE = 0x300000,
    AW_SHADOW_PHYS = 0x24300000u, AW_SHADOW_SIZE = 0x300000,
    AW_SHADOW_LINE = 3840,   /* bytes per encoded row = the 960-px OSD plane stride (align16(960)*4);
                                640 rows = 2.34 MiB <= AW_SHADOW_SIZE. 4096 made long lines overflow the
                                plane stride and its records wrapped into the lines below (matrix glitch) */
    /* At the start only, before up.sh's watcher writes its blob at AW_PHYS + 0x10000: the files go
       to Linux through the whole free pool after the window, AW_PHYS + 0x1000 .. AW_PHYS + 0xe0000,
       so 892 KiB a shell call instead of 60 KiB. */
    AW_START_SIZE = 0xe0000, AW_START_CHUNK = AW_START_SIZE - 0x1000,
    /* Linux */
    AW_L_MAGIC = 0x000, AW_L_BEAT = 0x004, AW_L_COUNT = 0x008, AW_L_LIST_SEQ = 0x00c,
    AW_L_STATE = 0x010, AW_L_DONE = 0x014, AW_L_BYTES = 0x018, AW_L_ACK = 0x01c,
    AW_L_MSG = 0x020, AW_MSG = 64,
    AW_L_UP = 0x060, /* upload body bytes written to the receiver (adsend, 2026-12-11) */
    AW_L_DEV = 0x100, AW_DEV = 64, AW_MAX_DEV = 12, /* {u32 id; char name[44]; char model[16]} */
    /* RTOS */
    AW_R_MAGIC = 0x800, AW_R_SCAN = 0x804, AW_R_SEND = 0x808, AW_R_DEVICE = 0x80c,
    AW_R_TOTAL = 0x810, AW_R_CHUNK = 0x814, AW_R_OFF = 0x818, AW_R_LEN = 0x81c,
    AW_R_NAME = 0x820, AW_NAME = 32,
    AW_R_STOP = 0x840, /* the send number BACK stopped: Linux drops that upload */
    /* Several photos in one send (2026-12-13): AW_R_COUNT entries {u32 size; char name[16]} at
       AW_R_LIST, their bytes one after another in the chunk stream (AW_R_TOTAL is the sum). 0 =
       one photo, named at AW_R_NAME. Linux streams them as one AirDrop archive. */
    AW_R_COUNT = 0x844, AW_R_LIST = 0x880, AW_ENT = 20, AW_ENT_NAME = 16, AW_MAX_SEND = 64,
    /* Linux: 1 while its queue is full or no send runs, so the menu does not spin for an ack. */
    AW_L_FULL = 0x064,
    /* Pre-copy (2026-12-18): when the receiver list opens, the app writes the send's list words, then a
       new nonzero AW_R_PRE; Linux copies the photos while discovery runs (AW_L_PRE = the pre-copy it
       took, AW_L_PRE_ST its state) and a send whose list is the same takes that copy, so NekoDrop finds
       complete files when it asks. Closing the list (AW_R_SCAN 0) drops it. */
    AW_R_PRE = 0x848, AW_L_PRE = 0x06c, AW_L_PRE_ST = 0x07c,
    AW_DATA = 0x1000, AW_CHUNK_MAX = AW_SIZE - AW_DATA,
};
#define AW_LX 0x584c4441u /* "ADLX" */
#define AW_RT 0x54524441u /* "ADRT" */
enum { AW_PRE_COPYING = 1, AW_PRE_COMPLETE, AW_PRE_REFUSED, AW_PRE_FAILED };
enum { AW_IDLE, AW_SCANNING, AW_LOADING, AW_ASKING, AW_UPLOADING, AW_DONE, AW_FAILED, AW_DECLINED };

/* What the resident side hands the app (as the Game Boy's cartridge pointer). Paths are the
 * firmware's drive-letter paths ("A:\DCIM"). dir_read fills a raw entry: ASCII name at +0 (at
 * most 0x30 characters), u64 size at +0x30, attribute byte at +0x40 (0x10 directory); it answers
 * 0 for an entry, nonzero at the end. */
struct airdrop_host {
    unsigned int magic, version;
    unsigned char *window;
    int (*dir_open)(const char *path, int *dir);
    int (*dir_read)(int dir, unsigned char entry[0x50]);
    int (*dir_close)(int dir);
    int (*file_open)(const char *path, int *fd);
    int (*file_read)(int fd, unsigned size, void *buffer, unsigned *done);
    int (*file_close)(int fd);
    void (*flush)(unsigned long from, unsigned long to); /* clean and invalidate */
    void (*ble)(int apple);                              /* 1: AirDrop advert, 0: stock */
    /* Version 2: bringing camera Linux up. shell runs one command line (at most 0x7ff bytes) in
     * Linux and copies at most cap bytes of its output; 0 when it ran. linux_start sets Linux
     * going (it takes about 20 s), wifi_power powers the Wi-Fi chip. Null on the Mac. */
    int (*shell)(const char *cmd, char *out, unsigned cap);
    void (*linux_start)(void);
    void (*wifi_power)(void);
    /* 1 while the body's BLE stack is up (Bluetooth on); the advert only goes out then. */
    int (*ble_ready)(void);
    /* X-T5: FUJIMOD\PHOTOS.IDX read once by the worker (lines FOLDER<TAB>NAME<TAB>SIZE). fs_dir_*
     * enumeration hangs this body's filesystem task, so the photo list comes from this index
     * (as recipe_cat.c does with RECIPES.IDX). */
    const unsigned char *index;
    unsigned int index_len;
    /* 1 when the Linux service handles the AW_R_PRE pre-copy (the NekoDrop whole-port adsend);
     * 0 for the OWL-line adsend, which ignores it and keeps L_FULL = 1 while scanning. */
    unsigned int precopy;
};
#define AIRDROP_HOST_MAGIC 0x53484441u /* "ADHS" */
#endif
