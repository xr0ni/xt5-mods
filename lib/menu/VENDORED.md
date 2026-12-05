# Vendored menu libraries (from x70view)

`xp5-tree` and `edit-shadow` are **camera-neutral** shared libraries copied from
justjake/x70view (`decomp/mods/lib/menu/`, `main`, 2026-11-30). They contain no
firmware addresses — they operate on stock menu-node pointers passed in by the mod —
so they port to our standalone build unchanged. Keep upstream attribution.

- **`xp5-tree`** — the X-Processor 5 stock menu node ABI (LP64 node 0x38 B, child rows
  16 B, records 0x60 B, end key 0x7ffffffe) plus `fm_menu_copy_bytes` / `fm_menu_row_count`
  / row-order edit. This is the same ABI our `mod/xt5-setup-category/menu.c` hand-rolls.
- **`edit-shadow`** — XP5 menu edits through shadow copies: `fm_menu_shadow_build` copies
  root→page into mod RAM (stock tree untouched), `fm_menu_shadow_append` adds rows,
  `FM_MenuShadow_choice` / `choiceCommit` is a selection list with its own rows/records
  arena and a commit, `FM_MenuShadow_attachPage` attaches a mod page. Each shadow node owns
  its own text, which removes the 12-slot text-pool aliasing our hand-rolled menu fights.

Built via our `tools/build_mod.py` lib support (`mod.json` `"libs": ["menu/edit-shadow"]`;
`edit-shadow` pulls `menu/xp5-tree`). Update by re-copying from x70view main.
