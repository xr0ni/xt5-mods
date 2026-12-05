# Recipe pack

Film-simulation recipes for the Xcape **MY** tab picker. The build (`tools/build.sh`)
copies these into the card image at `FUJIMOD/`, and they ship in each release zip, so
they are never lost.

## Layout (mirrors the SD card)
- `RECIPES.IDX` — the catalog index, one line per recipe: `FILENAME.JSN<TAB>Display Name`.
- `RECIPES/*.JSN` — one JSON file per recipe (film simulation + tone/color/grain/WB settings,
  with `name`, `author`, and `source_url` attribution).

## On camera
The MY tab lists these by display name. Picking one **applies** it live (like turning the
dials); to keep it as a native C1–C7 bank, save it via the camera's own *Edit/Save Custom
Setting*. Recipes marked `"protected": true` are the bundled set.

## Adding a recipe
1. Add `RECIPES/<SHORTNAME>.JSN` (8.3-style name; see an existing file for the schema).
2. Add a matching `FILENAME.JSN<TAB>Display Name` line to `RECIPES.IDX`.
3. Rebuild — the pack is copied into the card image automatically.

Recipe values are mapped to X-T5 settings; attribution to the original authors
(e.g. Fuji X Weekly) is preserved in each file.
