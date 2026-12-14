/* OPEN GATE (mod/xt5-setup-category/og_words.c) on X-T5 firmware 4.32 (4.31's words; the ones that moved are at their 4.32 addresses, every
 * stock value checked against the 4.32 image): the words it patches with their stock and
 * patched values, the stock words the live-view hook depends on, and the hook's addresses. Included by og_words.c
 * after struct og_word and MOVZ_W. */
#ifndef FM_OG_TARGET_H
#define FM_OG_TARGET_H

static const struct og_word og4k[] = {
    /* readout 20 full / window / active heights (+648) */
    {0x03381f70u, 0x0e1e1e60u, 0x10a61e60u},   /* full    3614 -> 4262 */
    {0x03381f78u, 0x0e1c1890u, 0x10a41890u},   /* window1 3612 -> 4260 */
    {0x03381f80u, 0x0e1c1878u, 0x10a41878u},   /* window2 3612 -> 4260 */
    {0x03381f88u, 0x0ddc1e48u, 0x10641e48u},   /* window3 3548 -> 4196 */
    {0x03381f90u, 0x0db81860u, 0x10401860u},   /* active  3512 -> 4160 */
    /* sensor template 8 registers 0x08..0x0b: vertical start 1690 -> 1042, row count 3560 -> 4208 */
    {0x037958f4u, 0x0000009au, 0x00000012u},
    {0x037958fcu, 0x00000006u, 0x00000004u},
    {0x03795904u, 0x000000e8u, 0x00000070u},
    {0x0379590cu, 0x0000000du, 0x00000010u},
    /* movie output width [class 9][col 2] (4K HQ 16:9): 3840 -> 3264, i.e. 3:2 at 2160 tall */
    {0x01acef50u, 0x00000f00u, 0x00000cc0u},
    /* CCDRW 6.2K descriptor movz heights, +648 each */
    {0x02c38904u, MOVZ_W(1, 3510), MOVZ_W(1, 4158)},
    {0x02c38924u, MOVZ_W(0, 3512), MOVZ_W(0, 4160)},
    {0x02c38950u, MOVZ_W(3, 3548), MOVZ_W(3, 4196)},
    {0x02c38978u, MOVZ_W(6, 3612), MOVZ_W(6, 4260)},
    {0x02c389b8u, MOVZ_W(0, 3614), MOVZ_W(0, 4262)},
    {0x02c38d70u, MOVZ_W(0, 3510), MOVZ_W(0, 4158)},
    {0x02c38f1cu, MOVZ_W(0, 3548), MOVZ_W(0, 4196)},
    {0x02c3909cu, MOVZ_W(0, 3510), MOVZ_W(0, 4158)},
    {0x02c390ccu, MOVZ_W(0, 3629), MOVZ_W(0, 4277)},
    {0x02c39384u, MOVZ_W(0, 3510), MOVZ_W(0, 4158)},
    /* MOVDC lens-distortion check: bl -> mov w0,#0 so a non-16:9 frame passes */
    {0x02e83514u, 0x9797ffc2u, MOVZ_W(0, 0)},   /* bl 0x0148341c: 4.31's callee, +8 */
    /* readout-20 capture height */
    {0x03381ae8u, 0x00000e1eu, 0x000010a6u},
    /* frame timing, mode 0x3f, both tables: TG active lines / V blanking / readout time */
    {0x036da7a8u, 0x00000fd0u, 0x000011d0u},
    {0x036da7b0u, 0x0000040cu, 0x00000184u},
    {0x036da7b4u, 0x0000659au, 0x00007788u},
    {0x036db428u, 0x00000fd0u, 0x000011d0u},
    {0x036db430u, 0x0000040cu, 0x00000184u},
    {0x036db434u, 0x0000659au, 0x00007788u},
    /* live-view: readout-20 aspect (16,9) -> (3,2) and the 16:9 override's bounds */
    {0x03381f94u, 0x00090010u, 0x00020003u},
    {0x02ec087cu, 0x51003400u, 0x51003800u},   /* sub w0, w0, #0xd -> #0xe */
    /* The 16:9 override. Stock is `cmp w0, #3` + `b.hi`, so after our `sub #0xe` the forced set is
     * 0xe..0x10 -- which includes 0xf (6.2K), so 6.2K live view was letterboxed by this code no matter
     * what the rect hook answered. `tst w0, #0xfffffffd` + `b.ne` forces only (w0 - 0xe) == 0 or 2, i.e.
     * codes 0xe (4K) and 0x10, freeing 0xd (4K HQ) and 0xf (6.2K). x70view dca8c2f3 (open_gate_6k_lv),
     * on yannickpulver's 4K HQ pattern. */
    {0x02ec0880u, 0x71000c1fu, 0x721e781fu},   /* cmp w0,#3 -> tst w0, #0xfffffffd */
    {0x02ec0884u, 0x540000a8u, 0x540000a1u},   /* b.hi -> b.ne */
    /* ISP mode-13 half-resolution geometry: fixes the ~40-50 px REC downward shift and the top bar */
    {0x0378d90cu, 0x03e8072du, 0x03e80871u},   /* 2*center_y-1: 1837 -> 2161 */
    {0x0378d910u, 0x06db0c30u, 0x08200c30u},   /* (w,h): (3120,1755) -> (3120,2080) */
    /* 4K HQ standby readout rows, pairs 235 (24p) and 236 (23.98p) */
    {0x03393958u, 0x000000ddu, 0x000000d5u},
    {0x0339395cu, 0x000000ddu, 0x000000d5u},
    {0x03393960u, 0x000000deu, 0x000000d6u},
    {0x03393964u, 0x000000deu, 0x000000d6u},
    /* 4K HQ standby readout rows, pairs 233 (25p) and 234 (29.97p): the other half of the frame rates.
     * Without these, open gate's live view only expands at 24p and 23.98p -- 25p and 29.97p stayed on
     * readout 22 (16:9). Same pattern as 24p/23.98p: standby row = record row + 8, same fps code, same
     * sensor mode 0x3f. Rows 211/212 resolve to readout 20, like 213/214. x70view open_gate_lv_25_30,
     * which his README lists as untested; the row arithmetic is verified in this image. */
    {0x03393948u, 0x000000dbu, 0x000000d3u},   /* pair 233 slot 0: 219 -> 211 */
    {0x0339394cu, 0x000000dbu, 0x000000d3u},   /* pair 233 slot 1 */
    {0x03393950u, 0x000000dcu, 0x000000d4u},   /* pair 234 slot 0: 220 -> 212 */
    {0x03393954u, 0x000000dcu, 0x000000d4u},   /* pair 234 slot 1 */
    /* 6.2K standby readout rows, pairs 157-160 (29.97 / 25 / 24 / 23.98p), both slots: rows 219-222
     * (readout 22, 16:9) -> the 6.2K record rows 207-210 (readout 20, the enlarged 3:2 window; same fps
     * codes 8 / 6 / 5 / 5). This is the pair set the 4K HQ words above do not cover, and the reason 6.2K
     * standby stayed 16:9: the live-view buffer is sized from the ACTIVE ROW's readout aspect, so a
     * standby row on readout 22 can only be 16:9. Pairs 150-156 already name 207-210, and ISP entry 13
     * already serves them, so nothing else has to move. */
    {0x033936e8u, 0x000000dbu, 0x000000cfu},   /* pair 157 slot 0: 219 -> 207 */
    {0x033936ecu, 0x000000dbu, 0x000000cfu},   /* pair 157 slot 1 */
    {0x033936f0u, 0x000000dcu, 0x000000d0u},   /* pair 158 slot 0: 220 -> 208 */
    {0x033936f4u, 0x000000dcu, 0x000000d0u},   /* pair 158 slot 1 */
    {0x033936f8u, 0x000000ddu, 0x000000d1u},   /* pair 159 slot 0: 221 -> 209 */
    {0x033936fcu, 0x000000ddu, 0x000000d1u},   /* pair 159 slot 1 */
    {0x03393700u, 0x000000deu, 0x000000d2u},   /* pair 160 slot 0: 222 -> 210 */
    {0x03393704u, 0x000000deu, 0x000000d2u},   /* pair 160 slot 1 */
    /* ---- OPEN GATE 6K: the last word, written only while that option is on (fm_og6k_on) ----
     * The 6.2K movie size cell is the CONTAINER, and the 37 words above make the CAPTURE taller (6.2K's
     * drive rows 207-210 already use readout 20). Its height stays 3510, so stock 6.2K is a 6240x3510
     * container holding the taller capture -- 16:9 with the extra rows cropped. This is
     * qword_1ACF188 + 10*32 + 2*4 = [class 10][col 2], the height of the 6.2K row, 3510 -> 4160, so the
     * container is 6240x4160: 3:2 natively, no canvas shrink needed. It lives in the same PT_LOAD segment
     * as the 4K width word (0x1ACEF50), which is not the segment the firmware reloads, so it needs no
     * re-apply of its own. */
    {0x01acf2d0u, 0x00000db6u, 0x00001040u},   /* 6.2K container height 3510 -> 4160 */
};

/* Stock words the live-view path depends on. If any differs from 4.31, refuse to override. */
static const struct og_word og_lv_stock[] = {
    {0x015778a8u, 0xaa0003e3u, 0xaa0003e3u},  /* mov x3, x0 */
    {0x02ebdc68u, 0x90002622u, 0x90002622u},  /* adrp x2, #0x3381000 */
    {0x02ec0874u, 0x7100241fu, 0x7100241fu},  /* cmp w0, #9 */
};

#define OG_RECT_SITE  0x0153467cu
#define OG_RECT_STOCK 0x94010c8bu             /* bl 0x015778a8 */
#define OG_RECT_ORIG  0x015778a8u
#define OG_MOVIE_FLAG 0x04ab717cu             /* 1 while in MOVIE */
#define OG_MOVIE_PROF 0x04ab70a0u             /* 0x0d = 4K HQ */
#define OG_LV_ROW     0x04ba0f78u             /* live-view row index; <= 282 is the 4K HQ band */
#define OG_ROW_FN     0x02ebdc68u            /* row -> readout; the old asm hardcoded this address, and the
                                              * #define said 0x02ebdad (a nibble short), so the C port has
                                              * to spell it out */
#define OG_ASPECT_FN  0x02ec0874u

#endif
