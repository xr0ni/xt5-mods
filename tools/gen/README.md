# Build generators

Scripts that produce the committed `mod/xt5-setup-category/*.generated.c` sources from the
research atlas and the design fonts. Each is verified to reproduce its committed output
byte-for-byte. Run from the repo root (they locate the repo from their own path; override with
`XCAPE_ROOT=/path/to/repo`).

| Script | Produces | Reads |
|---|---|---|
| `gen_catalog.py` | `ui_catalog.generated.c` (Xcape tabs/pages/rows) | `research/xt5-431/atlas/atlas-decoded.txt` |
| `gen_choices.py` | `ui_choices.generated.c` (LIST choice labels) | `research/xt5-431/atlas/choices.tsv`, `choices-display.tsv` |
| `gen_ui_font.py` | `ui_font.generated.c`, `ui_font.h` | `research/xt5-431/design/fonts/*.ttf` (needs Pillow) |
| `gen_credits.py` | `credits_font.generated.c`, `credits_font.h` | `research/xt5-431/design/fonts/Michroma-Regular.ttf` (needs Pillow) |

Regenerate everything:

```sh
python tools/gen/gen_catalog.py
python tools/gen/gen_choices.py
python tools/gen/gen_ui_font.py
python tools/gen/gen_credits.py
```

The Xcape catalog edits (tabs/pages/rows, including the FRAME/TONE/COMPOSE pages) live in
`gen_catalog.py` — edit it, not the generated `.c`, then rerun.

## Not generated here (edit the committed source directly)

- `glyph.generated.c` / `glyph.h` — hand-maintained; the earlier `gen_glyphs.py` draft no longer
  reproduces the committed glyphs, so it was dropped to avoid clobbering them.
- `font_smooth.generated.c`, `xpp/font_smooth_indexed.generated.c` — vendored from FujiMod
  (x70view `lib/film-border`); regenerate upstream, not here.
