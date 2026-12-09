# Adding a feature: the method

Written after the open-gate investigation, which took nine camera boots and ended by porting work that
already existed. The analysis was accurate and still wasted the time, because the *approach* was wrong. This
document is the approach that would not have.

It applies to anything: a still effect, a menu row, a movie-mode change, a body port.

---

## The one rule

**Find the layer, not the value.**

Every feature lives at one layer of a pipeline. Editing a layer downstream of it produces a change that looks
right in one measurement and does nothing in the one that matters. The open-gate failure was exactly this:
the container became 3:2, the content stayed 16:9, twice, from two different directions — because the
feature lived at the **sensor readout**, and everything edited was at the **encoder canvas**.

The diagnostic that catches it in one measurement:

> **If the container changes and the content does not, you are downstream of the real source.**

That sentence would have saved six boots. Use it as a test, not a saying.

---

## Phase 0 — Prior art, before any disassembly

This is the cheapest step and it is not optional. It is listed first because skipping it was the single
largest cost of the open-gate work.

- **Search x70view** (`github.com/justjake/x70view`). It is far larger than this repo: `decomp/` (per-function
  decompilation), `decomp/mods/`, `firmware/x-t5/4.31/*.json` (schema'd address facts), `research/`.
  It has dozens of contributor branches per body. Open gate, 8K, ProRes, SSD, AF — all already investigated
  there.
- **Search this repo's `research/`** — `xt5-431/` and the other bodies. Read the `PASS-n` sections of the
  matching notes; they record what was tried and what failed.
- **Ask.** The upstream repo takes PRs from people doing exactly this work. An issue costs nothing and a
  day of disassembly costs a lot.

Concretely, the commands:

```
gh api "repos/justjake/x70view/branches" --paginate --jq '.[].name' | grep -i <feature>
gh search code --repo justjake/x70view <term>
grep -ri <feature> research/
```

**Never treat this repo as the boundary of what is known.** It is one project's view of a shared firmware.

---

## Phase 1 — Classify the feature

What kind of change is it? The class decides everything downstream.

| Class | Example | Typical mechanism |
|---|---|---|
| **UI / menu only** | a new row, a label, a picker | Xcape already owns this (`items.c`, catalog) |
| **A stored value** | a size, a bitrate, a threshold | data word — build-time if in APP_A, runtime if in section 5 |
| **A code path** | run our code at a moment | hook (`X70_HOOK_*`) |
| **A capture/sensor change** | readout geometry, aspect, frame timing | sensor plan: readout windows, register templates, timing tables, ISP geometry |
| **A body port** | same feature, different camera | per-target header + switches (see PR #35) |

**The trap:** assuming the class from where you started looking. Open gate is a *capture* feature; it was
approached as a *stored value* because the search began at the mode table. Decide the class from what the
feature physically is, not from what you found first.

---

## Phase 2 — Map the pipeline by layers

Write the layers down before touching anything. For video on this body:

```
sensor readout window   →  sensor register script  →  frame timing
        ↓
      ISP geometry      →  capture buffer
        ↓
   producer / YC convert  →  encoder-input channel (ch22)
        ↓
    encoder canvas      →  codec  →  file
```

Then mark **where the feature lives** and **where you are looking**. If those are different rows, you will
produce a container/content split.

How to map a layer you cannot find: follow the *data* rather than the callers. For a dimension, find where it
is **written** first (a table, a register script, a struct), not where it is **read**. Readers are everywhere
and each one is downstream.

---

## Phase 3 — Establish when the code runs

Two questions decide the mechanism, and both have burned this repo:

1. **Does it run before a mod can install a hook?**
   If yes, a hook is useless. Patch the **immediates inside it** instead — the values it writes whenever it
   does run. `sub_2C384D0` measured `GA0` (never called during recording) and is still patched successfully
   by ten `movz` immediate edits. "Doesn't run when I'm watching" and "unreachable" are different
   conclusions.

2. **Is it in section 5 (`0x028EB000..0x037A6000`)?**
   That range is reloaded from internal flash **21.5–25 s after power-on**. Anything there is a *runtime*
   patch that must be re-applied, never a build-time edit. 36 of open gate's 37 words are in section 5.

A cheap way to answer (1): hook it, count calls, record a clip, read the count. `C0`/`GA0`/`R calls 0` are
answers, not failures — they tell you to change mechanism, not to give up.

---

## Phase 4 — Pick the mechanism

| Condition | Mechanism |
|---|---|
| In APP_A, not blanked, static | build-time patch of `ffboot.bin` (+ refresh the `marble_init.bin` CRC) |
| In section 5 | runtime word table, fail-closed, re-applied on a frequent trigger |
| Runs after install, on a path we can hook | `X70_HOOK_BL` / `_B` / `_INSN` |
| Runs before install, once per mode commit | patch its immediates |
| Pure data read by many | prefer the data, not the readers — but see the width trap below |

Budget checks before you commit to a design:

- **Hook words: 64 max**, and the arena is `0x400000..0x4BC000`.
- **Menu items:** `SETUP_CATEGORY_ITEMS` ≤ `FM_MAX_ITEMS`; `builder/build_card_v8.py` has its own
  `MAX_ITEMS`; each leaf needs a free entry in `ORDINALS`; categories must cover a **prefix** of the item
  table, so extra rows are catalog-only.
- **A new category** needs a page ordinal in `CATEGORY_ORDINALS` that no stock menu can reach.

---

## Phase 5 — The build contract

Every feature lands the same way, whether it is a menu row or a sensor patch:

1. **A facts table**, one entry per write: address, stock value, patched value, what it does. Keep it in the
   source as a `static const struct` and, for anything non-trivial, as a schema'd JSON under
   `firmware/<target>/` so it can be diffed and reused.
2. **Fail-closed apply.** Every word must hold its stock value (or already its patched value) *before* any
   write. If one does not, write nothing and record which. This is the repo's existing discipline; keep it.
3. **A revert path.** OFF writes the stock values back. The camera returns to stock without a power cycle.
4. **A menu toggle, default OFF**, persisted, applied after `settings_load`.
5. **A host test that re-derives the facts from the firmware.** `tools/test_og_words.py` parses the table out
   of the `.c`, reads `xt5-431.elf`, and fails if a stock word disagrees or the hook site is not the
   instruction we claim. This catches transcription errors with no camera and no emulator.
6. **An emulator check** that exercises the new path — including stubbing any stock function the hook calls,
   so the emulator takes the real branch instead of faulting through it.
7. **A diagnostic file** the camera writes, so a failed run is one boot to diagnose.

---

## Phase 6 — The verification ladder

Each rung catches a different class of mistake. Do not skip a rung to save time; do not claim a higher rung
than you reached.

| Rung | Catches | Cannot catch |
|---|---|---|
| **Static** (IDA / ELF) | wrong address, wrong instruction, wrong table cell | whether the code runs |
| **Host test** | transcription, arithmetic, guard logic | anything runtime |
| **Emulator** | hook install, menu structure, our own logic, faults | timing, task ownership, the display path, the sensor |
| **Camera** | everything else | — |

Label every claim with its rung. `docs/` and `research/` already do this ("measured", "decompiled",
"emulator"); keep doing it. A claim without a rung is a guess.

---

## Phase 7 — Write it down

One document per feature under `research/<target>/`, with:

- the layer and mechanism, in one paragraph;
- **every attempt, and what the camera did** — including the failures, in order;
- an address reference table;
- an explicit **"do not retry"** list;
- a **limits** section: what was verified, on which body, at which mode, and what was not.

The failures are the valuable half. The next person's first question is "did anyone try X", and the answer
needs to be a measurement, not an opinion.

---

## Traps this repo has already paid for

| Trap | What happens | Rule |
|---|---|---|
| Change the geometry table's **width** | freezes the camera 1 s into recording — `sub_14E8A60`/`sub_14E8B08` have **40 call sites each** | never change width; 3:2 at width W is `W×2/3` tall |
| Hook code that runs before install | hook reports zero calls forever | patch its immediates |
| Trust a counter for "is it applied" | section-5 reload reverts behind your back | check a sentinel word |
| SD I/O on the UI/menu path | camera freezes | defer to a quiet moment; never open files on the lookup path |
| Branch into the middle of a stock function from C | stack corrupts, freeze | reimplement the whole function, or use an asm thunk that replays and returns |
| Conclude "impossible" from "not found" | weeks lost | absence of evidence is not evidence of absence — go up a layer or ask |
| Claim a container change is a feature | 3:2 file full of 16:9 content | measure **content**, not header |
| 40 MP uncached still plane | touching every pixel stalls the save | sparse or regional access only |

---

## The checklist

Before writing code:

- [ ] Searched x70view and `research/` for prior art, and asked if it exists
- [ ] Named the **class** of the feature
- [ ] Named the **layer** it lives in, and confirmed that is where I am looking
- [ ] Decided **when it runs** relative to mod install, and whether it is in section 5
- [ ] Picked the mechanism from that, not from convenience
- [ ] Checked the budget: hook words, menu items, ordinals, arena

Before claiming it works:

- [ ] Facts table with stock/patched/description per write
- [ ] Fail-closed, revertible, default OFF, persisted, re-applied if in section 5
- [ ] Host test re-derives the facts from the firmware
- [ ] Emulator exercises the new path
- [ ] Camera run recorded, with the measurement that distinguishes "worked" from "container changed"
- [ ] Written up with attempts, addresses, do-not-retry, and limits

---

## The mistake to remember

The open-gate work produced a correct, detailed model of **one branch of the call tree** — and then treated
"I cannot find it" as "it cannot be done". The feature was on the other side of a layer boundary that was
never crossed, in a tree that had a working implementation the whole time.

Accuracy in the wrong place is still wasted time. Map the whole pipeline before drilling into any part of it.
