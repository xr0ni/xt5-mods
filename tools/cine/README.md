# CINE halation: float model and host tests

`mod/xt5-setup-category/cine.c` is the camera engine (integer only, aarch64 freestanding). This folder
holds the float model it must match and the host harness that checks it.

| file | what |
| --- | --- |
| `cine_ref.py` | NumPy model of the camera-approved look (steps 1-10), on packed 4:2:2 YCbCr words; JPEG half-res load/save helpers |
| `gen_tables.py` | generates the constant tables in `cine.c` from the model (`--write`, `--check`) |
| `cine_host.py` | builds `build/cine/libcine.so` (`cc -O2 -shared -fPIC -Wall -Wextra -Werror`), ctypes wrapper with row/tail guard bytes, camera-flag object build + section sizes |
| `test_cine.py` | tests: dark frames, lamp centring, odd geometry, errors, C vs model on the half-res test photos; saves C-engine JPEGs |
| `bitexact.py` | speed work: the working-tree `cine.c` against `cine.c` at a git revision (default 3b2540b, the camera-approved look), same return code and bytes on synthetic frames, a 7728 x 5152 frame and the cached half-res photos, every tier |

Needs Python 3 with numpy and Pillow, a host `cc`, and `clang` with the aarch64 target (`CLANG` overrides it).

```sh
PY=python3
NUMPY_MADVISE_HUGEPAGE=0 systemd-run --user --scope --quiet -p MemoryMax=3G -p MemorySwapMax=0 nice $PY tools/cine/test_cine.py
```

With no argument the script runs the synthetic tests, then each photo in its own memory-capped scope
(`test_cine.py photo NAME`). Photos are not in the repository: point `CINE_FRAMES` at a folder of camera
JPEGs (`NAME.JPG`) and, optionally, `CINE_PHOTOS` at the names to use (default: every JPEG there). Photos are processed at **half resolution only** (3864 x 2576, cell 12,
step 3: the same look as cell 24, step 6 at full resolution). Full-resolution float renders need several GB. `NUMPY_MADVISE_HUGEPAGE=0` (also set by `test_cine.py` itself) stops numpy
requesting hugepages: with THP defrag=madvise those cost synchronous compaction, which systemd-oomd counts as
memory pressure and answers by killing the session even with plenty of RAM free. The half-res frames are cached as `build/cine/<name>-half.npy`.
C-engine previews go to `CINE_PREVIEWS` (default `build/cine/previews/`). They are in sensor orientation
(no EXIF rotation, like the camera buffer), so portrait shots appear on their side.

After changing a constant in `cine_ref.py`, run `$PY tools/cine/gen_tables.py --write`. The test fails
if the tables in `cine.c` are stale.

Speed changes must keep the output byte-identical: run `bitexact.py` (same memory-capped way as above; it
reads the `build/cine/*-half.npy` caches `test_cine.py` writes) as well as `test_cine.py`.
