from PIL import Image, ImageFont, ImageDraw
import os
_ROOT = os.environ.get("XCAPE_ROOT") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
FDIR = os.path.join(_ROOT, "research", "xt5-431", "design", "fonts")
OUT = os.path.join(_ROOT, "mod", "xt5-setup-category")
CHARS="ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ./:-+%'(),&"
# (font file, C-name prefix, [sizes])
# XMOD menu (xcape.c): three sizes, which also pick the camera-font sizes (text.c cf_map). Michroma itself
# is only drawn before the camera font is captured (and in the emulator).
JOBS=[("Michroma-Regular.ttf","mich",[10,17,19])]

SS=4          # supersample: render at size*SS then area-downscale, so thin Michroma strokes survive the 1-bit cut
THRESH=96     # coverage cut (0..255); lower keeps more of each stroke -- fixes chipped U/Y/etc at small sizes
def render(path,size):
    f=ImageFont.truetype(path,size*SS)
    asc,desc=f.getmetrics(); h=round((asc+desc)/SS)
    rows=[]; ws=[]
    for ch in CHARS:
        adv=round(f.getlength(ch)/SS)
        if adv<1: adv=1
        if adv>63: adv=63
        img=Image.new("L",((adv+2)*SS,asc+desc),0); d=ImageDraw.Draw(img)
        d.text((0,0),ch,fill=255,font=f)
        img=img.resize((adv+2,h),Image.LANCZOS)
        px=img.load()
        for y in range(h):
            bits=0
            for x in range(adv):
                if px[x,y]>THRESH: bits|=(1<<x)
            rows.append(bits)
        ws.append(adv)
    return h,rows,ws

cc=['#include "ui_font.h"','',f'const char ui_font_order[] = "{CHARS}";','']
hh=['#ifndef FM_UI_FONT_H','#define FM_UI_FONT_H','#include <stdint.h>',
    'struct fm_font { const uint64_t *rows; const uint8_t *w; unsigned h; };',
    'extern const char ui_font_order[];']
fonts=[]
for path,pre,sizes in JOBS:
    for s in sizes:
        h,rows,ws=render(os.path.join(FDIR,path),s)
        nm=f"{pre}{s}"
        cc.append(f"static const uint64_t {nm}_rows[] = {{"+",".join("0x%xULL"%r for r in rows)+"};")
        cc.append(f"static const uint8_t {nm}_w[] = {{"+",".join(str(w) for w in ws)+"};")
        cc.append(f"const struct fm_font fm_font_{nm} = {{ {nm}_rows, {nm}_w, {h} }};")
        cc.append("")
        hh.append(f"extern const struct fm_font fm_font_{nm};")
        fonts.append((nm,h,len(ws)))
hh.append("#endif")
open(os.path.join(OUT,"ui_font.generated.c"),"w").write("\n".join(cc))
open(os.path.join(OUT,"ui_font.h"),"w").write("\n".join(hh))
print("generated fonts:", ", ".join(f"{n}(h{h})" for n,h,_ in fonts))
print("glyphs/font:", fonts[0][2], "charset len", len(CHARS))
print("ui_font.generated.c bytes:", os.path.getsize(os.path.join(OUT,"ui_font.generated.c")))
