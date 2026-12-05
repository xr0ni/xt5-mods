# X-T5 4.31 shooting-screen readout sources (for the Xcape HUD)

Two mechanisms. Addresses absolute (imagebase 0x40000).

## A. Menu-option reader — PROVEN, clean, no struct offsets (what the HUD uses now)
`ui_property_current_option(setting_id)` @ **0x2BD5CB8** returns the current option index of any stock setting.
Then `fm_choice_label(setting, value)` (choices.tsv) → display text. **Already wired** in `xcape.c setting_text()`.

Proven setting IDs (mechanism A):
| Readout | id | notes / formatter |
|---|---|---|
| ISO | **1940** | ui_iso_val; AUTO = distinct low index |
| White balance | **1485** | formatter sub_11429C4: 0-2 AUTO, 3 DAYLIGHT, 4 CLOUDY, 5-7 FLUO, 8 INCAND, 10-12 CUSTOM, 13 KELVIN, 14 NUM |
| WB shift R/B | — | formatter sub_1142AEC (-9..+9) |
| Movie FPS | **1570** | formatter sub_11659A4: _23_98P→"23.98P"; hs play 1595, hs rec 2184 |
| Look / gamma (F-Log/HLG) | **2088** | ui_floghlg_val: Standard/F-Log/F-Log2/HLG |
| Film sim | **1699** | name via fuji_film_name @0x11437D4; sim-set 300 |
| Shutter type (MS/ES/EFCS) | **2163** | ui_shutter_type_val |
| Photometry | **1551** | formatter photometry_enum_name @0x1142964 |
| Exposure comp | **2260** | ~33 steps |
| Movie resolution | 1558 | ui_movie_pixel_val |
| Color space | 264 | |
| Movie compress/bitrate | 2188 / 1576 | |
| HS movie mode | 2204 | |
| Shutter-speed enum formatter | — | sub_1144730: index→MODE_SHUTTER_SPEED_* ("1_60"→"1/60") |

HUD wired now: ISO 1940, WB 1485, FPS 1570, LOOK 2088 (xcape.c). TODO: add film-sim 1699, photometry 1551, exp-comp 2260 if the layout gets a slot.

## B. Live AE/driver globals — NEED ON-CAMERA PROBE (current HUD shows placeholders here)
These are the live numbers shown during AUTO and the dynamic HUD state. Offsets proven from the copy routine but the numeric scale / exact field needs a probe.
- **AE state struct** = `*(void**)0x4B8B330`. `ae_copy_display_exposure_packet` = sub_2F0FA1C @0x2F0FA1C builds the live packet from it.
  - ISO live: struct **+13560** (dword) → packet+48; AUTO flag byte **+13484** → packet+40; AUTO-resolved ISO via sub_1549F10 (table 0x2222248).
  - Live shutter (Tv / angle), live aperture: other words in the same struct — offsets TBD by probe.
- **Aperture**: fuji_lens_aperture_native @0x14DD4C4; electronic-control gates fuji_native_aperture_input_active @0x1315108. Non-electronic lens → show "F--".
- **REC state**: ui_mode byte @ **0x25F4F18** (3=REC/shooting, 4=PLAY) = shooting-vs-playback only, NOT STBY-vs-recording. The movie STBY↔REC transition flag is a separate halfword beside ui_mode (X-T20 analog 0x01bb056c); **X-T5 addr not yet pinned** — find via xrefs around fuji_native_record_prepare_metadata @0x133002C / queue sub_2B089F0 @0x2B089F0.
- **Timecode HH:MM:SS:FF**: running counter global not pinned; RTC helpers 0x13DA910/0x13DB10C. Mode enums: countup 1650, dropframe 1652 (mechanism A).
- **Battery %**: lib/battery-meter reads battery_state.measurement + battery_get_level (7=AC). X-T5 battery_state global not pinned. Telemetry strings in sub_1144AA4.
- **Card remaining**: fuji_media_state @0x11DB368, slot @0x11DB530; REC_REMAIN_COUNT_* enums near 0x11C900C; remaining-frames global needs probe.

## Probe recipe (when the camera is available)
Hook the live-view redraw, log once/frame to the binary logger @0x013397BC:
1. `p=*(u32*)0x4B8B330; log words p+13380,+13384,+13386,+13388,+13392,+13396,+13400,+13460,+13484(byte),+13556,+13560,+13564` while changing ONLY shutter, then ONLY aperture, then toggling AUTO ISO → identifies each live field.
2. Dump byte @0x25F4F18 + the halfword around it while start/stop recording → pins the STBY↔REC flag.
3. Xref MODE_USE_BATTERY_* draw → battery measurement field.
