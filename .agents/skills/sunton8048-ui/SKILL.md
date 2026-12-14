---
name: sunton8048-ui
description: >-
  Design, implement, verify, and ship LVGL 8.4 UI changes for the Sunton
  ESP32-8048S043C 800x480 landscape touchscreen in this repository. Activate
  whenever building, modifying, debugging, screenshotting, or releasing screens,
  widgets, charts, fonts, modals, or theme tokens under
  src/display/ui/sunton8048/.
---

# Sunton 8048 (800×480) LVGL UI Runbook

Use this skill before changing any UI code in `src/display/ui/sunton8048/`. It encodes the visual rules, architecture boundaries, simulator verification loop, and real bugs hit during bring-up so they are never repeated.

## 1. Non-Negotiable Visual Rules (7 Film-Director Rules)

1. **Motivation**: Delete every gradient, shadow, blur, or animation that does not communicate state change or direct focus.
2. **No decorative eyebrows**: Never add slash/numbered headings like `// 01 — STATUS: OPTIMAL`.
3. **Real status badges only**: Never place fake breathing dots or `LIVE / VERIFIED / SYNCED` badges on static content; reserve pills for genuine warnings/errors.
4. **No leakage**: Never expose tech stack or meta copy in the UI.
5. **Direct copy**: Use plain verbs and nouns (`Brew`, `Flush`, `Check`, `Update`, `Delete`, `Apply`).
6. **Flat stratification**: Never nest cards inside cards or add colored top accent bars; stratify using whitespace, typography scale, and `1px` hairlines.
7. **Icons & themes**: Never use emojis; use uniform-stroke monochrome Lucide glyphs only. Every new widget, divider, modal, and pressed state **must** support both Dark (`#0C131A` / accent `#7FBFFF`) and Light (`#F3F6F9` / accent `#1F6FB8`) palettes via `applyThemeToWidgets()`.
8. **One hue per data series**: pressure `press` (blue, shared with the accent), water flow `flow` (green), temperature `temp` (coral), cup flow `out` (violet). Readout values stay `fg`; tie them to their curve with a short colour swatch, never by colouring the number. Warnings use `warn` (amber), Stop and pressure left in the boiler use `danger`.
9. **Type and touch**: Barlow only (`font_text_*` proportional, `font_num_*` tabular figures for anything that changes while you watch). New screens use 14 / 16 / 20 / 28 / 40 px, Regular plus SemiBold, nothing under 14 px. Primary touch targets are at least 64 px (about 7.5 mm on this panel); secondary buttons at least 44 px. Regenerate fonts with `scripts/gen_sunton8048_fonts.py`, never by hand.

## 2. Architecture & State Invariants

- **Keep upstream diff minimal**: Isolate 800×480 UI in `src/display/ui/sunton8048/` behind `-DGM_UI_LANDSCAPE_8048=1`.
- **Decouple Brew / Steam / Water temperatures**:
  - Brew reads/writes `profileManager->getSelectedProfile().temperature` (and sets `MODE_BREW` if out of sync).
  - Steam always reads/writes `settings.getTargetSteamTemp()` / `setTargetSteamTemp()`.
  - Water always reads/writes `settings.getTargetWaterTemp()` / `setTargetWaterTemp()`.
  - Never rely blindly on `controller->getTargetTemp()` / `setTargetTemp()` when the screen and `controller->mode` could differ (e.g. returning from `Profiles`).
- **Keep profile editing independent of live peripherals**: Allow adjusting `Target Weight` and switching `Weight | Time` even when no scale is connected; keep scale health gating only on volumetric brew execution.
- **Guard destructive actions**: Always confirm destructive/system actions (`Delete Profile`, `Install OTA`) with a modal; exclude system profiles (`flush`, `descale`) when checking whether another user profile remains, and switch to a non-system fallback before deleting the active profile.
- **Keep OTA off the LVGL task**: Trigger checks/updates via `PluginManager` events (`ota:update:check`, `ota:update:request`) serviced asynchronously in `WebUIPlugin::loop()` with atomic/mutex synchronization, enter safe standby (`controller->onOTAUpdate()`) before flashing, and block `onWakeup()` while updating.

## 3. Mandatory Pre-Flash Verification Checklist

Read [references/pitfalls.md](./references/pitfalls.md) for the full failure catalog (fonts, LVGL 8.4 quirks, charts, touch ergonomics, WebUI assets, and CI/Pages release rules). Before any commit or OTA:

1. **Glyph audit**: Verify every character rendered in every font—including boot/fallback strings (`--:--`, `AM`/`PM`, `°`, `·`, `−`, `…`, `%`)—exists in its generated `font_*.c`.
2. **Headless simulator verification**:
   ```bash
   source ~/.venvs/pio/bin/activate
   pio run -j 4 -e display-sim-8048
   SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software \
     .pio/build/display-sim-8048/program --screen brew --theme 0 --screenshot /tmp/check.bmp 2200
   rm -rf sim_data
   ```
   Inspect Dark **and** Light screenshots (including multi-phase profiles with tight phases like `Adaptive v3` to confirm zero label overlap).
3. **WebUI asset check before hardware builds**: Confirm `src/display/webassets/web_ui.bin` is the real ~768 KB bundle (not a 1-byte stub from `embed_webui.py --stub`).
4. **Build gate**:
   - UI-only edits: build `display-sim-8048` and `display-sunton8048-gaggiuino`.
   - Any shared code edit (`Controller`, `WebUIPlugin`, `ProfileManager`, etc.): build all environments listed in `CLAUDE.md`.
5. **Clean version stamp**: Commit before building the binary intended for OTA or `scripts/release_gaggiuino.sh` so `BUILD_GIT_VERSION` is never `-dirty`.
