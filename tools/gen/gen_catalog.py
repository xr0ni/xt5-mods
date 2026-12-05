import re
import os
# Repo root: override with $XCAPE_ROOT, else derived from this script's location (tools/gen/ -> repo root).
ROOT = os.environ.get("XCAPE_ROOT") or os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
dec=open(ROOT+"/research/xt5-431/atlas/atlas-decoded.txt",encoding="utf-8",errors="replace").read().splitlines()

# ---- parse the atlas: build setting-id -> (type, choices) from the real menu tree ----
TYPE={"TOGGLE":0,"SUBMENU":2,"ACTION":3,"BANK-EDITOR":4}
def parse_type(t):
    m=re.match(r"LIST\[(\d+)\]",t)
    if m: return 1,int(m.group(1))
    return TYPE.get(t,1),0
by_id={}        # setting id -> (rtype, choices)
seen_ids=set()
for ln in dec:
    s=ln.rstrip()
    if not s or s.startswith("="): continue
    p=s.split()
    if p[0]=="S":
        setting=int(p[2][3:]) if len(p)>2 and p[2].startswith("set") else 0
        rt,ch=parse_type(p[3]) if len(p)>3 else (1,0)
        seen_ids.add(setting)
        if setting and setting not in by_id:
            by_id[setting]=(rt,ch)

# ---- PRUNE: internal / debug / placeholder settings that are NOT real X-T5 user-menu items.
# The curated CATALOG below is an allow-list, so anything not named here is pruned. These are the
# main categories deliberately dropped (documented for the hand-off):
PRUNE_NOTES = [
    "<tmpl0>/set10            - MyMenu template placeholder rows (hundreds)",
    "<nav>/set0               - navigation stub rows",
    "FUNCTIONALLOCK_*         - ~50 per-control lock toggles (internal of one 'LOCK' item)",
    "DSPCUS_* / OSDLARGECUS_* - ~60 display-indicator toggles (internal of DISP CUSTOM)",
    "CEDIT_* / AUTHOR / COPYRIGHTOWNER - text-entry bank editors",
    "MYMENU_* / MNTADPT_LENSn - MyMenu register/order/delete, per-lens adaptor slots",
    "MSG_VALM_* / MSG_OHTER_* - Fn-button / command-dial assignment leaf pages",
    "SETEDIT_* / FRAMEIO_* / PCBACKUP_* - connection setup detail + Frame.io sub-tree",
    "HSMOV_ONHDMI / 4CHPLAYSOURCE / WGPS_GPSINFO / SSTUNING / PWRZM_* - niche sub-fields",
    "AFROTATE/AFPOINT/FOCUSPART/BOKECIRCLE/AUTOUPSET2 - unidentified internal toggles",
]

# ---- CATALOG: real X-T5 (fw 4.31) menu labels, grouped to match the camera's own organisation.
# Each row is (setting_id, "LABEL<=16"). type+choices come from the atlas by id. Multi-field stock
# items (TONE, GRAIN, DATE/TIME, MF ASSIST, bracketing...) are collapsed to the one row the user sees.
CATALOG={
 "REC":[
   ("MOVIE MODE",   [(1558,"MOVIE MODE"),(1570,"FRAME RATE"),(1560,"HIGH SPEED REC")]),
   ("REC SETTING",  [(2184,"FILE FORMAT"),(2188,"BIT RATE"),(3547,"REC FRAME IND.")]),
 ],
 "EXPOSE":[
   ("BRACKETING",   [(2062,"BKT SELECT"),(1914,"AE BKT",1915),(2235,"ISO BKT"),   # AE BKT = dual slider (frames 1914 + step 1915)
                     (2237,"WB BKT"),(1920,"FOCUS BKT"),(2247,"HDR")]),
   ("DRIVE / ISO",  [(1930,"SPORTS FINDER"),(1931,"PRE-SHOT ES"),(1551,"METERING"),
                     (1940,"ISO AUTO"),(31,"CROP / ZOOM"),(1935,"MULTI EXPOSURE"),(2252,"PIXEL SHIFT")]),
   ("INTERVAL",     [(1513,"INTERVAL TIMER"),(1510,"INTERVAL SMOOTH"),(2166,"HF FLICKER")]),
 ],
 "LOOK":[
   ("IMAGE QUALITY",[(1663,"IMAGE SIZE"),(1669,"IMAGE QUALITY"),(2170,"RAW COMPRESS"),
                     (2172,"JPEG / HEIF"),(264,"COLOR SPACE"),(222,"CUSTOM SETTING")]),   # PIXEL MAPPING removed; +SELECT JPEG/HEIF (2172); MOUNT ADAPTOR moved to NR/DETAIL for room
   ("FILM SIM",     [(1699,"FILM SIMULATION"),(266,"GRAIN EFFECT"),
                     (269,"COLOR CHROME FX"),(270,"COLOR FX BLUE"),(271,"SMOOTH SKIN")]),
   ("WB",           [(1485,"WHITE BALANCE"),(1758,"WB SHIFT"),(1488,"COLOR TEMP")]),   # COLOR TEMP (1488) last: shown only when WB=KELVIN
   ("COLOR / TONE", [(1728,"DYNAMIC RANGE"),(1739,"DR PRIORITY"),(1750,"HIGHLIGHT TONE"),
                     (1753,"SHADOW TONE"),(1742,"COLOR"),(1745,"SHARPNESS")]),
   ("NR / DETAIL",  [(1501,"HIGH ISO NR"),(221,"LONG EXP. NR"),(1523,"LENS MOD OPT.")]),   # MOUNT ADAPTOR removed
   # ---- merged from the former STILLS tab (self-timer + flash), now reachable under LOOK ----
   ("SELF-TIMER",   [(1932,"SELF-TIMER"),(1933,"S-TIMER MEMORY")]),
   ("FLASH",        [(2755,"RED EYE REMOVAL"),(1939,"TTL-LOCK"),(2734,"FLASH FUNCTION"),
                     (2790,"LED LIGHT"),(2788,"CH SETTING")]),
 ],
 "FOCUS":[
   ("AF MODE",      [(1848,"AF MODE"),
                     (2080,"AF-S PRIORITY"),(2081,"AF-C PRIORITY"),(2067,"AF RANGE LIMIT")]),   # FOCUS AREA + AF-C CUSTOM removed
   ("FACE / AF",    [(1533,"FACE/EYE AF"),(1539,"SUBJECT DETECT"),(489,"PRE-AF"),
                     (2083,"AF+MF"),(205,"AF ILLUMINATOR"),(2082,"INSTANT AF")]),
   ("MF ASSIST",    [(2018,"MF ASSIST"),(216,"FOCUS CHECK"),(1554,"SPOT AE / AF")]),
 ],
 "MONITOR":[
   ("EVF / LCD",    [(313,"COLOR",314),(302,"BRIGHTNESS"),
                     (11,"IMAGE DISP"),(1202,"AUTO ROTATE"),(1429,"EVF/LCD BOOST")]),   # segmented LCD|EVF; COLOR ADJ removed (axis ids unverified); EVF/LCD BOOST (1429) is global
   ("DISPLAY SET",  [(297,"PREVIEW EXP/WB"),(300,"NATURAL LV"),(1110,"ELEC LEVEL"),
                     (1112,"FRAMING GRID"),(296,"AUTO ROTATE PB"),(1200,"DUAL DISPLAY"),(1199,"APERTURE UNIT")]),
 ],
 "SETUP":[
   ("SET-UP",       [(325,"FORMAT"),(1104,"SENSOR CLEAN")]),   # RESET removed (confirm-OK unwired); date/time + time zone removed (stock screens don't hand off cleanly)
   ("POWER MGMT",   [(328,"AUTO POWER OFF"),(1426,"PERFORMANCE"),(331,"AUTO OFF TEMP"),
                     (487,"SHOOT NO LENS"),(488,"SHOOT NO CARD")]),
   ("SAVE DATA",    [(13,"FRAME NO."),(1911,"SELECT FOLDER"),(273,"CARD SLOT"),
                     (368,"GEOTAGGING")]),   # COPYRIGHT INFO removed (text-entry sub-actions unbuilt); CARD SLOT = SAVE_DUALSTL(273) Sequential/Backup/Separate, not SELECT-SLOT(277)
   # ---- BUTTON/DIAL SETTING, expanded to mirror the stock X-T5 menu (fw 4.31). Grouped into 4 pages.
   # Fn-button / command-dial / focus-lever *assignment* submenus (BOTTON_FNBN, BOTTON_COMMANDDIAL,
   # BOTTON_8LEVER, FNBN_PWRZM, EDIT/SAVE QUICK MENU) are assignment leaf-pages in the atlas with no single
   # settable id, so they are not wired here (see PRUNE_NOTES / hand-off gaps).
   ("BTN / LOCK",   [(212,"AE/AF LOCK"),(213,"AWB LOCK"),(1315,"SELECTOR BTN"),
                     (1206,"LOCK"),(3000,"PLAY FN1 BTN")]),
   ("SHUTTER AF",   [(482,"SHUTTER AF-S"),(483,"SHUTTER AF-C"),
                     (485,"SHUTTER AE-S"),(486,"SHUTTER AE-C")]),
   ("DIAL / RING",  [(1311,"CMD DIAL FRONT"),(1312,"CMD DIAL REAR"),(1301,"SS OPERATION"),
                     (2044,"APERTURE RING"),(2039,"APERTURE SET"),(1172,"FOCUS RING")]),
   ("TOUCH",        [(2047,"TOUCH SHOOT"),(2048,"DOUBLE TAP"),(2049,"TOUCH FUNC"),
                     (2050,"TOUCH ZOOM"),(2051,"TOUCH PLAY"),(2052,"TOUCH PAD")]),
   ("CONNECTION",   [(1060,"BLUETOOTH"),(3043,"AIRPLANE MODE"),(493,"CONNECTION"),(1068,"PHONE SYNC")]),
 ],
}

# XCAPE first, MY second; the remaining stock tabs keep their relative order. STILLS removed (merged into LOOK).
XORDER=["MODS","MY","REC","EXPOSE","LOOK","FOCUS","MONITOR","SETUP"]   # AUDIO tab removed

# ---- build the tab -> pages -> rows structure from the catalog, pulling type/choices from the atlas.
# Rows: (label, type, choices, setting, setting2). Pages: (name, rows, flavor). flavor 0 normal, 1 two-col, 2 segmented.
FLAVOR={"BTN / LOCK":1,"SHUTTER AF":1,"DIAL / RING":1,"TOUCH":1,"SAVE DATA":1,"CONNECTION":1,"EVF / LCD":2}
TYPE_OVERRIDE={1758:5, 1488:5, 1750:6, 1753:6, 1742:6, 1745:6, 1501:6, 302:6, 313:6, 1914:7, 2235:7, 2237:7,   # 5=special editor; 6=fader; 7=AEBKT labeled slider (AE/ISO/WB BKT); COLOR ADJ 318/317 + AF-C CUSTOM 1868 editors removed
               # ---- UI backlog fixes (2026-12-03 camera review) ----
               264:1, 273:1, 2172:1, 1429:1,   # 1=LIST: COLOR SPACE / CARD SLOT (were TOGGLE) + added JPEG-HEIF, EVF-LCD BOOST (not in atlas tree)
               1728:6, 1739:6, 269:6, 270:6, 271:6, 2188:6}   # 6=fader: DR RANGE / DR PRIORITY / COLOR CHROME FX / COLOR FX BLUE / SMOOTH SKIN / BIT RATE (word-valued, see faders[] in xcape.c)
from collections import OrderedDict
tabs=OrderedDict((t,[]) for t in XORDER)
missing=[]
for t,pages in CATALOG.items():
    for pname,entries in pages:
        rows=[]
        for e in entries[:7]:
            sid,lbl=e[0],e[1]; sid2=e[2] if len(e)>2 else 0
            if sid not in by_id:
                if sid in TYPE_OVERRIDE:           # editor rows on non-menu settings (e.g. kelvin 1488)
                    rows.append((lbl,TYPE_OVERRIDE[sid],0,sid,sid2)); continue
                missing.append((t,pname,sid,lbl)); continue
            rt,ch=by_id[sid]
            rt=TYPE_OVERRIDE.get(sid,rt)
            rows.append((lbl,rt,ch,sid,sid2))
        tabs[t].append((pname,rows,FLAVOR.get(pname,0)))

# MY and XCAPE: mod-owned tabs, kept exactly as the existing catalog defined them.
def r4(lst): return [(l,t,c,s,0) for (l,t,c,s) in lst]   # add setting2=0
# MY tab: one page, the C1-C7 recipe-slot banks. (FAVORITES page removed -- was a non-functional stub.)
tabs["MY"]=[("RECIPES",r4([("C1",4,0,0),("C2",4,0,0),("C3",4,0,0),("C4",4,0,0),("C5",4,0,0),("C6",4,0,0),("C7",4,0,0)]),0)]
# XCAPE feature rows carry mod-item setting ids 0xe02+item (menu_ids.h): every mod item except the recipe
# picker (11, on MY): LEAKS0 HALO1 BORDERS2 STAMP3 GRAIN4 NR5 ULTRAFINE6 FRAMING7 ASPECT8 SURROUND9 DESQUEEZE10
# MATTE12 VIGNETTE13 ROLLOFF14 SPLIT15 DCROP16. (SYSTEM page removed upstream.)
tabs["MODS"]=[("FILM LOOK",r4([("LIGHT LEAKS",1,7,0xe02),("HALATION",1,7,0xe03),("FILM BORDERS",1,6,0xe04),("DATE STAMP",1,7,0xe05),("GRAIN",1,5,0xe06)]),0),
               ("TONE",r4([("VIGNETTE",1,4,0xe0f),("HL ROLLOFF",1,3,0xe10),("SPLIT TONING",1,9,0xe11)]),0),   # x70 TONE ports (items 13,14,15)
               ("COMPOSE",r4([("FRAMING",1,7,0xe09),("ASPECT RATIO",1,7,0xe0a),("SURROUND VIEW",1,3,0xe0b),("DIGITAL CROP",1,5,0xe12),("MATTE",1,7,0xe0e),("DESQUEEZE",1,7,0xe0c)]),0),
               ("IMAGE",r4([("HIGH ISO NR BELOW -4",1,4,0xe07),("JPEG ULTRAFINE",1,2,0xe08)]),0)]

# ---- emit ui_catalog.generated.c (xc_row/xc_page/xc_tab, matching xcape.h) ----
def cstr(s): return '"'+s.replace('"',"'")+'"'
def ident(*a): return re.sub(r'[^A-Za-z0-9]','_',"_".join(str(x) for x in a)).lower()
out=['#include "xcape.h"','']
tab_syms=[]
for t in XORDER:
    pages=tabs[t] or [("SOON",[("COMING SOON",3,0,0,0)],0)]
    page_syms=[]
    for pi,(pname,rows,flavor) in enumerate(pages):
        rows=rows[:7] or [("-",3,0,0,0)]
        rid=ident("rows",t,pi)
        out.append("static const struct xc_row %s[] = {"%rid)
        for (lbl,rt,ch,setting,setting2) in rows:
            out.append("  { %s, %d, %d, %d, %d },"%(cstr(lbl),rt,ch,setting,setting2))
        out.append("};")
        page_syms.append((pname,rid,len(rows),flavor))
    pid=ident("pages",t)
    out.append("static const struct xc_page %s[] = {"%pid)
    for (pname,rid,n,flavor) in page_syms:
        out.append("  { %s, %s, %d, %d },"%(cstr(pname),rid,n,flavor))
    out.append("};\n")
    tab_syms.append((t,pid,len(page_syms)))
out.append("const struct xc_tab xc_tabs[] = {")
for (t,pid,n) in tab_syms:
    out.append("  { %s, %s, %d },"%(cstr(t),pid,n))
out.append("};")
out.append("const uint8_t xc_tabs_n = %d;"%len(tab_syms))
open(ROOT+"/mod/xt5-setup-category/ui_catalog.generated.c","w",encoding="utf-8").write("\n".join(out)+"\n")

tot=sum(sum(len(r[:7]) for _,r,_f in tabs[t]) for t in XORDER if tabs[t])
print("tabs:",len(tab_syms),"pages:",sum(n for _,_,n in tab_syms),"rows:",tot)
for (t,pid,n) in tab_syms:
    rc=sum(len(r) for _,r,_f in tabs[t])
    print("  %-8s %d pages  %d rows"%(t,n,rc))
if missing:
    print("MISSING (id not in atlas):")
    for m in missing: print("   ",m)
else:
    print("all catalog ids present in atlas")
