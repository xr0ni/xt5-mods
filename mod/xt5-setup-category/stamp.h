/* Vendored unchanged from FujiMod decomp/mods/date-stamp (x70view), built with the mod flags. */
#ifndef X70_DATE_STAMP_RENDER_H
#define X70_DATE_STAMP_RENDER_H
/* Date stamp renderer: seven-segment digits drawn procedurally into a packed
 * Y0 Y1 Cb Cr plane (two pixels per 32-bit word, little endian, full-range
 * chroma). No tables beyond ten segment masks; no allocation; no firmware
 * symbols, so the host tests compile this file as is. */

enum stamp_style { STAMP_ORANGE_LED, STAMP_WHITE, STAMP_YELLOW, STAMP_STYLES };
enum stamp_format { STAMP_YMD, STAMP_DMY, STAMP_MDY, STAMP_TIME, STAMP_FORMATS };
enum stamp_corner { STAMP_RIGHT, STAMP_LEFT, STAMP_CORNERS };

/* The camera clock: years since 2000. */
struct stamp_clock { unsigned char year, month, day, hour, minute; };

#define STAMP_TEXT_MAX 12

/* Text for a format, e.g. "'25 11 06" or "21:07": returns its length (0 for
 * an invalid clock or format). The apostrophe marks the year. */
unsigned int stamp_text(char *out, unsigned int format, const struct stamp_clock *clock);

struct stamp_target {
    volatile unsigned char *base;    /* first pixel of the rectangle */
    unsigned int pitch, width, height;
    /* Pixels along the left, right and bottom edges a film border owns: the stamp keeps its size (from
     * height) and sits its margin inside them, so it never covers a rebate, its print or a sprocket hole. */
    unsigned int inset_left, inset_right, inset_bottom;
};

struct stamp_box { unsigned int x, y, width, height; };    /* pixels touched, halo included */

/* Draws text (digits, space, apostrophe, colon) in the corner, sized by the
 * target's height: digits are 3 % of it. 0 on success and *box set; -22 for
 * a target that is misaligned, too small or text it cannot draw. */
int stamp_draw(const struct stamp_target *target, const char *text, unsigned int style,
               unsigned int corner, struct stamp_box *box);

/* Maps an ink color, a packed Y Y Cb Cr word, to the word drawn. */
typedef unsigned int (*stamp_ink_map)(unsigned int word);

/* stamp_draw with the style's core and halo colors passed through `map`
 * (null: unchanged). On a color-negative plane DATE STAMP passes the
 * negative's own transform, so the imprint is exposed onto the film like
 * the picture and inverts back to the style's colors. */
int stamp_draw_mapped(const struct stamp_target *target, const char *text, unsigned int style,
                      unsigned int corner, stamp_ink_map map, struct stamp_box *box);

#endif
