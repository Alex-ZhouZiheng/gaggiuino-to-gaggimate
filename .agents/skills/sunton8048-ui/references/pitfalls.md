# Sunton 8048 LVGL UI — Pitfalls & Lessons Learned

Concrete bugs encountered during the 800×480 Sunton UI implementation and their permanent fixes. Review before adding widgets, fonts, charts, modals, or release automation.

---

## 1. Fonts & Glyphs (Avoiding Tofu Boxes `□□`)

- **Audit fallback / boot-time strings, not just steady-state labels**
  - *What broke*: `standbyClock` renders `"--:--"` before NTP sync, but `font_mono_112.c` omitted hyphen `'-'` (`0x2D`), rendering `□□:□□` on real hardware boot.
  - *Rule*: Whenever subsetting a font with `lv_font_conv`, explicitly include all fallback, negative, punctuation, and unit glyphs (`0x2D` `-`, `0x2E` `.`, `0xB0` `°`, `0xB7` `·`, `0x2212` `−`, `0x2026` `…`, `0x25` `%`, `AM`/`PM` for 12h clocks).
- **Barlow figures are proportional by default**
  - *What broke*: `lv_font_conv` ignores OpenType features, so Barlow's default proportional digits made live readouts shift sideways as they changed.
  - *Fix*: `scripts/gen_sunton8048_fonts.py` freezes the `tnum` substitutions into the character map for every `font_num_*`. Use `font_num_*` for any number that updates live.
- **Lucide TTF + `lv_font_conv` crash**
  - *What broke*: Stock `lucide.ttf` fails `lv_font_conv` with `Coverage format must be 1 or 2`.
  - *Fix*: Strip OpenType layout tables (`GSUB`, `GPOS`, `GDEF`) from `lucide.ttf` before running `lv_font_conv`.
- **ESP32 Arduino macro collisions**
  - *What broke*: `WiFiType.h` defines `#define WIFI_OFF`, breaking `ui8048::icons::WIFI_OFF` on ESP32-S3 compiles (even though native `display-sim-8048` compiled cleanly).
  - *Rule*: Avoid generic macro-prone icon names (`WIFI_OFF`, `MIN`, `MAX`); use `WIFI_DISCONNECTED`, etc., and always compile `display-sunton8048-gaggiuino` alongside the simulator.

---

## 2. LVGL 8.4 Layout, Charts & Touch Ergonomics

- **Never use `LV_FLEX_ALIGN_END` on `LV_SIZE_CONTENT` flex rows**
  - *What broke*: LVGL 8.4 clips leftmost children when a content-sized flex row uses `LV_FLEX_ALIGN_END`.
  - *Fix*: Use `LV_FLEX_ALIGN_START` on `LV_SIZE_CONTENT` rows, and right-align via the parent container (`LV_FLEX_ALIGN_SPACE_BETWEEN` or a `flex_grow` spacer).
- **LVGL 8.4 API omissions**
  - `lv_obj_set_style_margin_ver()` does not exist in LVGL 8.4; use `pad_row` or explicit top/bottom properties.
- **Chart phase labels overlapping into garbled text**
  - *What broke*: Short consecutive phases (e.g., `Adaptive v3`'s `Compressing`, `Dripping`, `Pressurize`) drew fixed-width labels starting at `x + 5`, overlapping into unreadable text.
  - *Fix*: Always draw the vertical dashed phase divider line, but before drawing the label, compute `availW = min(content.x2, nextX - 6) - (x + 5)` and track `lastLabelRight`. Measure width with `lv_txt_get_width()`; truncate with Unicode ellipsis `"…"` if `>= 3` chars fit, or skip the label when `availW < 28` or `x + 5 <= lastLabelRight + 6`. Keep `MAX_PHASE_LABELS >= 8`.
- **Flatten multi-line warning strings**
  - *What broke*: `WarningManager::getLabels()` joins multiple active warnings with `'\n'`, overflowing single-line topbar pills.
  - *Fix*: Replace `"\n"` with `" · "` before setting single-line pill text.
- **Wide-range touch controls (avoiding 60-tap fatigue)**
  - *What broke*: Stepping 90 °C → 30 °C at 1 °C per tap required 60 taps.
  - *Fix*: Keep inline `−` / `+` on `LV_EVENT_SHORT_CLICKED` (`±1`) — **never** `LV_EVENT_CLICKED`, which double-fires after a long press — add `LV_EVENT_LONG_PRESSED` / `LV_EVENT_LONG_PRESSED_REPEAT` (`±5`), and make the value readout + gauge clickable to open a slider modal (`−10 / −1 / +1 / +10` + `Cancel` / `Apply`). Apply only on `Apply` so dragging never spams controller commands.
- **4.3" 800×480 landscape navigation placement & touch targets**
  - Vertical height (`480px`) is the bottleneck on 800×480 panels; keep navigation in the left rail (`68px` wide, `≥58px` button height, `26px` icons, `ext_click_area`) rather than stacking a second horizontal bar at the top.

---

## 3. Controller State, Profiles & OTA Safety

- **Mode vs. screen desync overwriting Steam temperature**
  - *What broke*: Navigating `Steam → Profiles → Load Profile / Back to Brew` switched `currentScreen` to `Brew` without calling `controller->setMode(MODE_BREW)`. Adjusting temperature on Brew called `controller->setTargetTemp()`, which switched on `mode == MODE_STEAM` and overwrote `settings.targetSteamTemp` with Brew temperature (`91 °C`).
  - *Fix*:
    1. Every navigation path returning to `Brew` (`onProfileLoadClicked`, `onWakeup`, rail click) must explicitly synchronize `controller->setMode(MODE_BREW)`.
    2. Never route per-page temperature UI through mode-dependent `getTargetTemp()`/`setTargetTemp()` without an explicit target enum: Brew owns `selectedProfile.temperature`, Steam owns `settings.targetSteamTemp`, Water owns `settings.targetWaterTemp`.
- **Target Weight / Yield unclickable when no scale is connected**
  - *What broke*: UI showed `Yield 36g` while `Controller::raiseBrewTarget()` fell back to adjusting duration when `!isVolumetricAvailable()`, making `Yield` appear frozen.
  - *Fix*: Let the Brew UI adjust `Profile::adjustVolumetricTarget()` / `adjustDuration()` directly (clamped `[1.0g, BREW_MAX_VOLUMETRIC]`) and keep `Weight | Time` switchable regardless of whether a scale is powered on, displaying `Target Weight` (`%.1fg`) and surfacing `IN` (`dose`) / `OUT` (`getTotalVolume()`) / `TIME` in the profile header.
- **Profile deletion edge cases**
  - *What broke*: Checking `listProfiles().size() > 1` counted system profiles (`flush`, `descale`), allowing deletion of the last real user profile and falling back to a utility profile.
  - *Fix*: Count only non-system profiles (`!ProfileManager::isSystemProfile(id)`) when deciding `canDeleteProfile()` and choosing a fallback before deleting an active profile. Trigger `reloadProfiles()` and invalidate the list cache right after deletion.
- **Non-blocking, thread-safe on-screen OTA**
  - Bridge UI → `WebUIPlugin` via `PluginManager` events (`ota:update:check`, `ota:update:request`, `ota:update:info`) guarded by `std::atomic` / `std::mutex`. Always call `controller->onOTAUpdate()` (safe standby, heaters off) before flashing, block `onWakeup()` while updating, and render phase + progress bar on `Standby`.

---

## 4. Build, Simulator, OTA & Release Operations

- **Never flash firmware built with the 1-byte WebUI stub**
  - `src/display/webassets/web_ui.bin` is git-ignored. Always verify it is the real ~768 KB bundle (`ls -lh src/display/webassets/web_ui.bin`) before building `display-sunton8048-gaggiuino` for OTA or releases.
- **Simulator NVS persistence during headless screenshots**
  - `sim/main.cpp` flushes `Settings::save(true)` every `2000ms`. When seeding custom profiles in `sim_data/littlefs/p/`, run the initial bootstrap for `≥2500ms` so `selectedProfile` is saved in NVS; always delete `sim_data/` after capturing screenshots.
- **Parallel SCons reliability**
  - Prefer `pio run -j 4` over unbounded `-j` when building locally to avoid occasional SCons child stalls.
- **GitHub Pages automatic release deployment**
  - Ensure the `github-pages` environment deployment branch policy allows `v*` tags (not just `main`), and keep `.github/workflows/flasher-pages.yml` on Node 24 actions (`actions/checkout@v7`, `actions/upload-pages-artifact@v5`, `actions/deploy-pages@v5`).
- **GitHub README image cache**
  - `raw.githubusercontent.com` serves images with `Cache-Control: max-age=300`. Verify updated image commits via blob SHA (`gh api .../contents/...`) rather than assuming a stale browser cache means the push failed.
