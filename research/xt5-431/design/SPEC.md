# Xcape Camera UI — Design Spec

Dec 2, 2026

Xcape's camera UI is a graphite-and-bone overlay set in Michroma. It uses numbered, named pages of at most 7 rows, a solid bone selection bar, and red reserved for recording. Every screen runs on MENU/OK, DISP/BACK, both dials, the joystick and Q, with no touch. Reference renders are in `png/`, exact layouts in `screens/`, values in `tokens.json`.

How the design meets each hard constraint:

| Constraint | How this design meets it |
| --- | --- |
| 1. Overlay canvas | Only filled rectangles, 1 px hairlines, text and one 5-point polygon (the selection bar's cut corner). No photos or gradients. Layout is in relative units of the screen height. |
| 2. Physical input only | Every state has a focus, a confirm (OK), a back (DISP/BACK) and a value change (rear dial or joystick ←→). See Button map. |
| 3. Every setting, live-linked | 10 tabs, named pages, at most 7 rows each, about 840 slots for about 520 rows. Five row types, each with its own look. Values are read live; OK or a dial writes the real setting. |
| 4. Takeover lifecycle | MENU/OK takes over the OSD and input; DISP/BACK on a tab's first level, or a shutter half-press, hands back. With no card in the camera, the stock Fuji UI runs. |
| 5. Readability and focus | At most 7 rows per page and no scrolling. The focused row is a solid bone bar with graphite text, which stays visible in sunlight. The breadcrumb and page counter always show where you are. |

## 1. Shooting screen

All readouts sit in two graphite strips above and below a 16:9 picture, so nothing is drawn over the image. On the 3:2 screen, those strips fill the letterbox areas. In open gate (3:2), the picture shrinks slightly to keep the strips clear, and the frame rate reads `OG`.

**Top strip, about 7% of the screen height.** Left: state (`STBY` with a hollow dot, or `REC` with a red dot) and frame rate. Center: timecode, in monospace. Right: tags for active aids (F-LOG2, FC, ZEB, PK, LUT, 2.0×), remaining time on the active card, and a battery bar with its percentage.

**Bottom strip, about 9% of the screen height.** Left: shutter, iris and ISO together as one group at the largest readout size, each with a tiny label above it. A hairline separates them from WB and Look, which are smaller; Look is dimmed. Right: two thin audio meters, CH1 and CH2.

**Recording:** the dot and the timecode turn red, and a 2 px red frame is drawn just inside the picture edge. Red is used for nothing else on any screen.

**Warnings:** amber text replaces the readout it concerns, for example the battery under 15% or card A under 5 minutes. They are never pop-ups.

| DISP level | Shows | Use |
| --- | --- | --- |
| 1 · Full | Everything above | Setting up a shot |
| 2 · Essential | State, timecode, frame rate, shutter, iris, ISO, WB; battery and card only when low | Operating while recording |
| 3 · Clean | Only the red tally frame and dot when recording, plus warnings | Judging the image |

## 2. Menu structure

The menu has 10 tabs in a left-hand column. Each tab is a set of named pages, and each page holds at most 7 rows, so nothing scrolls. With up to 12 pages per tab, there are 840 slots for about 520 rows (the 498 stock settings plus the mods), which leaves room to grow.

| Tab | What lives there | Comes from in Fuji's menu |
| --- | --- | --- |
| ★ MY | Banks C1–C7 on page 1, then up to 4 pages of favorites (Fuji's 16 My Menu slots) | MY MENU, custom settings banks |
| REC | Resolution, frame rate, codec, bit depth, media, proxy, file naming, timecode, tally | Movie image quality, TC setting, save data |
| EXPOSE | Shutter, ISO, metering, exposure compensation, ND and flicker settings, stabilization | Shooting setting, movie exposure rows |
| LOOK | Gamma and F-Log, film simulation, white balance, tone and color, noise reduction, LUTs | Image quality, movie film simulation |
| FOCUS | Focus mode, AF mode and area, tracking, MF assist, focus check, AF fine-tune | AF/MF setting |
| AUDIO | Inputs, levels, limiter, wind filter, headphones, mic jack | Audio setting |
| MONITOR | Aids for each output (LCD, EVF, HDMI), aid tuning, guides, display levels, screen brightness and color | Screen set-up, movie display rows, HDMI output |
| SETUP | Buttons and dials, power, sound, date and time, language, card format, playback options, reset, info | Set up, button/dial setting, playback menu |
| XCAPE | Every Xcape mod, the firmware and mod info page, and "Open stock Fuji menu" | New |
| STILLS | Photo-only settings: image size, quality, RAW, flash, drive, bracketing | Image quality and flash (stills); shown only in photo mode |

**Mapping rule:** the settings atlas gets three new columns: tab, page and slot. A build check fails if any atlas row has no slot, or if two rows share one. That guarantees nothing is orphaned.

**Duplicates** in Fuji's menus (for example the shooting mode, which appears in two places) get a single row in Xcape that writes the same setting.

**Rows that don't apply in the current mode** stay in place, dimmed, with the reason shown beside them (for example `SET BY ANGLE`). They are never hidden, so a row is always where you remember it.

**Page order:** within each tab, the most-used page comes first. Every page has a short name of at most 12 characters, used in the breadcrumb and the page strip.

## 3. Row look

Each row is one line: the label on the left in bone, and the current value on the right in dimmer bone, separated by a 1 px hairline. The value end of the row tells you the row's type, so you know what OK will do before you press it.

| Type | Value side (unfocused) | When focused | What OK does |
| --- | --- | --- | --- |
| TOGGLE | `ON` with a small filled square, or `OFF` dimmed | Bone bar; the square turns graphite | Flips it at once; no edit mode |
| LIST[n] | The current choice, e.g. `5600K` | Bone bar, with `‹ ›` beside the value | Opens the picker (section 4) |
| SUBMENU | A summary of what's inside plus `›`, e.g. `ZONE 3×3 ›` | Bone bar | Drills in, and the breadcrumb grows |
| ACTION | `▸` and a verb, e.g. `▸ FORMAT` | Bone bar | Runs it; destructive actions confirm first |
| BANK-EDITOR | Bank name plus a summary, e.g. `4K · 23.98 · F-LOG2 · 180°`; empty banks show `EMPTY` dimmed | Bone bar | Opens the bank's page (section 4) |
| Disabled (any type) | Value dimmed, with the reason in small monospace, e.g. `SET BY ANGLE` | Focus can land on it, but the bar is outlined, not filled | Nothing, beyond a short amber message |

The focused row is always a solid bone bar with graphite text, and its top-right corner is cut at 45°. If the renderer prefers, that's a filled rectangle with one small graphite triangle drawn over the corner. Only one row is focused at a time, and focus is never shown by color alone.

## 4. Edit interaction

Every edit follows the same rule: the rear dial or joystick ←→ changes the value, OK writes it to the camera, and DISP/BACK cancels and restores the old value. Nothing is written until OK, except toggles, which flip immediately.

**Short lists (8 choices or fewer): inline picker.** A strip opens directly under the row and lists every choice, with the current one in a bone box. Rows below it move down to make room, and the page never covers itself. Example: shutter angle 45–360°.

**Long lists (more than 8 choices): value pane.** The page's rows are replaced by the list of choices, 7 at a time, with a counter such as `3 / 12`. The breadcrumb gains the setting's name. ↑↓ or the rear dial moves through choices, and the front dial jumps a page of 7. OK writes the choice and returns you to the row; BACK returns without changing anything. Examples: white balance, film simulation, LUTs.

**Submenus.** OK drills in and the page is replaced by the submenu's own rows. The breadcrumb grows, for example `FOCUS / AREA / SIZE`. BACK climbs one level and puts focus back on the row you came from. Nesting stops at 3 levels.

**Actions.** Safe actions run on OK and show a one-line result, such as `SAVED`, for 2 seconds. Destructive actions (format, reset, clearing a bank) replace the row with an inline confirm: `CANCEL` and the action's name. Focus starts on `CANCEL`, so a double press can't trigger it.

**Bank editor (★ MY, page 1).** This page lists C1–C7. On a bank:

- **OK** opens the bank's own page, with actions LOAD, SAVE CURRENT HERE, RENAME and CLEAR, followed by the settings it stores (read-only).
- **Q** saves the current setup into the focused bank, after the inline confirm.
- **RENAME** opens a character picker: the joystick moves between characters, the rear dial changes the letter, and OK confirms.

**Favorites (★ MY, pages 2–5).** Pressing Q on any row anywhere in the menu adds it to favorites, or removes it if it's already there. An amber one-line confirmation appears.

## 5. Button map

On the shooting screen, Xcape only takes MENU/OK and DISP/BACK; every other control keeps its stock Fuji function. Inside the menu, Xcape takes every listed control. A shutter half-press always gets you out.

| Control | Shooting screen | Menu, browsing | Menu, editing a value |
| --- | --- | --- | --- |
| MENU/OK | Opens the Xcape menu at the last tab and page | Activates the row (by its type) | Writes the value |
| DISP/BACK | Cycles DISP 1 → 2 → 3 | Up one level; from a tab's top level, closes the menu | Cancels and restores the old value |
| Joystick ↑↓ | Stock (focus point) | Previous / next row, wrapping within the page | Previous / next choice in the value pane |
| Joystick ←→ | Stock (focus point) | Previous / next page; past the last page, the next tab | Changes the value in the inline picker |
| Joystick press | Stock | Same as OK | Same as OK |
| Rear dial | Stock | Previous / next row | Changes the value |
| Front dial | Stock | Previous / next tab | Jumps 7 choices in the value pane |
| Q | Stock Q menu (optional: Xcape quick-change strip, set in XCAPE) | Adds or removes the row from favorites; on a bank, saves the current setup | Nothing |
| Fn buttons | Stock assignments, plus Xcape functions assigned in SETUP (e.g. toggle false color) | Nothing | Nothing |
| Shutter half-press | Stock | Closes the menu at once | Cancels the edit and closes the menu |
| Record button | Stock | Starts recording and closes the menu | Cancels the edit, starts recording and closes the menu |

**Takeover lifecycle**

1. **Entry:** MENU/OK on the shooting screen. Xcape draws onto the OSD plane and takes the input. Live view keeps running underneath.
2. **While open:** the menu's background is graphite at 92% opacity, so the picture stays faintly visible behind it. The menu only redraws when a button is pressed.
3. **Exit** (BACK from a tab's top level, half-press, or Record): Xcape clears its OSD layer, gives input back, and the shooting screen redraws. Xcape remembers the last tab and page for next time.
4. **Sleep, power off or a card pull:** the menu is closed on wake. With no card in the camera, the camera runs 100% stock Fuji.
5. **Escape hatch:** XCAPE › OPEN STOCK MENU hands control straight to Fuji's own menu.

## 6. Theme

The theme is graphite and bone from the Xcape icon, with one font for character and one for numbers. Everything is flat: fills, 1 px hairlines and text. Exact values: `tokens.json`.

| Token | Value | Used for |
| --- | --- | --- |
| Graphite | `#0D0E0F` | Menu background (92% opacity over live view); text on the selection bar |
| Strip graphite | `#0A0B0C` | Shooting-screen strips, status strip |
| Bone | `#EDE7DC` | Primary text, the selection bar, ON squares |
| Bone 56% | `#EDE7DC` at 56% | Values, secondary readouts |
| Bone 42% | `#EDE7DC` at 42% | Small labels, unfocused tabs, disabled rows |
| Hairline | `#EDE7DC` at 9% | Row dividers, the tab column's edge |
| Rec red | `#E0473A` | REC dot, timecode while recording, tally frame. Nothing else. |
| Warn amber | `#E3A548` | Warnings and one-line messages only |

**Fonts**

- **Michroma** for all labels, tabs, breadcrumbs and readouts. It has a single weight, so hierarchy comes from size, letter spacing and color, never bold.
- **JetBrains Mono** for the timecode, counters, choice strips and reason notes, so the digits don't shift as they change.
- Both use the SIL Open Font License, so they can ship in firmware. Pre-render a glyph set at each size below. Files are in `fonts/`.

**Sizes, in u (1u = 1% of the screen height)**

| Element | Size |
| --- | --- |
| Main readouts (shutter, iris, ISO) | 2.9u |
| Breadcrumb page name | 2.7u |
| Row label and value | 1.9u |
| Tab names | 1.8u |
| Page strip and footer hints | 1.5u |
| Smallest labels (minimum) | 1.4u |
| Michroma letter spacing | 0.10–0.20 em; wider at smaller sizes |

**Spacing, in u**

| Element | Size |
| --- | --- |
| Row height (7 rows = 56u) | 8u |
| Status strip | 5.3u |
| Shooting top strip | 6.7u |
| Shooting bottom strip | 9u |
| Tab column width | 29% of the screen width |
| Page margins | 4u to 6u |

**Selection** is the bone bar with graphite text and a top-right corner cut 2.3u deep. The active tab is shown with a 2 px bone bar on its left edge and bone text, and the active page with a 2 px bone underline. Nothing animates except an optional 100 ms fade when the menu opens or closes.

## 7. Open questions for the developer

- [ ] Exact pixel size of the OSD plane on the LCD, EVF and HDMI. That sets 1u and the font sizes to pre-render. Is 1.4u legible on the EVF?
- [ ] Can the renderer draw a 5-point polygon? If not, use the fallback for the cut corner: a filled rectangle with one graphite triangle drawn over it.
- [ ] Does the OSD plane support 92% opacity over live view, or should the menu be fully opaque?
- [ ] Can Xcape intercept the shutter half-press and the Record button while the menu is open, to close it?
- [ ] Which settings show as icons in Fuji's menu? Each needs a text value, such as `F-LOG2` or `HLG`.
- [ ] The atlas currently has 498 rows. Confirm that every mod row is in it before tab, page and slot are assigned.
