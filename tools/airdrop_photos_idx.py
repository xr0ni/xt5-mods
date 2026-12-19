#!/usr/bin/env python3
"""Write <card>/FUJIMOD/PHOTOS.IDX from <card>/DCIM (AirDrop photo list on the X-T5).

The camera's fs_dir_* enumeration hangs the fs task, so the AirDrop app reads this index instead
(one "FOLDER<TAB>NAME<TAB>SIZE" line per DCIM file, newest/camera order). Run it after adding or
removing photos on the card.

usage: python3 tools/airdrop_photos_idx.py X:\  (the SD card root)
"""
import os
import sys

card = sys.argv[1] if len(sys.argv) > 1 else r'E:\\'
dcim = os.path.join(card, 'DCIM')
out = os.path.join(card, 'FUJIMOD', 'PHOTOS.IDX')
os.makedirs(os.path.dirname(out), exist_ok=True)
lines = []
if os.path.isdir(dcim):
    for folder in sorted(os.listdir(dcim)):
        fp = os.path.join(dcim, folder)
        if not os.path.isdir(fp) or folder.startswith('.'):
            continue
        for name in sorted(os.listdir(fp)):
            p = os.path.join(fp, name)
            if os.path.isfile(p) and not name.startswith('.'):
                lines.append(f'{folder}\t{name}\t{os.path.getsize(p)}\n')
with open(out, 'w', encoding='ascii', newline='') as f:
    f.write(''.join(lines))
print(f'{out}: {len(lines)} photos')
