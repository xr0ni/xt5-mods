# X-T5 4.31: runtime memory sources for a 0.5-4 MiB RWX mod block

Static analysis only. Source: `xt5-sd-mod-pipeline/ffboot.bin` (file offset == RAM) + lazy stream
`notes/xt5_stream_00f20274.bin` @0x4e70000. Caller counts are direct BL (`b` tail calls listed
separately) over APP_A 0x1101000..0x15ed2a8, APP_B 0x28eb000..0x3400000, lazy stream (L), and
kernel 0x40000..0x1101000 (lo). Address-taken uses were searched separately (adrp+add / 64-bit literals).
VERIFIED = read from instruction bytes here. INFERRED = shape/semantics argument, not fully traced.
No camera RAM was read for this note.

## TL;DR

| Source | Size | Cacheable / exec | Verdict |
|---|---|---|---|
| **Kernel page-table arena tail** `0xbe000..0x4be000` | 4 MiB total, ~29 pages used (~3.8 MiB free, INFERRED) | `0x400000..0x600000` = 2 MiB L2 block, AttrIndx 2 (WB cacheable), EL1 RW, PXN=0 (service-mode capture) | **Best candidate.** Reserve by bumping the stock allocator's index cell. Needs one camera read first |
| newlib `malloc` (0x15e1c58) | whole heap is 2 MiB (`0x26ea6e0..0x28ea6e0`) | unknown attrs, mapper can fix | Only for <=~512 KiB, and only if the break leaves room. Check at runtime |
| uITRON mpl #2 (task stacks) | 1.5 MiB pool | in BSS | Do not use: task creation needs it |
| APP_B mpls (0x50000000/255 MiB, 0x6f80000/512 KiB, 0x11b20000/4.5 MiB) | big | shared with the Linux/PCIe side (libmetal/RPMsg/isgc iATU) | **Do not use** |

## 1. Allocators

### 1a. newlib malloc family (this is X-Turbo's "malloc")
All VERIFIED from the bytes:

| Addr | Role | Callers |
|---|---|---|
| `0x15e1c58` | `malloc(size)`: `x1=size; x0=[0x1c32fa0] (_impure_ptr)`; `b _malloc_r` | A:10 B:6 L:1 (=17) |
| `0x15e1c68` | `free(p)`: `b _free_r 0x15e8310` | A:43 B:131+14b L:1 (=189) |
| `0x15e1c78` | `_malloc_r(reent, size)` (dlmalloc/newlib, `size+23`, min 32) | 10 bl + 2 b |
| `0x15e3048`/`0x15e3060` | `realloc` / `_realloc_r` | 2+17+1 |
| `0x15e1c48` | `__getreent` (returns `[0x1c32fa0]`) | A:10 |
| `0x14cc154` | `_sbrk_r(reent, incr)`: break cell `[0x1c1f228]` (initial `0x26ea6e0`), refuses `brk+incr+32 > 0x28ea6e0`, errno 12 | 6 (all inside malloc/free) |
| `0x14cc198` | `__malloc_lock` (task-id recursive lock) | 5 |
| `0x147d328`, `0x15dc238` | `xmalloc`-style thunks (`mov w0,w0; bl malloc`). `0x15dc238`/`0x15dc258` sit as a pointer pair at `0x1c32f30/38` | 11 / table |
| `0x14d5c10` | zlib-style `zalloc(opaque,n,sz)` -> malloc(n*sz), address-taken 3x | via ptr |

- What `0x15e1c58` is: it is the real C-library malloc. It has few callers because Fuji code mostly uses
  static buffers and uITRON pools. Only libc/stdio, zlib, the APP_B 0x28ef* module and the like call it.
  It matches the X-H2S `malloc 0x190af18` layout (reent global, size to arg 2, tail-branch to `_malloc_r`,
  which calls the sbrk routine). The X-H2S bytes could not be read here, so the port is INFERRED by
  that layout. The offset is **not** the -0x31ffd0 seen elsewhere (0x190af18 -> 0x15e1c58 = -0x3292c0).
  **Port of lib/cardio/threadx for X-T5:** `malloc = 0x15e1c58`, `free = 0x15e1c68`.
- Calling convention: `void *malloc(size_t)` (x0 = 64-bit size) returns a pointer, or NULL. 16-byte aligned
  (dlmalloc on LP64). Thread-safe through `__malloc_lock`. Task context only (it is a task lock, not ISR-safe).
- Pool: the 2 MiB sbrk heap. No mmap path. A request goes to the top chunk or calls sbrk. A MiB-sized request
  succeeds only if `0x28ea6e0 - 32 - [0x1c1f228]` plus the top chunk covers it. **Runtime check before
  trying:** read `[0x1c1f228]`. The largest constant-size stock malloc found is 128 B. The 0x28ef* module
  mallocs 128/32 B. Real use is small, but the free amount after boot is UNKNOWN.

### 1b. ThreadX byte pools (kernel, VERIFIED)
Pool ID `'BYTE'` = 0x42595445. TX_BYTE_POOL is 0x60 bytes: +0x10 available, +0x28 start, +0x30 size.

| Addr | API | Notes |
|---|---|---|
| `0x48700` | `_txe_byte_pool_create(pool, name, start, size, 0x60)` | checks control size 96 -> `_tx_byte_pool_create 0x409ac` |
| `0x48628` | `_txe_byte_allocate(pool, &ptr, size, wait)` | 2 bad pool, 3 null ptr, 5 size 0 or > pool size, 4 wait from ISR -> `_tx_byte_allocate 0x40754` |
| `0x48944` | `_txe_byte_release(ptr)` | -> `0x40f80` |
| `0x48844` | `_txe_byte_pool_delete` | |

None of these has an APP caller. APP code reaches them only through the uITRON layer. They can be called
directly to sub-allocate inside our own block (or use `lib/allocators` FM_TLSF instead).

### 1c. uITRON variable memory pools (mpl) over ThreadX (VERIFIED)
- Kernel: `get_mpl 0x4f340(id,size,&p)`, `pget_mpl 0x50018(id,size,&p)`, `tget_mpl 0x53ec0(id,size,&p,tmo)`,
  `rel_mpl 0x517ec(id,p)`, `cre_mpl 0x4c768(id,&pk)`, `acre_mpl 0x4aaf4(&pk)`.
  `pk = {u32 attr; u64 size @+8; void *start @+16}`. Ids 1..[0x5e224]=16. Control-block pointers at
  `0x976c0[id-1]`, blocks at `0x97f20 + (id-1)*152` (TX_BYTE_POOL at +0). Returns 0, -18 E_PAR, -41/-42,
  -50 E_TMOUT, -33 E_NOMEM.
- OS wrappers (APP_A): `0x14c8da0 pool_create(id(0=auto), attr, size, start)`;
  `0x14c8e94 pool_get(id, size, &p, tmo)` (tmo 0 -> pget, -1 -> get, else tget);
  `0x14c8f50 pool_release(id, p)`; `0x14c8e4c pool_delete`. APP_B thunks: `0x2e18994` (create, 3 callers),
  `0x2e189bc` (get, 41), `0x2e189d0` (release, 99).
- Returned blocks are 8-byte aligned only. Stock over-allocates +4095 and aligns itself (`0x2e2a0fc..0x2e2a154`).

### 1d. Large "hundreds of callers" candidates tested and rejected
The top BL targets with pointer-checked returns are string/mem helpers: `0x14c9ff4` strstr-like (384),
`0x14ca7b8` memcmp (266), `0x14ca120` strncmp-like (116), `0x15cafe8`. The stream's `0x4ea4fb8` (2762)
is an id switch, not an allocator. `0x14c6f88` (1071) is a message send through a fixed pool, and
`0x14c6c10` (114) is `cre_mpf`+mailbox. **No general-purpose heap with hundreds of callers exists.**
Fuji code allocates from static BSS and the pools below.

## 2. Pools and their sizes (VERIFIED from init code)

| Pool | Created at | Base | Size | Id cell | Used by |
|---|---|---|---|---|---|
| newlib heap | sbrk | `0x26ea6e0` | 0x200000 | brk `0x1c1f228` | libc |
| mpl "sys1" | `0x14c77e4` acre_mpl | `0x23cb3f0` (BSS) | 0xd8000 | `0x24a33f0` | `cre_mpf` storage (`0x14c6c10`, 114 callers) |
| mpl "sys2" | `0x14c7814` acre_mpl | `0x22294c8` (BSS) | 0x180000 | `0x23a94c8` | task stacks (`cre_tsk` wrapper `0x14c5df4`, 126 callers); 20 KiB block at `0x14c65a8` |
| APP_B mpl | `0x2e1840c` | `0x6f80000` | 0x80000 | `0x3dd62a4` | RPMsg/libmetal side |
| APP_B mpl | `0x2e18430` | `0x50000000` | 0xff00000 | `0x3a8c320` (~140 loads, `0x2e19000..0x2e24000`) | `metal_allocate_memory` ("[GRDBG_MEMORY]"), virtqueues, rpmsg |
| APP_B mpl | `0x2e2a0d4` | `[0x378b520]` = `0x11b20000` | 0x480000 | local | isgc/iATU bridge: takes 0x400fff + 2032 at init |
| ThreadX pool | `0x55eac` | `0x57e020` | 0x1000 | `0x62768`,`0x5e2b0` | kernel |

The largest constant stock allocations are the 255 MiB pool's clients and 0x400fff from the 4.5 MiB isgc
pool. The 0x5xxxxxxx / 0x6f8 / 0x11b2 pools serve the PCIe-attached Linux side ("/dev/isgc",
"rpmsg-socket-api-channel", ff_ftp/ff_xlv commands, "[GRDBG_IATU]" / gs_flush_dcache). Taking memory there risks
corrupting inter-processor buffers, and 0x40000000..0x80000000 is execute-never in the boot map. Do not use.

## 3. Recommended source: the page-table arena (VERIFIED code, INFERRED occupancy)

Kernel table allocator `0x58bc0(level, va, attrs)`:
- It first pops the free list `[0xa4328]` (table free pushes there at `0x58a74`).
- Otherwise it bumps the u32 index `[0xa4338]`: refuses when `idx > 1023` (`cmp w1,#1023; b.hi` at `0x58c4c`)
  and returns page `0xbe000 + idx*0x1000`.
- So the arena is exactly 1024 pages, `0xbe000..0x4be000` (4 MiB).
- `0x5935c` (boot MMU rebuild, the only caller `0x59324` <- `0x5b2fc`) resets idx=0 and the list,
  then allocates the root at `0xbe000`. That matches the measured TTBR root 0xbe000 -> L2 0xc1000 -> L3 0xc2000.
- Static code references to the arena: only the allocator (`0x58c5c`) and the mapper's whole-arena
  cache op (`0x14c9ac0..0x14c9ad0` -> `0x14c99d8` -> leaf `0x5b880` = **DC CIVAC**, which keeps data).
  The `0x4be000` refs in `0x58030..0x58410` and `0x56da0` are just past the end (syslog banks).
- Occupancy: about 29 tables were retained in the C6 service capture (state-regions.md), so idx is about 30
  and the tail is free. X100VI places mods at `0x200000+0x200000` and X-M5 sees zeros at
  `0x200000..0x400000`, the same kind of region.
- Mapping: in the 2026-11-16 service capture, L2 `[0xc1010] = 0x400609` is a 2 MiB block at 0x400000,
  AF, AttrIndx 2, EL1 RW, PXN clear. MAIR_EL1 = 0xff4404, so Attr2 = 0xff is normal write-back cacheable.
  **[0x400000, 0x4be000) (760 KiB) is cacheable RWX at EL1 without calling the mapper.**
  `[0xc1008]` (VA 0x200000..0x400000) was not read. The pattern suggests `0x200609`, which would give
  a contiguous `[0x200000, 0x4be000)` = 2.74 MiB. Otherwise call `0x14c9a18(addr, size, 7)`.

Reservation recipe (menu task, once):
1. Take kernel lock 95, the mapper's own lock (`0x14c6a34(95, -1)`, released as at `0x14c9ad4`), so no
   map call allocates tables at the same time.
2. Read `idx=[0xa4338]`. Require `idx + N <= 1024` and the pages zero.
3. Either **(a)** store `idx+N` into `[0xa4338]`. Pages `[idx, idx+N)` become permanently ours, and future
   tables come after them. That is a real reservation from a stock allocator. Or **(b)** take the top N
   pages, ending at `0x4be000`, and leave idx alone. This is safe only while idx never climbs that far,
   which needs about 990 tables, but it is not a formal reservation.
   (b) keeps the block inside the known 0x400000 block. (a) lands at about 0xdc000, inside the L3-mapped
   first 2 MiB, so the mapper must be called. **Recommended: (b), with a check at reservation time that `idx` is far below the block.
   For a hard reservation, patch one kernel instruction: `0x58c4c cmp w1,#1023 -> #(1023-N)` (INFERRED, untested).**
4. Release lock 95. After writing code: DC CVAC (`0x14c9780`) + `ic ialluis` (`0x5b890`).

Alignment: 4 KiB pages by construction.

## 4. Task and locking
- malloc/free: any task (task-recursive lock `0x14cc198`). Not from an ISR.
- uITRON mpl APIs: task context. `pget_mpl` never blocks. With `wait != 0`, ThreadX refuses ISR/timer
  context (`_txe_byte_allocate` returns 4/0x13).
- Mapper `0x14c9a18(addr,size,flags)`: blocks on semaphore 95. Flags: 1 R, 2 W, 4 X. Bits 3 and 4 are
  also decoded (bit 3 inverted, likely "uncached"; INFERRED). Never pass 8.
- Own pool inside the block: `_txe_byte_pool_create(pool(0x60 B), name, start, size, 0x60)` at
  `0x48700`, or reuse `lib/allocators` FM_TLSF (no stock dependency, caller serializes).

## 5. Other buffers considered
- `font_library 0x789e000+0x100000`: zero-filled at font init; a later configuration uses `0x794c000+0x52000`.
  The lower part's runtime use is UNKNOWN. Not recommended.
- `language_fonts 0xf60000+0x160000`: tail after the largest payload is about 10 KiB. Useless.
- Registered scratch `0x0fca9000`, 0x6860000 B: AttrIndx 1 (normal non-cacheable), XN. It is the imaging
  scratch, live during shooting. No.
- Syslog banks `0x4be000..0x580000`: in use (mod-placement.md). No.

## Camera checks still needed (read-only)
`[0xa4338]` (idx), `[0xa4328]` (free list), `[0xc1008]`, zero scan of `0xbe000+idx*0x1000 .. 0x4be000`
in **normal** REC after the first MENU open, `[0x1c1f228]` (heap break), mpl2 `available` = `+0x10` of
the control block `[0x976c0 + (id-1)*8]`, id = `[0x23a94c8]`.
