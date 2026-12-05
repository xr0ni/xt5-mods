# Firmware data — X-T5 4.31

The reverse-engineered facts about the camera's firmware that the mods are built against. These used
to live as a patch applied to an external repo; they're vendored here so this repo is the source of
truth for the data Fuji Xcape depends on.

Firmware: X-T5 4.31, `FWUP0030.DAT`, sha256 `790d6dee…5421724e`.

| File | What it is |
|---|---|
| `symbols.tsv` | The named firmware functions and data the mods call into — address, extent, a short note, and (where verified) a byte hash. One row per symbol. |
| `target.json` | The build target: which RAM regions the mods load into, the "ready to install" flag, and the syslog mitigation needed before placing code. |
| `xpp_menu_header.h` | C structs for the camera's menu nodes and records, so the mod can build menu entries the firmware understands. |
| `menu-edits.md` | Notes on the specific menu nodes we inject and why. |

`symbols.tsv` columns: `address  end  name  kind  signature  x70  confidence  source  sha256  note`.
Most entries are confirmed against the camera or matched byte-for-byte to a sibling Fuji body;
`confidence` and `note` say how sure we are and how it was established.

These are inputs to the mod compiler (see [../../docs/BUILDING.md](../../docs/BUILDING.md), Level 3).
