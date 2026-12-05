"""Check X-H2S 7.30 fs wrappers against X-T5 4.31 at delta -0x31ffd0 with masked whole-body compare,
and print the X-T5 BL targets so they can be checked against the known libfuji_fs_* addresses.
usage (clone root): python3 xt5_fs_port.py"""
import os
import struct
import sys

sys.path.insert(0, '.')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tools.bringup.locators.corpus import Corpus
from xp5_port_sigs import masked

DELTA = 0x31FFD0
FUNCS = {'fs_path_mkdir': (0x1442718, 0x1442798), 'fs_file_open': (0x1442a30, 0x1442b40),
         'fs_file_read': (0x1442b40, 0x1442b74), 'fs_file_write': (0x1442b74, 0x1442ba8),
         'fs_file_close': (0x1442ba8, 0x1442bfc), 'fs_path_unlink': (0x1442c20, 0x1442c84)}
h, t = Corpus('xh2s-730'), Corpus('xt5-431')
for name, (lo, hi) in FUNCS.items():
    a = h.read(lo, hi - lo)
    b = t.read(lo - DELTA, hi - lo)
    wa, wb = struct.unpack(f'<{len(a) // 4}I', a), struct.unpack(f'<{len(b) // 4}I', b)
    same = sum((x & masked(x)[1]) == (y & masked(x)[1]) for x, y in zip(wa, wb))
    bls = []
    for i, w in enumerate(wb):
        if w & 0xFC000000 == 0x94000000:
            off = (w & 0x3FFFFFF) << 2
            off -= (off & 0x8000000) << 1
            bls.append(hex(lo - DELTA + i * 4 + off))
    print(f'{name:15} xt5 {lo - DELTA:#x} masked {same}/{len(wa)} BL {bls}')
