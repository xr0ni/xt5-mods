# Xcape camera UI — handoff for Claude Code

Put this whole folder in your repo as `docs/xcape-ui/`, then paste the prompt below into Claude Code.

## What's in here

| Path | What it is | Role |
| --- | --- | --- |
| `SPEC.md` | The full design spec: shooting screen, menu structure, row types, edit flow, button map, theme | **The rules.** Behavior lives here. |
| `png/` | 12 reference renders at 1800×1200 (2× of a 900×600 screen) | **The target.** What "done" looks like. |
| `screens/` | The same 12 screens as plain HTML, with exact colors, sizes and spacing | **The measurements.** Open in a browser or read the inline styles. |
| `tokens.json` | Colors, fonts, sizes and spacing as data | Copy into code as constants. |
| `fonts/` | Michroma and JetBrains Mono (TTF, SIL Open Font License) | Ship these. Keep the OFL files beside them. |

Screens: 01–04 shooting screen (DISP 1 standby, DISP 1 recording, DISP 2, DISP 3) · 05 menu browse · 06 row types · 07 short-list edit · 08 long-list pane · 09 monitor outputs · 10 banks C1–C7 · 11 destructive confirm · 12 type and color sheet.

## Prompt to paste into Claude Code

```
Build the Xcape camera UI exactly as designed in docs/xcape-ui/.

Read these first, in this order:
1. docs/xcape-ui/SPEC.md — the rules (layout, row types, edit flow, button map, takeover lifecycle).
2. docs/xcape-ui/tokens.json — every color, font, size and spacing value. Use these constants; do not invent new values.
3. Look at every image in docs/xcape-ui/png/ — this is the visual target.
4. docs/xcape-ui/screens/*.html — the exact measurements behind each image (inline styles, in px at 900x600; 1u = 6px there).

Constraints (from the renderer): overlay on the OSD plane, 3:2, only filled rects, lines, text, simple polygons, RGBA. No images or gradients. Redraw on input only. Physical buttons only, no touch. Layout must be relative to screen height (1u = 1% of height), not hard-coded to 900x600.

Plan before coding:
- Propose the module structure (theme constants, row-type components, menu model, input state machine, shooting overlay) and the data model that links each row to a live camera setting.
- List anything in SPEC.md that our renderer or input layer can't do, and the closest fallback. Ask me before deviating.

Then build in this order, checking each against its reference before moving on:
1. Theme constants + font loading (Michroma, JetBrains Mono from docs/xcape-ui/fonts).
2. Shooting screen, DISP 1/2/3, standby and recording (png 01–04).
3. Menu shell: status strip, tab column, breadcrumb, page strip, 7-row list, footer hints (png 05).
4. Row types: TOGGLE, LIST, SUBMENU, ACTION, BANK-EDITOR, disabled (png 06, 10).
5. Editing: inline short-list picker, long-list value pane, submenu drill-in, destructive confirm (png 07, 08, 11).
6. Monitor outputs page (png 09).
7. Input state machine exactly per the Button map table in SPEC.md section 5, including takeover entry/exit.

Verification loop for every screen: render it in the desktop preview at 900x600, save a screenshot, put it side by side with the matching png/ reference, and list every visible difference (position, size, color, spacing, text). Fix and repeat until there are none. Show me the side-by-side for each screen when it matches.

Rules: graphite and bone only; red only for recording; amber only for warnings; Michroma never bold; no extra icons, borders, shadows or animation beyond SPEC.md.
```

## Tips for getting an exact match

- **Make it compare against the PNGs.** The verification loop in the prompt is what gets you a pixel match instead of "close enough". Don't let it skip.
- **Do one screen at a time.** If a screen drifts, say "compare screens/05-menu-browse.html line by line with your implementation and fix every mismatch".
- **Colors come from tokens.json only.** If you see a hex value in code that isn't in there, ask why.
- **Answer the open questions** at the end of SPEC.md (OSD pixel size, polygons, transparency) before step 1. They change sizes and fallbacks.
- **Michroma's degree sign** is small and round, so `180°` can look like `180o` at small sizes. If that bothers you on the camera, draw the degree sign as a tiny ring instead.
