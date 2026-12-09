# How to look

A lookup guide: where the artefacts are, which tool answers which question, and the commands that work.
The *method* (prior art, layers, mechanism, verification) is in [ADDING_FEATURES.md](ADDING_FEATURES.md).
This file is the toolbox.

Every command below has been run against the artefacts in this workspace; the addresses in the examples are
real ones from the X-T5 4.31 investigation.

---

## 1. What exists, and where

| Artefact | Path | What it is |
|---|---|---|
| Target ELF | `Y:\.tools\firmware\xt5-431\xt5-431.elf` | 26 MB, the decompiled firmware. **Not** the raw update file. |
| IDA database | `Y:\.tools\firmware\xt5-431\xt5-431.elf.i64` | 271 MB. 61,346 strings cached, auto-analysis complete. |
| Strings index | `Y:\.tools\firmware\xt5-431\strings.tsv` | 6.9 MB, `stream<TAB>address<TAB>text`. |
| Streams | `stream-*.bin` beside the ELF | raw sections, `stream-<vaddr>0274.bin` naming |
| Reference body | `Y:\.tools\firmware\xh2s-730\xh2s-730.elf` | X-H2S 7.30. **The most useful artefact after the target itself.** |
| Symbol ledger | `firmware/xt5-431/symbols.tsv` | 126 KB, `address/name/kind/signature/x70/confidence/source/sha256/note` |
| Target config | `firmware/xt5-431/target.json` | arena, island, `load_ready`, syslog mitigation |
| Per-target defines | `firmware/xt5-431/fm_target.h` | the addresses the mod sources use |
| Load map facts | **x70view** `firmware/x-t5/4.31/update-load-map.json` | see §8 — not in our repo |
| Prior research | `research/xt5-431/`, x70view `research/` | read before disassembling |

`Y:` is a `subst` to a local x70view checkout.

> **Do not rename or move an open `.i64`.** IDA manages loose `.id0/.id1/.nam` working files beside it; killing
> them out from under an open database corrupts it. A `xt5-431.elf.i64.corrupt` (272 MB) sits there from
> exactly that mistake — leave it alone, and never `mv` a live database.

---

## 2. Which tool answers which question

| Question | Tool |
|---|---|
| What does this function do? | `idalib.decompile` |
| What are the exact instructions? | `idalib.disasm` |
| Who calls this? | `idalib.xrefs_to` |
| What does this function call? | `idalib.callees` |
| Which function contains this address? | `idalib.lookup_funcs` |
| Where is this string used? | `idalib.find` (type `string`) then `xrefs_to` |
| What is this word / immediate / table? | **ELF script** (§4) — faster and scriptable |
| What changed between bodies? | **ELF script diff** (§7) — the single most powerful technique |
| What did the camera actually do? | `DIAG.TXT` / `OG.TXT` on the card |

Rule of thumb: **IDA for control flow and meaning; ELF scripts for bulk scanning.** A scan for "every store to
offset 14824" is 15 lines of pyelftools and instant; doing it by hand in IDA is a morning.

---

## 3. Prior art, before anything

```bash
# every branch in the shared tree, which is where per-body work lives
gh api "repos/justjake/x70view/branches" --paginate --jq '.[].name' | grep -i <feature>

# code and facts search
gh search code --repo justjake/x70view "<term>"

# the facts files, which are the highest-value artefact upstream
gh api "repos/justjake/x70view/contents/firmware/x-t5/4.31" --jq '.[].name'

# this repo
grep -ri "<feature>" research/ docs/
```

Upstream `firmware/x-t5/4.31/` holds schema'd JSON: `facts.json`, `update-load-map.json`,
`native-mapper-facts.json`, `memory-reservations-facts.json`, `mod-placement-facts.json`,
`runtime-install.json`, `function-bounds.generated.tsv`, and per-feature files like `open-gate-facts.json`.
**These are address facts with stock values and provenance.** Read them before disassembling anything.

PowerShell mangles nested quotes in `gh --jq`. Use a script file, or `--jq` with single quotes and no inner
double quotes.

---

## 4. The ELF script — the workhorse

Almost every "how do I find X" question reduces to this template. Keep it.

```python
import struct
from elftools.elf.elffile import ELFFile

ELF = r"Y:\.tools\firmware\xt5-431\xt5-431.elf"
f = open(ELF, "rb")
elf = ELFFile(f)
SEGS = sorted((s["p_vaddr"], s["p_filesz"], s["p_offset"])
              for s in elf.iter_segments() if s["p_type"] == "PT_LOAD")

def rd(va, n):                      # read virtual addresses, not file offsets
    for v, sz, o in SEGS:
        if v <= va and va + n <= v + sz:
            f.seek(o + (va - v))
            return f.read(n)
    return None
```

Two things that bite:

- **VA is not file offset.** Always go through `rd()`. (The one exception: a card-built `ffboot.bin` uses VA
  as file offset directly, so `data[addr]` is valid there.)
- **Only three PT_LOAD segments exist**: `0x00040000..0x0005E280`, `0x01101000..0x01C340E0`,
  `0x028EB000..0x037A6000`. Anything outside them is **not in the ELF** — it is loaded from internal flash at
  runtime, and `rd()` returns `None`. This is not a bug in your script; it is information.

### 4a. Find an immediate

```python
def imm(w):   # MOVZ/MOVK/MOVN 16-bit immediate
    if (w & 0x7F800000) in (0x52800000, 0x72800000, 0xD2800000, 0xF2800000):
        return (w >> 5) & 0xFFFF
```

Scanning `imm(w) == 4160` across the image returns 22 sites. That is how you find a height without knowing
which function owns it.

### 4b. Find stores/loads to a struct offset — the most useful scan in this codebase

```python
def access(w):
    if (w & 0xFFC00000) == 0xB9000000: return ("str32", ((w >> 10) & 0xFFF) * 4)   # str  w,[x,#off]
    if (w & 0xFFC00000) == 0xF9000000: return ("str64", ((w >> 10) & 0xFFF) * 8)   # str  x,[x,#off]
    if (w & 0xFFC00000) == 0xB9400000: return ("ldr32", ((w >> 10) & 0xFFF) * 4)   # ldr  w,[x,#off]
    if (w & 0xFFC00000) == 0xF9400000: return ("ldr64", ((w >> 10) & 0xFFF) * 8)   # ldr  x,[x,#off]
    if (w & 0xFFC00000) == 0x79400000: return ("ldrh",  ((w >> 10) & 0xFFF) * 2)
    if (w & 0xFFC00000) == 0x79000000: return ("strh",  ((w >> 10) & 0xFFF) * 2)
```

`access(w)` filtered to offset `14824` returns **2 sites**: `0x1BA9F18` and `0x2D9E7E8`. The second is
`sub_2D9E68C`, the movie commit — found in one run, without knowing the function existed.

**Find the writer, not the reader.** Readers are everywhere; the writer is one, and it tells you the source.

### 4c. Decode a MOVZ back to a value

```python
if (w & 0xFFE0001F) == 0x52800000:
    print("movz w%d, #%d" % (w & 0x1F, (w >> 5) & 0xFFFF))
```

### 4d. Follow a BL

```python
def bl_target(pc, w):
    if (w & 0xFC000000) != 0x94000000: return None
    off = w & 0x3FFFFFF
    if off & 0x2000000: off -= 0x4000000
    return pc + off * 4
```

This is how `0x2D04A18` was traced to the selector `sub_14E6CB4`, and how the 37-word open-gate table's hook
site was verified to target `0x015778A0`.

---

## 5. IDA / idalib

```javascript
// open (idempotent; returns the existing session if already open)
const r = await tools.idalib.idb_open({ input_path: "Y:\\.tools\\firmware\\xt5-431\\xt5-431.elf" });
const db = r.session.session_id;          // use this for every later call

await tools.idalib.decompile({ database: db, addr: "0x2d129bc" });
await tools.idalib.disasm({ database: db, addr: "0x2d12a6c", max_instructions: 20 });
await tools.idalib.xrefs_to({ database: db, addrs: ["0x2d0e1d0"], limit: 40 });
await tools.idalib.lookup_funcs({ database: db, queries: ["0x2c384d0"] });
await tools.idalib.find({ database: db, type: "string", targets: ["ccdrwGetCmosModeNo"] });
```

- `server_health` **requires** a `database` argument.
- Session IDs change when the worker restarts. `idb_open` returns the existing session if the file is already
  open, so **just call `idb_open` again** rather than caching the id.
- `xrefs_to` returns `result[0].xrefs`, each with `addr`, `type`, and `fn{addr,name,size}`.
- Decompiled code is the fastest way to understand a function; **the disassembly is the truth**. Verify any
  value you are going to patch against `disasm`, because the decompiler reshuffles stores and will show you a
  constant that is written twice with different values in two branches.

---

## 6. Reading meaning out of a word

Three sources, cheapest first.

**1. Debug strings.** A module's own log format strings name its fields:

```
"RECMR:Open  %s mode=0x%04x number=0x%04x block=0x%04x count=0x%04x ..."
```

That one line documents `sub_2D0C4D0`'s whole argument list and the block layout.

```powershell
Select-String -Path Y:\.tools\firmware\xt5-431\strings.tsv -Pattern 'CcdRw|RECMR|MOVDC' | Select-Object -First 20
```

**2. String ids.** `sub_14951B0(id)` returns a 16-bit string-table entry (two bytes). If a "codec code" moves
with frame rate (`36445 @ 29.97p`, `36447 @ 25p`), it is a **string id**, not a code.

**3. Enum order.** A list of `UI_*` names in `strings.tsv` in address order is the enum. Both bodies ship an
identical 11-entry movie codec enum — visible in one grep, no disassembly needed.

---

## 7. Cross-body diffing — the strongest technique available

When a feature exists on another body, **diff before you decompile**. This found the 3:2 geometry column in
one pass after five boots of guessing.

```python
# same function shape, different body
def find_by_shape(path, pred): ...
```

The pattern that works: find the *function* by its distinctive immediates or its size, then compare its
outputs side by side.

| | X-T5 `sub_1482DE8` | X-H2S `sub_17A7B20` |
|---|---|---|
| size | `0xa4` | `0xa4` — same |
| default case | `7728 × 5152` | **`6240 × 4160`** ← the answer |

Both bodies carry a `qword_*` width table and a height table with an aspect column; the X-H2S fills the 3:2
column and the X-T5 does not. That is one table dump, not a week of tracing.

**Caveat:** identical size does not mean identical purpose. `sub_1482DE8` is dead on the X-T5 (`C0` measured),
so a match still has to be proved reachable. Diff narrows the search; it does not finish it.

---

## 8. Memory ranges and the load map

Do not invent a range table. It is a real table, and the facts live upstream:

```bash
gh api "repos/justjake/x70view/contents/firmware/x-t5/4.31/update-load-map.json"
```

```json
"load_map": { "table_dat": 1704564, "table_address": 17563648, "flash_dat_bias": 628,
              "row_size": 64, "table_size": 2048 }
```

`table_address` 17563648 = **`0x10C0000`**, 2048 bytes, 64-byte rows. That address is **not in the ELF's
PT_LOAD segments** — the table is installed by the reset path, which is why a static reader returns nothing and
why a hand-built range table will be wrong.

Practical consequence, learned the hard way: **a runtime pointer can be valid RAM and still be outside every
ELF segment.** `MEMORY[0x40F27A0]` held `0x2CE00000`, above all three segments, because its unit loads from
internal flash. A range check built from the ELF rejected it and the probe reported "not found" twice. If the
firmware dereferences a pointer, that pointer is mapped — check plausibility (aligned, in range), not
membership of a segment list.

Section 5 (`0x028EB000..0x037A6000`) is reloaded from internal flash **21.5–25 s after power-on**. Anything
there is a runtime patch.

---

## 9. Is this code even called?

Hook it, count, record, read the count. `C0`, `GA0`, `R calls 0` are **answers**, not failures — they say
"change mechanism", not "give up".

Cheap alternative before building a probe: check the callers.

```javascript
const r = await tools.idalib.xrefs_to({ database: db, addrs: ["0x2c384d0"], limit: 40 });
```

If a function has 40 call sites, changing its *inputs* is dangerous (see the width trap below); if it has one
caller, replacing it wholesale is safe.

---

## 10. Dead ends and how to recognise them

| Symptom | What it means |
|---|---|
| Patch verified present, output byte-identical | you are downstream of the source |
| Container changes, content does not | you are editing the canvas, not the capture |
| Hook installed (`WA1`), zero calls | the code runs before install — patch its immediates |
| Probe reports "not found" | your range check, not the firmware |
| Two bodies' functions differ in size | not the same function; find by structure, not by name |
| `rd()` returns `None` | not in the ELF; it is flash-loaded or runtime |
| A "codec code" moves with frame rate | it is a string id |
| Changing a width freezes the camera | width is an invariant (40 call sites) |
| **One mode works, its sibling does not** | **find the sibling's own table rows.** The mechanism is almost always identical, not different. Open gate 4K HQ worked and 6.2K did not: 4K's standby rows are pairs 235/236, 6.2K's are pairs **157-160**, and only the first set had been moved. Same trick, second table. |
| **Your patch applied and the symptom persists** | **decode what your patch now does.** The bound you chose may include the case you are debugging. `sub #0xe; cmp #2; b.hi` forces codes `0xe..0x10` — which contains `0xf`, the size being fixed. Pick the set deliberately (`tst` with a mask), not the first constant that excludes your test case. |
| A symptom explained by a mechanism you have not tested | that is a guess wearing a fact's clothes. Say "measured: X, cause unknown" and keep looking, or it becomes the reason you disable the feature instead of fixing it. |

---

## 11. The five-minute version

1. `gh api .../branches | grep -i <feature>` and `grep -ri <feature> research/` — **always first**.
   **And again every time a new symptom appears**, not once per project: upstream moves in hours. The
   6.2K live-view fix landed upstream four hours before this repo finished guessing at it.
2. Read the matching `*facts.json` upstream if it exists.
3. Find the **writer** of the field, with the §4b scan.
4. `idalib.decompile` the function that owns it; `disasm` the exact site you intend to patch.
   **Decode your own patch too** — expand the immediates and check which inputs it now catches.
5. If another body has the feature, **diff** (§7).
6. Check the layer: is this where the feature lives, or downstream of it?
7. Only then choose a mechanism ([ADDING_FEATURES.md](ADDING_FEATURES.md) §4).
