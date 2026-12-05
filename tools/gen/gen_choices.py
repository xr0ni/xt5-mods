import os, re
# Repo root: override with $XCAPE_ROOT, else derived from this script's location (tools/gen/ -> repo root).
ROOT = os.environ.get("XCAPE_ROOT") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
TSV=ROOT+"/research/xt5-431/atlas/choices.tsv"
OUT=ROOT+"/mod/xt5-setup-category/ui_choices.generated.c"

# Structural prefixes to strip (longest first), leaving the meaningful token.
PREF=("X_REC_D_MENU_SP_","X_REC_D_MENU_","X_REC_","REC_WB_","REC_D_MENU_","REC_",
      "MSG_VALS_","MSG_VALM_","MSG_ITEM_","MSG_TITLE_","VALS_","VALM_",
      "IMGDSP_","IMAGESIZE_","MODE_","SYS_","MENUCOM_","UI_","WB_","FS_","DRNG_")
SUFF=("_MSG_W","_MSG","_VAL")
# Fuji internal token -> friendly (romaji & abbreviations). Headline settings only; rest pass through readable.
ALIAS={
 "AUTOW":"AUTO WHITE","AUTOA":"AUTO AMBNT","AUTO":"AUTO",
 "K":"KELVIN","FINE":"DAYLIGHT","SHADE":"SHADE","WATER":"UNDERWATER",
 "KEIKOU1":"FLUOR 1","KEIKOU2":"FLUOR 2","KEIKOU3":"FLUOR 3","DENKYU":"INCAND",
 "CUSTOM1":"CUSTOM 1","CUSTOM2":"CUSTOM 2","CUSTOM3":"CUSTOM 3",
 "CONT":"CONTINUOUS","OFF":"OFF","ON":"ON","AUTO_":"AUTO",
 "PROVIA":"PROVIA","VELVIA":"VELVIA","ASTIA":"ASTIA","CLASSIC_CHROME":"CLASSIC CHR",
 "ACROS":"ACROS","ETERNA":"ETERNA","NOSTALGIC_NEG":"NOSTALGIC",
}
ASPECT={"32":"3:2","169":"16:9","11":"1:1","43":"4:3","54":"5:4","76":"7:6","78":"7:6","2416":"65:24"}
def pretty(lbl, key):
    raw=lbl
    if lbl in ("<runtime-action>","<none>","") or lbl.startswith("id0x"):
        return str(key)                      # no static text -> show the value number (matches raw fallback)
    changed=True
    while changed:                            # strip nested prefixes (X_REC_D_MENU_SP_WB_K -> WB_K -> K)
        changed=False
        for p in PREF:
            if lbl.startswith(p) and len(lbl)>len(p): lbl=lbl[len(p):]; changed=True; break
    for s in SUFF:
        if lbl.endswith(s): lbl=lbl[:-len(s)]
    if lbl in ALIAS: return ALIAS[lbl]
    m=re.match(r'^([LMS])(\d+)$', lbl)        # image-size: L32 -> "L 3:2"
    if m and m.group(2) in ASPECT: return m.group(1)+" "+ASPECT[m.group(2)]
    lbl=lbl.replace("_"," ").strip()
    return (lbl[:14] if lbl else str(key))
def cstr(s): return '"'+s.replace('"',"'")+'"'

# RE'd correct display names (research/.../choices-display.tsv) override the heuristic; " *" = inferred.
DISP=ROOT+"/research/xt5-431/atlas/choices-display.tsv"
disp={}
if os.path.exists(DISP):
    for ln in open(DISP, encoding="utf-8", errors="replace"):
        p=ln.rstrip("\n").split("\t")
        if len(p)>=3 and p[0].lstrip("-").isdigit() and p[1].lstrip("-").isdigit():
            disp[(int(p[0])&0xffff, int(p[1])&0xffff)] = p[2].rstrip().rstrip("*").rstrip()
rows=[]
if os.path.exists(TSV):
    for ln in open(TSV, encoding="utf-8", errors="replace"):
        p=ln.rstrip("\n").split("\t")
        if len(p)>=3 and p[0].lstrip("-").isdigit() and p[1].lstrip("-").isdigit():
            s=int(p[0]) & 0xffff; key=int(p[1]) & 0xffff
            rows.append((s, key, disp.get((s,key)) or pretty(p[2], key)))
rows.sort(key=lambda r:(r[0], r[1]))
out=['#include "ui_choices.h"','']
out.append("const struct xc_choice xc_choices[] = {")
for (s,k,lbl) in rows:
    out.append("  { %d, %d, %s },"%(s,k,cstr(lbl)))
out.append("};")
out.append("const unsigned xc_choices_n = %d;"%len(rows))
open(OUT,"w",encoding="utf-8").write("\n".join(out)+"\n")
print("ui_choices.generated.c:", len(rows), "choices for", len(set(r[0] for r in rows)), "settings")
