# X-T5 4.31 stock menu: tree, SET UP and the menu-edit hook sites

Static analysis of the X-T5 4.31 update image (firmware sha256
`790d6dee…5421724e`). No camera or emulator run has loaded a menu mod on this
body yet.

## Tree

`tools/bringup/locators/menu_tree64.py` on `xt5-431`:

- node 0x38 bytes, child rows `{int key; pad; node *}` (16 bytes) ending with
  key `0x7ffffffe`, records 0x60 bytes: the X-H2S 7.30 shape
  (`lib/menu/xp5-tree`);
- roots 0 `0x186c560`, 1 `0x17e78a8`, 2 `0x1801298`; 1594 nodes;
- `menu_registry` `0x17d96f8`: 432 `{int id; node *}` rows and a null-node
  terminator; roles: SET UP 128, playback 139, button/dial 190, save data 192,
  edit quick menu 367, quick menu 4.

SET UP (`setup_menu_page` `0x1bc7340`, root 0 key 294) has six section rows,
keys 241, 163, 164, 133, 165 and 110 (ids 187..192). Section records hold the
row template `0x353` and the label resource id in the first and second
64-bit fields. SET UP > POWER MANAGEMENT (`0x1bc5e40`, id 191) has keys 0, 3,
7 and 8, as on X-H2S.

Two-choice selection leaves mostly have all-zero records; the stock renderer
draws their choices. `menu_leaf_setting_830` `0x17b3048` (setting 0x830) is
one.

## Menu routines

| X-T5 4.31 | X-H2S 7.30 | name | evidence |
|---|---|---|---|
| `0x12e4b88` | `0x1605078` | menu_registry_lookup | 17 instructions, 37 BL callers; menu open `0x293d6a4` stores its result as the cursor node |
| `0x293d58c` | `0x2d1cba0` | menu_cursor_dispatch_event | 0x624 bytes in both |
| `0x293dbb0` | `0x2d1d1c4` | ui_menu_rebuild_visible_rows | availability BL at `0x293dc90` |
| `0x293df70` | `0x2d1d5c8` | menu_cursor_change_level | 0x1dc bytes in both; unique 8-word masked match |
| `0x2bdcbfc` | `0x2fb2c94` | ui_setting_availability | `(setting, key)` |
| `0x2bc8618` | `0x2fa0e0c` | ui_apply_property_option | same helper call block `(s, r, 0, 1/3/2)` at +0x28 |
| `0x2bd5cb8` | `0x2fabd30` | ui_property_current_option | unique 7-word masked match (load/store offsets masked) |
| `0x2bd3678` | `0x2f9e348` | ui_classify_shooting_property_update | unique 8-word masked match |
| `0x1133bc8` | `0x1453ba8` | ui_menu_uses_cached_report | same entry; the setting ids it tests differ |
| `0x29316a0` | `0x2d1071c` | ui_menu_direct_child_report | return address of the BL at `0x293169c` |
| `0x113465c` | `0x145463c` | ui_setting_kind_cache_reset | same body |

Masked signatures ignore PC-relative fields and move-wide immediates; the
loose form also masks load/store and add/sub immediates.

Menu helpers in `0x113xxxx` sit about 0x31ffe0 below their X-H2S counterparts
(`0x1135948` / `0x1455930`, `0x1135018` / `0x1454ff8`).

`menu_cursor_change_level` stores the cursor node at the same three offsets as
X-H2S, with the page offset 0x718 instead of 0x8c8:

- +0x7c `0x293dfec` `str x0, [x2, #0x718]` (back through history);
- +0x134 `0x293e0a4` `str x2, [x0, #0x718]` (back through the parent);
- +0x1a0 `0x293e110` `str x4, [x2, #0x718]` (enter).

## Cursor

`menu_cursor` `0x23aa718` (BSS): node +0, ordinal +8, position +0xc, visible
count +0x1c, per-row status +0x24, saved keys per root +0xfd4, position
history +0x1944, depth +0x1a34, node history +0x1a40, active flag +0x1ab8.
X-H2S keeps depth at +0x1a9c and the active flag at +0x1b48, so
`lib/menu/node-xh2s` cursor offsets do not apply to X-T5.

## SD card result (2026-11-28)

An SD startup card carries section 4 (APP_A, `0x1101000..0x1c340e0`) from the
card; the running firmware loads the later sections from internal flash
(`firmware/x-t5/4.31/sd-stock-selector-startup.json`), so only APP_A edits
survive. The whole menu tree is APP_A data.

A data-only card moved SET UP's child and record tables into the zero run
`0x199d0e8..0x199fbc0` (no ADRP within 32 KiB below, no pointer literal) with
one extra row, opening a copy of the POWER MANAGEMENT section node with its
four stock rows. On the camera:

- with the extra row reusing POWER MANAGEMENT's key 165, the row was drawn
  below SAVE DATA SET-UP, but neither SAVE DATA SET-UP nor the new row could be
  selected: `sub_293C2C4` finds rows by key from the cursor position, then from
  the top, so a duplicate key resolves to the first row;
- with a unique key (2600; every stock SET UP key takes the default case of
  `ui_setting_availability`'s key switch, as does any key above 597) the row
  is selectable, opens the page and works.

## Limits

- The menu label lookup (X-H2S `ov48b_catalog_text`) is in an overlay that is
  not part of the static image; it is not located.
- Setting ids are numbered per body; virtual ids for mod rows must be checked
  unused on X-T5.
- Whether the SET UP tables are writable in normal mode is unknown; shadow
  copies avoid writing them.
