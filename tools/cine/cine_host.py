"""Host harness for mod/xt5-setup-category/cine.c: build it as a shared library and call it via ctypes.

    import cine_host
    eng = cine_host.Engine()                 # builds build/cine/libcine.so if needed
    rc, out = eng.apply(packed, tier=2, cell=12, step=3)

Frames are passed in a buffer with a configurable pitch and guard bytes after every row and after the
buffer; apply() checks the guards are untouched and raises if not.
"""
import ctypes
import os
import subprocess

import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
SRC = os.path.join(ROOT, 'mod', 'xt5-setup-category', 'cine.c')
HDR = os.path.join(ROOT, 'mod', 'xt5-setup-category', 'cine.h')
OUT_DIR = os.path.join(ROOT, 'build', 'cine')
LIB = os.path.join(OUT_DIR, 'libcine.so')

CAMERA_FLAGS = ['--target=aarch64-none-elf', '-march=armv8-a', '-ffixed-x18', '-Os', '-mgeneral-regs-only',
                '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-fno-pic', '-mstrict-align',
                '-fno-strict-aliasing', '-ffunction-sections', '-fdata-sections']
GUARD = 0xA5


def build(force=False):
    os.makedirs(OUT_DIR, exist_ok=True)
    newest = max(os.path.getmtime(SRC), os.path.getmtime(HDR))
    if force or not os.path.exists(LIB) or os.path.getmtime(LIB) < newest:
        subprocess.run(['cc', '-O2', '-shared', '-fPIC', '-Wall', '-Wextra', '-Werror', '-o', LIB, SRC], check=True)
    return LIB


def build_camera_object():
    """Compile with the camera flags (clang, aarch64, integer only); returns the section sizes."""
    obj = os.path.join(OUT_DIR, 'cine-aarch64.o')
    os.makedirs(OUT_DIR, exist_ok=True)
    subprocess.run([os.environ.get('CLANG', 'clang'), *CAMERA_FLAGS, '-Wall', '-Wextra', '-Werror', '-c', SRC, '-o', obj], check=True)
    out = subprocess.run(['llvm-size', '-A', obj], check=True, capture_output=True, text=True).stdout
    sizes = {'text': 0, 'rodata': 0, 'data': 0, 'bss': 0}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 2 or not parts[1].isdigit():
            continue
        for k in sizes:
            if parts[0] == '.' + k or parts[0].startswith('.' + k + '.') or (k == 'rodata' and parts[0].startswith('.rodata')):
                sizes[k] += int(parts[1])
                break
    undefined = subprocess.run(['llvm-nm', '-u', obj], check=True, capture_output=True, text=True).stdout.split()
    return sizes, undefined


class Frame(ctypes.Structure):
    _fields_ = [('data', ctypes.c_void_p), ('width', ctypes.c_uint32), ('height', ctypes.c_uint32),
                ('pitch', ctypes.c_uint32)]


class Engine:
    def __init__(self, path=None):
        self.lib = ctypes.CDLL(path or build())
        self.lib.fm_cine_apply.argtypes = [ctypes.POINTER(Frame), ctypes.c_uint, ctypes.c_void_p, ctypes.c_uint32]
        self.lib.fm_cine_apply.restype = ctypes.c_int
        self.lib.fm_cine_set_geometry.argtypes = [ctypes.c_uint, ctypes.c_uint]
        self.lib.fm_cine_set_geometry.restype = ctypes.c_int
        self.lib.fm_cine_cells_needed.argtypes = [ctypes.c_uint32, ctypes.c_uint32]
        self.lib.fm_cine_cells_needed.restype = ctypes.c_uint32
        self.split_api = hasattr(self.lib, 'fm_cine_prepare')     # revisions before the lane split lack it
        if self.split_api:
            self.lib.fm_cine_prepare.argtypes = self.lib.fm_cine_apply.argtypes
            self.lib.fm_cine_prepare.restype = ctypes.c_int
            self.lib.fm_cine_composite.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint]
            self.lib.fm_cine_composite.restype = ctypes.c_uint32

    def set_geometry(self, cell, step):
        return self.lib.fm_cine_set_geometry(cell, step)

    def cells_needed(self, width, height):
        return self.lib.fm_cine_cells_needed(width, height)

    def apply(self, packed, tier, cell=24, step=6, pitch_pad=0, tail=64, map_cells=None, split=0):
        """Run the engine on a copy of packed (H, W/2 uint32). Returns (rc, out). pitch_pad: extra bytes
        after each row (multiple of 4) filled with guard bytes, as is a tail after the buffer. split: run
        fm_cine_prepare, then fm_cine_composite in chunks of split tile rows, last chunk first, the
        chunks dealt round the FM_CINE_LANES lanes (the camera's cores), instead of fm_cine_apply."""
        packed = np.ascontiguousarray(packed, dtype=np.uint32)
        h, words = packed.shape
        width = words * 2
        pitch = width * 2 + pitch_pad
        buf = np.full(h * pitch + tail, GUARD, dtype=np.uint8)
        body = buf[:h * pitch].reshape(h, pitch)
        body[:, :width * 2] = packed.view(np.uint8).reshape(h, width * 2)
        before = buf.copy()
        if self.set_geometry(cell, step):
            raise ValueError('bad geometry %d/%d' % (cell, step))
        need = self.cells_needed(width, h)
        cells = need if map_cells is None else map_cells
        cmap = np.full(max(cells, 1) + 8, 0xBEEF, dtype=np.uint16)   # 8 sentinel cells after the capacity
        frame = Frame(buf.ctypes.data, width, h, pitch)
        if split:
            rows = self.lib.fm_cine_prepare(ctypes.byref(frame), tier, cmap.ctypes.data, cells)
            rc = rows
            if rows > 0:
                chunks = list(range(0, rows, split))[::-1]
                rc = sum(self.lib.fm_cine_composite(first, split, k % 4) for k, first in enumerate(chunks))
        else:
            rc = self.lib.fm_cine_apply(ctypes.byref(frame), tier, cmap.ctypes.data, cells)
        self.set_geometry(24, 6)
        guard_rows = body[:, width * 2:]
        if (guard_rows != GUARD).any() or (buf[h * pitch:] != GUARD).any():
            raise AssertionError('engine wrote outside the frame')
        if (cmap[max(cells, 1):] != 0xBEEF).any():
            raise AssertionError('engine wrote past the map capacity')
        if rc < 0 and (buf != before).any():
            raise AssertionError('engine returned an error but changed the frame')
        out = np.ascontiguousarray(body[:, :width * 2]).view(np.uint32).reshape(h, words)
        # After a successful call the map holds the cell light h, Q11 (rows of width // cell cells).
        nw = width // cell
        self.last_h = cmap[:need].astype(np.float64).reshape(-1, nw) / 2048.0 if rc >= 0 and nw and need else None
        return rc, out
