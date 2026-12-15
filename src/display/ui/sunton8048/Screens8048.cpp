#include "Sunton8048UI.h"

#include <WiFi.h>
#include <cmath>
#include <cstdio>
#include <display/core/Controller.h>
#include <display/core/process/BrewProcess.h>
#include <display/core/process/Process.h>
#include <display/plugins/SmartDosePlugin.h>
#include <version.h>

#include "esp_sntp.h"

namespace {
constexpr lv_coord_t SCREEN_W = 800;
constexpr lv_coord_t SCREEN_H = 480;
constexpr lv_coord_t RAIL_W = 68;
constexpr lv_coord_t WORK_W = SCREEN_W - RAIL_W - 1; // 731
constexpr lv_coord_t TOPBAR_H = 42;
constexpr lv_coord_t CONTENT_H = SCREEN_H - TOPBAR_H - 1; // 437
constexpr lv_coord_t STEP_H = 64;              // stepper and its -/+ targets: about 7.5 mm on the 4.3" panel
constexpr lv_coord_t BREW_CHART_H_SCALE = 84;  // profile curve height with the scale strip shown
constexpr lv_coord_t BREW_CHART_H_NOSCALE = 136;
constexpr float PRESSURE_ALERT_ON = 3.0f;  // bar left in the boiler that tints the pressure gauge
constexpr float PRESSURE_ALERT_OFF = 2.7f;

void formatDuration(unsigned long ms, char *buf, size_t len) {
    const unsigned long secs = ms / 1000UL;
    snprintf(buf, len, "%lu:%02lu", secs / 60UL, secs % 60UL);
}

void formatClock(const Settings &settings, char *buf, size_t len) {
    buf[0] = '\0';
    struct tm ti{};
    if (getLocalTime(&ti, 5)) {
        strftime(buf, len, settings.isClock24hFormat() ? "%H:%M" : "%I:%M %p", &ti);
        if (!settings.isClock24hFormat() && buf[0] == '0')
            buf[0] = ' ';
    } else {
        snprintf(buf, len, "--:--");
    }
}

void styleUnderlineTab(lv_obj_t *btn, bool active, const ui8048::Palette &pal) {
    if (btn == nullptr)
        return;
    lv_obj_set_style_border_side(btn, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(btn, active ? 2 : 0, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(pal.accent), 0);
    if (lv_obj_get_child_cnt(btn) > 0) {
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(active ? pal.fg : pal.fg2), 0);
    }
}

lv_obj_t *makeUnderlineTab(lv_obj_t *parent, const char *text, const ui8048::Palette &pal) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(btn, LV_SIZE_CONTENT, 26);
    lv_obj_set_style_pad_hor(btn, 2, 0);
    lv_obj_set_style_pad_bottom(btn, 3, 0);
    lv_obj_set_ext_click_area(btn, 10);
    lv_obj_t *lbl = ui8048::makeLabel(btn, text, &font_text_14, pal.fg2);
    lv_obj_center(lbl);
    return btn;
}

// Filled stepper body; children are laid out in a row and clipped to its corners.
lv_obj_t *makeStepperBox(lv_obj_t *parent, lv_coord_t w) {
    lv_obj_t *box = ui8048::makeFlexRow(parent, w, STEP_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_clip_corner(box, true, 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    return box;
}

void styleStepperBox(lv_obj_t *box, const ui8048::Palette &pal) {
    if (box)
        lv_obj_set_style_bg_color(box, lv_color_hex(pal.bgSub), 0);
}

// Square STEP_H x STEP_H -/+ target inside a stepper box.
lv_obj_t *makeStepButton(lv_obj_t *parent, const char *symbol, const ui8048::Palette &pal) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(btn, STEP_H, STEP_H);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_t *lbl = ui8048::makeLabel(btn, symbol, &font_text_28b, pal.accent);
    lv_obj_center(lbl);
    return btn;
}

// Line colour for each shot-chart legend entry, in the order buildStatusPage creates them.
uint32_t legendColor(int i, const ui8048::Palette &pal) {
    const uint32_t colors[] = {pal.press, pal.temp, pal.temp, pal.flow, pal.out, pal.fg2, pal.press};
    return colors[i];
}

void styleStepButton(lv_obj_t *btn, const ui8048::Palette &pal) {
    if (btn == nullptr)
        return;
    lv_obj_set_style_bg_color(btn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    if (lv_obj_get_child_cnt(btn) > 0)
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(pal.accent), 0);
}
} // namespace

void Sunton8048UI::buildAllScreens() {
    dividers.clear();
    buildStandbyScreen();
    buildWelcomeScreen();
    buildWorkspaceShell();
    applyThemeToWidgets();
}

// =========================================================================
// Standby Screen (800 x 480 full screen)
// =========================================================================
void Sunton8048UI::buildStandbyScreen() {
    standbyScreen = lv_obj_create(nullptr);
    ui8048::resetContainer(standbyScreen);
    lv_obj_set_size(standbyScreen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(standbyScreen, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_bg_opa(standbyScreen, LV_OPA_COVER, 0);
    lv_obj_add_flag(standbyScreen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        standbyScreen, [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onWakeup(); },
        LV_EVENT_CLICKED, this);

    // Top row: wordmark left, icons right
    lv_obj_t *top = ui8048::makeFlexRow(standbyScreen, SCREEN_W - 76, 28, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(top, LV_ALIGN_TOP_MID, 0, 28);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_CLICKABLE);

    standbyBrand = ui8048::makeLabel(top, "GAGGIMATE", &font_num_12, pal.fg3);
    lv_obj_set_style_text_letter_space(standbyBrand, 3, 0);

    lv_obj_t *icons = ui8048::makeFlexRow(top, LV_SIZE_CONTENT, 24, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 14);
    lv_obj_clear_flag(icons, LV_OBJ_FLAG_CLICKABLE);
    standbyUpdateIcon = ui8048::makeLabel(icons, ui8048::icons::UPDATE, &font_icons_15, pal.accent);
    lv_obj_add_flag(standbyUpdateIcon, LV_OBJ_FLAG_HIDDEN);
    standbyLinkIcon = ui8048::makeLabel(icons, ui8048::icons::LINK, &font_icons_15, pal.fg3);
    standbyWifiIcon = ui8048::makeLabel(icons, ui8048::icons::WIFI_ON, &font_icons_15, pal.fg3);

    // Center: museum-grade 112px light mono clock + quiet info + conditional error
    lv_obj_t *center = ui8048::makeFlexCol(standbyScreen, SCREEN_W - 80, LV_SIZE_CONTENT, LV_FLEX_ALIGN_CENTER,
                                           LV_FLEX_ALIGN_CENTER, 14);
    lv_obj_align(center, LV_ALIGN_CENTER, 0, -6);
    lv_obj_clear_flag(center, LV_OBJ_FLAG_CLICKABLE);

    standbyClock = ui8048::makeLabel(center, "--:--", &font_num_112, pal.fg);
    standbySub = ui8048::makeLabel(center, "", &font_num_12, pal.fg2);
    standbyError = ui8048::makeLabel(center, "", &font_text_14, pal.warn);
    lv_obj_add_flag(standbyError, LV_OBJ_FLAG_HIDDEN);

    standbyOtaBar = lv_bar_create(center);
    lv_obj_set_size(standbyOtaBar, 320, 6);
    lv_bar_set_range(standbyOtaBar, 0, 100);
    lv_obj_set_style_radius(standbyOtaBar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(standbyOtaBar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(standbyOtaBar, lv_color_hex(pal.bgAct), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(standbyOtaBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(standbyOtaBar, lv_color_hex(pal.accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(standbyOtaBar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_add_flag(standbyOtaBar, LV_OBJ_FLAG_HIDDEN);

    standbyOtaDetail = ui8048::makeLabel(center, "", &font_num_12, pal.fg2);
    lv_obj_add_flag(standbyOtaDetail, LV_OBJ_FLAG_HIDDEN);

    // Bottom: whisper-quiet cue
    standbyHint = ui8048::makeLabel(standbyScreen, "Tap to wake", &font_text_12, pal.fg3);
    lv_obj_align(standbyHint, LV_ALIGN_BOTTOM_MID, 0, -28);
}

// =========================================================================
// Welcome Screen (800 x 480 full screen)
// =========================================================================
void Sunton8048UI::buildWelcomeScreen() {
    welcomeScreen = lv_obj_create(nullptr);
    ui8048::resetContainer(welcomeScreen);
    lv_obj_set_size(welcomeScreen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(welcomeScreen, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_bg_opa(welcomeScreen, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(welcomeScreen, LV_FLEX_FLOW_ROW);

    // Left: setup instructions + network details + Continue pill
    lv_obj_t *left = ui8048::makeFlexCol(welcomeScreen, 483, SCREEN_H, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(left, 38, 0);
    lv_obj_set_style_pad_ver(left, 38, 0);

    lv_obj_t *topBlock = ui8048::makeFlexCol(left, 407, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 12);
    welcomeBrand = ui8048::makeLabel(topBlock, "GAGGIMATE", &font_num_12, pal.fg3);
    lv_obj_set_style_text_letter_space(welcomeBrand, 3, 0);

    welcomeTitle = ui8048::makeLabel(topBlock, "Connect to Wi-Fi", &font_text_30b, pal.fg);
    lv_obj_set_style_pad_top(welcomeTitle, 8, 0);

    welcomeDesc = ui8048::makeLabel(topBlock, "Scan the QR code to join the setup network and open the web interface.",
                                    &font_text_14, pal.fg2);
    lv_obj_set_width(welcomeDesc, 390);
    lv_label_set_long_mode(welcomeDesc, LV_LABEL_LONG_WRAP);

    lv_obj_t *kvWrap = ui8048::makeFlexCol(topBlock, 390, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 0);
    lv_obj_set_style_pad_top(kvWrap, 14, 0);
    dividers.push_back(ui8048::makeHLine(kvWrap, 390, pal.line));

    lv_obj_t *r1 = ui8048::makeFlexRow(kvWrap, 390, 44, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    welcomeNetKey = ui8048::makeLabel(r1, "Network", &font_text_12, pal.fg2);
    welcomeNetVal = ui8048::makeLabel(r1, "GaggiMate", &font_text_14, pal.fg);
    dividers.push_back(ui8048::makeHLine(kvWrap, 390, pal.line));

    lv_obj_t *r2 = ui8048::makeFlexRow(kvWrap, 390, 44, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    welcomeUrlKey = ui8048::makeLabel(r2, "URL", &font_text_12, pal.fg2);
    welcomeUrlVal = ui8048::makeLabel(r2, "http://4.4.4.1/", &font_num_16, pal.press);

    welcomeContinueBtn =
        ui8048::makePillButton(left, 184, 48, nullptr, "Continue", &font_text_16b, ui8048::PillVariant::Accent, pal);
    lv_obj_add_event_cb(
        welcomeContinueBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onWelcomeContinue(); },
        LV_EVENT_CLICKED, this);

    dividers.push_back(ui8048::makeVLine(welcomeScreen, SCREEN_H, pal.line));

    // Right: QR code
    lv_obj_t *right = ui8048::makeFlexCol(welcomeScreen, 316, SCREEN_H, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, 14);
    welcomeQrBox = ui8048::makeBox(right, 222, 222);
    lv_obj_set_style_bg_color(welcomeQrBox, lv_color_hex(0xFFFFFF), 0); // invariant-ok: ui-theme-color QR codes scan only dark-on-white
    lv_obj_set_style_bg_opa(welcomeQrBox, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(welcomeQrBox, 10, 0);
    welcomeQr = lv_qrcode_create(welcomeQrBox, 198, lv_color_hex(0x11100F), lv_color_hex(0xFFFFFF)); // invariant-ok: ui-theme-color QR codes scan only dark-on-white
    lv_obj_center(welcomeQr);
    welcomeQrCaption = ui8048::makeLabel(right, "GaggiMate", &font_num_12, pal.fg2);
}

// =========================================================================
// Persistent Workspace Shell (Left Rail 68px + Topbar 42px + Page Stack)
// =========================================================================
void Sunton8048UI::buildWorkspaceShell() {
    workspaceScreen = lv_obj_create(nullptr);
    ui8048::resetContainer(workspaceScreen);
    lv_obj_set_size(workspaceScreen, SCREEN_W, SCREEN_H);
    lv_obj_set_style_bg_color(workspaceScreen, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_bg_opa(workspaceScreen, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(workspaceScreen, LV_FLEX_FLOW_ROW);

    // 1. Left Slim Navigation Rail (68 x 480)
    lv_obj_t *rail = ui8048::makeFlexCol(workspaceScreen, RAIL_W, SCREEN_H, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_ver(rail, 4, 0);

    struct NavDef {
        Screen8048 screen;
        const char *icon;
        const char *label;
    };
    const NavDef defs[7] = {
        {Screen8048::Brew, ui8048::icons::BREW, "Brew"},
        {Screen8048::Profiles, ui8048::icons::PROFILES, "Profiles"},
        {Screen8048::Steam, ui8048::icons::STEAM, "Steam"},
        {Screen8048::Water, ui8048::icons::WATER, "Water"},
        {Screen8048::Grind, ui8048::icons::GRIND, "Grind"},
        {Screen8048::Info, ui8048::icons::INFO, "Info"},
        {Screen8048::Standby, ui8048::icons::POWER, "Standby"},
    };

    for (int i = 0; i < 7; i++) {
        if (i == 5) {
            dividers.push_back(ui8048::makeHLine(rail, 36, pal.line));
        }
        lv_obj_t *btn = lv_btn_create(rail);
        lv_obj_remove_style_all(btn);
        lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(btn, RAIL_W, 58);
        lv_obj_set_ext_click_area(btn, 4);
        lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(btn, 3, 0);
        lv_obj_set_style_border_side(btn, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(btn, 0, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);

        lv_obj_t *ico = ui8048::makeLabel(btn, defs[i].icon, &font_icons_26, pal.fg3);
        lv_obj_t *lbl = ui8048::makeLabel(btn, defs[i].label, &font_text_14, pal.fg2);

        navItems[i] = {defs[i].screen, btn, ico, lbl};
        lv_obj_set_user_data(btn, reinterpret_cast<void *>(static_cast<uintptr_t>(defs[i].screen)));
        lv_obj_add_event_cb(
            btn,
            [](lv_event_t *e) {
                auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
                auto target = static_cast<Screen8048>(
                    reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_target(e))));
                ui->onSelectNav(target);
            },
            LV_EVENT_CLICKED, this);
    }

    dividers.push_back(ui8048::makeVLine(workspaceScreen, SCREEN_H, pal.line));

    // 2. Right Workspace Column (731 x 480)
    lv_obj_t *workCol = ui8048::makeFlexCol(workspaceScreen, WORK_W, SCREEN_H);

    // Topbar (731 x 42)
    lv_obj_t *topbar = ui8048::makeFlexRow(workCol, WORK_W, TOPBAR_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 12);
    lv_obj_set_style_pad_hor(topbar, 22, 0);

    topbarBrand = ui8048::makeLabel(topbar, "GaggiMate", &font_text_20b, pal.fg);
    lv_obj_set_style_pad_right(topbarBrand, 10, 0);
    topbarProfileLabel = ui8048::makeLabel(topbar, "", &font_text_16, pal.fg2);
    lv_label_set_long_mode(topbarProfileLabel, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(topbarProfileLabel, 180, 0);
    // Shot phase, shown while brewing: "Adaptive v3 · Extraction"
    topbarPhaseDot = ui8048::makeBox(topbar, 4, 4);
    lv_obj_set_style_radius(topbarPhaseDot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(topbarPhaseDot, lv_color_hex(pal.fg3), 0);
    lv_obj_set_style_bg_opa(topbarPhaseDot, LV_OPA_COVER, 0);
    topbarPhaseLabel = ui8048::makeLabel(topbar, "", &font_text_20b, pal.fg);
    lv_label_set_long_mode(topbarPhaseLabel, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(topbarPhaseLabel, 200, 0);
    lv_obj_add_flag(topbarPhaseDot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(topbarPhaseLabel, LV_OBJ_FLAG_HIDDEN);

    // Warning pill — hidden when no warnings are active (Rule 3)
    topbarWarnPill = ui8048::makeFlexRow(topbar, LV_SIZE_CONTENT, 24, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, 6);
    lv_obj_set_style_radius(topbarWarnPill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(topbarWarnPill, lv_color_hex(pal.warnBg), 0);
    lv_obj_set_style_bg_opa(topbarWarnPill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(topbarWarnPill, 1, 0);
    lv_obj_set_style_border_color(topbarWarnPill, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_pad_hor(topbarWarnPill, 10, 0);
    topbarWarnIcon = ui8048::makeLabel(topbarWarnPill, ui8048::icons::WARN, &font_icons_15, pal.warn);
    topbarWarnText = ui8048::makeLabel(topbarWarnPill, "", &font_text_14, pal.warn);
    lv_label_set_long_mode(topbarWarnText, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_max_width(topbarWarnText, 260, 0);
    lv_obj_add_flag(topbarWarnPill, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *tbSpacer = ui8048::makeBox(topbar, 1, 1);
    lv_obj_set_flex_grow(tbSpacer, 1);

    topbarTelemetry = ui8048::makeLabel(topbar, "", &font_num_16, pal.fg);

    topbarThemeBtn = lv_btn_create(topbar);
    lv_obj_remove_style_all(topbarThemeBtn);
    lv_obj_clear_flag(topbarThemeBtn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(topbarThemeBtn, 30, 30);
    lv_obj_set_style_radius(topbarThemeBtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(topbarThemeBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(topbarThemeBtn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(topbarThemeBtn, 8);
    topbarThemeIcon = ui8048::makeLabel(topbarThemeBtn, ui8048::icons::SUN, &font_icons_15, pal.fg2);
    lv_obj_center(topbarThemeIcon);
    lv_obj_add_event_cb(
        topbarThemeBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            const int next = ui->controller->getSettings().getThemeMode() == 1 ? 0 : 1;
            ui->onSetThemeMode(next);
        },
        LV_EVENT_CLICKED, this);

    topbarUpdateBtn = lv_btn_create(topbar);
    lv_obj_remove_style_all(topbarUpdateBtn);
    lv_obj_clear_flag(topbarUpdateBtn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(topbarUpdateBtn, 30, 30);
    lv_obj_set_style_radius(topbarUpdateBtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(topbarUpdateBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(topbarUpdateBtn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(topbarUpdateBtn, 8);
    topbarUpdateIcon = ui8048::makeLabel(topbarUpdateBtn, ui8048::icons::UPDATE, &font_icons_15, pal.accent);
    lv_obj_center(topbarUpdateIcon);
    lv_obj_add_flag(topbarUpdateBtn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        topbarUpdateBtn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onSelectNav(Screen8048::Info); },
        LV_EVENT_CLICKED, this);

    topbarLinkIcon = ui8048::makeLabel(topbar, ui8048::icons::LINK, &font_icons_15, pal.fg2);
    topbarWifiIcon = ui8048::makeLabel(topbar, ui8048::icons::WIFI_ON, &font_icons_15, pal.fg2);
    topbarClock = ui8048::makeLabel(topbar, "--:--", &font_num_16, pal.fg);

    dividers.push_back(ui8048::makeHLine(workCol, WORK_W, pal.line));

    // Content Page Stack (731 x 437)
    lv_obj_t *stack = ui8048::makeBox(workCol, WORK_W, CONTENT_H);
    buildBrewPage(stack);
    buildStatusPage(stack);
    buildProfilesPage(stack);
    buildSteamPage(stack);
    buildWaterPage(stack);
    buildGrindPage(stack);
    buildInfoPage(stack);
    buildConfirmModal(workspaceScreen);
    buildActionModal(workspaceScreen);
    buildTempModal(workspaceScreen);
}

// =========================================================================
// Brew Page (731 x 437)
// - Left 232px: boiler gauge (state + setpoint notch) over a smaller pressure gauge
// - Right 498px: profile header, IN -> OUT meta, profile curve, scale strip,
//   64px temperature / target steppers, Flush + Brew
// =========================================================================
void Sunton8048UI::buildBrewPage(lv_obj_t *parent) {
    brewPage = ui8048::makeFlexRow(parent, WORK_W, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);

    // Left gauge column (232 x 437)
    lv_obj_t *gaugeCol = ui8048::makeFlexCol(brewPage, 232, CONTENT_H, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER);
    brewBoilerGauge.create(gaugeCol, 204, 20.0f, 110.0f, "°C", "Boiler", ui8048::ArcGauge::Role::Temp, pal, true);
    lv_obj_add_flag(brewBoilerGauge.root(), LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        brewBoilerGauge.root(),
        [](lv_event_t *e) {
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->openTempModal(TempModalTarget::Brew);
        },
        LV_EVENT_CLICKED, this);
    brewPressureGauge.create(gaugeCol, 140, 0.0f, 12.0f, "bar", "Pressure", ui8048::ArcGauge::Role::Press, pal);

    dividers.push_back(ui8048::makeVLine(brewPage, CONTENT_H - 32, pal.line));

    // Right column (498 x 437)
    lv_obj_t *right = ui8048::makeFlexCol(brewPage, 498, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 4);
    lv_obj_set_style_pad_hor(right, 24, 0);
    lv_obj_set_style_pad_top(right, 8, 0);
    lv_obj_set_style_pad_bottom(right, 12, 0);
    constexpr lv_coord_t INNER_W = 498 - 48;

    // Header: profile name + Profiles (or Reset / Save New / Save once edited)
    brewProfileHeader = ui8048::makeFlexRow(right, INNER_W, 48, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 8);
    brewProfileName = ui8048::makeLabel(brewProfileHeader, "Profile", &font_text_28b, pal.fg);
    lv_label_set_long_mode(brewProfileName, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(brewProfileName, 236, 0);

    brewProfilesBtn = ui8048::makePillButton(brewProfileHeader, 116, 44, nullptr, "Profiles ›", &font_text_16b,
                                             ui8048::PillVariant::Outline, pal);
    lv_obj_set_style_radius(brewProfilesBtn.btn, 10, 0);
    lv_obj_add_event_cb(
        brewProfilesBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onSelectNav(Screen8048::Profiles); },
        LV_EVENT_CLICKED, this);

    brewDirtyRow = ui8048::makeFlexRow(brewProfileHeader, LV_SIZE_CONTENT, 44, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 6);
    brewResetBtn = ui8048::makePillButton(brewDirtyRow, 64, 44, nullptr, "Reset", &font_text_14, ui8048::PillVariant::Outline, pal);
    brewSaveNewBtn = ui8048::makePillButton(brewDirtyRow, 84, 44, nullptr, "Save New", &font_text_14, ui8048::PillVariant::Outline, pal);
    brewSaveBtn = ui8048::makePillButton(brewDirtyRow, 60, 44, nullptr, "Save", &font_text_16b, ui8048::PillVariant::Ink, pal);
    for (auto *b : {brewResetBtn.btn, brewSaveNewBtn.btn, brewSaveBtn.btn})
        lv_obj_set_style_radius(b, 10, 0);
    lv_obj_add_flag(brewDirtyRow, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        brewSaveBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->onProfileSave();
            ui->markProfileClean();
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        brewSaveNewBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->onProfileSaveAsNew();
            ui->markProfileClean();
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        brewResetBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->profileManager)
                ui->profileManager->selectProfile(ui->profileManager->getSelectedProfile().id);
            ui->markProfileClean();
        },
        LV_EVENT_CLICKED, this);

    // Meta: 18.0 g in -> 36.0 g out ............ 1 : 2
    lv_obj_t *meta = ui8048::makeFlexRow(right, INNER_W, 26, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *inOut = ui8048::makeFlexRow(meta, LV_SIZE_CONTENT, 26, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, 5);
    brewInVal = ui8048::makeLabel(inOut, "--", &font_num_20b, pal.fg);
    brewInKey = ui8048::makeLabel(inOut, "in", &font_text_14, pal.fg2);
    lv_obj_set_style_pad_bottom(brewInKey, 2, 0);
    static const lv_point_t arrowPts[] = {{0, 6}, {22, 6}, {16, 0}, {22, 6}, {16, 12}};
    lv_obj_t *arrowBox = ui8048::makeBox(inOut, 42, 20);
    brewArrow = lv_line_create(arrowBox);
    lv_line_set_points(brewArrow, arrowPts, 5);
    lv_obj_set_style_line_width(brewArrow, 2, 0);
    lv_obj_set_style_line_rounded(brewArrow, true, 0);
    lv_obj_set_style_line_color(brewArrow, lv_color_hex(pal.accent), 0);
    lv_obj_align(brewArrow, LV_ALIGN_CENTER, 0, 0);
    brewOutVal = ui8048::makeLabel(inOut, "--", &font_num_20b, pal.fg);
    brewOutKey = ui8048::makeLabel(inOut, "out", &font_text_14, pal.fg2);
    lv_obj_set_style_pad_bottom(brewOutKey, 2, 0);
    brewRatioVal = ui8048::makeLabel(meta, "", &font_num_20b, pal.fg);

    // Legend for the profile curve (pro profiles only)
    brewLegendRow = ui8048::makeFlexRow(right, INNER_W, 20, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 18);
    lv_obj_t *l1 = ui8048::makeFlexRow(brewLegendRow, LV_SIZE_CONTENT, 18, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 7);
    brewLegendPressLine = ui8048::makeBox(l1, 18, 3);
    lv_obj_set_style_bg_color(brewLegendPressLine, lv_color_hex(pal.press), 0);
    lv_obj_set_style_bg_opa(brewLegendPressLine, LV_OPA_COVER, 0);
    brewLegendPressText = ui8048::makeLabel(l1, "Pressure", &font_text_14, pal.fg2);
    lv_obj_t *l2 = ui8048::makeFlexRow(brewLegendRow, LV_SIZE_CONTENT, 18, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 7);
    brewLegendFlowLine = ui8048::makeBox(l2, 18, 3);
    lv_obj_set_style_bg_color(brewLegendFlowLine, lv_color_hex(pal.flow), 0);
    lv_obj_set_style_bg_opa(brewLegendFlowLine, LV_OPA_COVER, 0);
    brewLegendFlowText = ui8048::makeLabel(l2, "Flow", &font_text_14, pal.fg2);

    // Profile curve fills whatever height is left
    lv_obj_t *chartWrap = ui8048::makeFlexCol(right, INNER_W, LV_SIZE_CONTENT, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_flex_grow(chartWrap, 1);
    brewProfileChart.create(chartWrap, INNER_W, BREW_CHART_H_SCALE, pal);

    // Scale / SmartDose strip (hidden without a scale)
    brewScaleDivider = ui8048::makeHLine(right, INNER_W, pal.line);
    dividers.push_back(brewScaleDivider);
    brewScaleRow = ui8048::makeFlexRow(right, INNER_W, 48, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *scaleLeft = ui8048::makeFlexRow(brewScaleRow, LV_SIZE_CONTENT, 30, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 8);
    brewScaleKey = ui8048::makeLabel(scaleLeft, "Scale", &font_text_14, pal.fg2);
    brewScaleVal = ui8048::makeLabel(scaleLeft, "0.0 g", &font_num_20b, pal.fg);
    brewScaleMode = ui8048::makeLabel(scaleLeft, "", &font_text_14, pal.fg3);

    lv_obj_t *scaleRight = ui8048::makeFlexRow(brewScaleRow, LV_SIZE_CONTENT, 44, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 8);
    weightPlotBtn = ui8048::makePillButton(scaleRight, 96, 44, nullptr, plotWeight ? "Plot g: On" : "Plot g: Off",
                                           &font_text_14, plotWeight ? ui8048::PillVariant::Accent
                                                                     : ui8048::PillVariant::Outline, pal);
    lv_obj_add_event_cb(
        weightPlotBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->toggleWeightPlot(); },
        LV_EVENT_CLICKED, this);
    brewSetDoseBtn = ui8048::makePillButton(scaleRight, 88, 44, nullptr, "Set Dose", &font_text_14, ui8048::PillVariant::Outline, pal);
    lv_obj_add_event_cb(
        brewSetDoseBtn.btn,
        [](lv_event_t *e) {
            SmartDose.setDose();
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->markDirty();
        },
        LV_EVENT_CLICKED, this);
    brewTareBtn = ui8048::makePillButton(scaleRight, 76, 44, nullptr, "Tare", &font_text_16b, ui8048::PillVariant::Outline, pal);
    lv_obj_add_event_cb(
        brewTareBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onTareAll(); },
        LV_EVENT_CLICKED, this);
    for (auto *b : {weightPlotBtn.btn, brewSetDoseBtn.btn, brewTareBtn.btn})
        lv_obj_set_style_radius(b, 10, 0);

    // Stepper titles: "Brew temperature" | Weight / Time tabs
    constexpr lv_coord_t STEP_W = (INNER_W - 16) / 2;
    lv_obj_t *titles = ui8048::makeFlexRow(right, INNER_W, 28, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_END);
    lv_obj_t *tempTitleBox = ui8048::makeFlexRow(titles, STEP_W, 28, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END);
    brewTempTitle = ui8048::makeLabel(tempTitleBox, "Brew temperature", &font_text_14, pal.fg2);
    lv_obj_t *tabs = ui8048::makeFlexRow(titles, STEP_W, 28, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, 14);
    brewModeWeightTab = makeUnderlineTab(tabs, "Target weight", pal);
    brewModeTimeTab = makeUnderlineTab(tabs, "Time", pal);
    lv_obj_add_event_cb(
        brewModeWeightTab,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->profileManager == nullptr)
                return;
            Profile &prof = ui->profileManager->getSelectedProfile();
            if (!prof.isVolumetric() && !prof.phases.empty()) {
                Phase *dst = nullptr;
                for (auto &phase : prof.phases) {
                    if (phase.phase == PhaseType::PHASE_TYPE_BREW)
                        dst = &phase;
                }
                if (dst == nullptr)
                    dst = &prof.phases.back();
                Target t{};
                t.type = TargetType::TARGET_TYPE_VOLUMETRIC;
                t.operator_ = TargetOperator::GTE;
                t.value = ui->lastBrewVolumetricTarget > 1.0f ? ui->lastBrewVolumetricTarget : 36.0f;
                dst->targets.push_back(t);
                ui->pluginManager->trigger("controller:targetVolume:change", "value", prof.getTotalVolume());
                ui->markProfileDirty();
            }
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        brewModeTimeTab,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->profileManager == nullptr)
                return;
            Profile &prof = ui->profileManager->getSelectedProfile();
            if (prof.isVolumetric()) {
                const float curVol = prof.getTotalVolume();
                if (curVol >= 1.0f)
                    ui->lastBrewVolumetricTarget = curVol;
                ui->controller->onVolumetricDelete();
                ui->markProfileDirty();
            }
        },
        LV_EVENT_CLICKED, this);

    // 64px steppers: tap -/+ for 1, hold for 5; tap the temperature for the slider
    lv_obj_t *steppers = ui8048::makeFlexRow(right, INNER_W, STEP_H, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    brewTempBox = makeStepperBox(steppers, STEP_W);
    brewTempDec = makeStepButton(brewTempBox, "−", pal);
    dividers.push_back(ui8048::makeVLine(brewTempBox, STEP_H - 24, pal.line));
    brewTempBtn = lv_btn_create(brewTempBox);
    lv_obj_remove_style_all(brewTempBtn);
    lv_obj_clear_flag(brewTempBtn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_height(brewTempBtn, STEP_H);
    lv_obj_set_flex_grow(brewTempBtn, 1);
    lv_obj_set_style_bg_color(brewTempBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(brewTempBtn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    brewTempVal = ui8048::makeLabel(brewTempBtn, "93 °C", &font_num_28b, pal.fg);
    lv_obj_center(brewTempVal);
    lv_obj_add_event_cb(
        brewTempBtn,
        [](lv_event_t *e) {
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->openTempModal(TempModalTarget::Brew);
        },
        LV_EVENT_CLICKED, this);
    dividers.push_back(ui8048::makeVLine(brewTempBox, STEP_H - 24, pal.line));
    brewTempInc = makeStepButton(brewTempBox, "+", pal);

    brewTargetBox = makeStepperBox(steppers, STEP_W);
    brewTargetDec = makeStepButton(brewTargetBox, "−", pal);
    dividers.push_back(ui8048::makeVLine(brewTargetBox, STEP_H - 24, pal.line));
    lv_obj_t *tgtMid = ui8048::makeBox(brewTargetBox, 10, STEP_H);
    lv_obj_set_flex_grow(tgtMid, 1);
    brewTargetVal = ui8048::makeLabel(tgtMid, "36 g", &font_num_28b, pal.fg);
    lv_obj_center(brewTargetVal);
    dividers.push_back(ui8048::makeVLine(brewTargetBox, STEP_H - 24, pal.line));
    brewTargetInc = makeStepButton(brewTargetBox, "+", pal);

    auto stepCb = [](lv_obj_t *btn, Sunton8048UI *ui, lv_event_cb_t cb) { lv_obj_add_event_cb(btn, cb, LV_EVENT_ALL, ui); };
    stepCb(brewTempDec, this, [](lv_event_t *e) {
        auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
        const lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_SHORT_CLICKED)
            ui->adjustTempBy(TempModalTarget::Brew, -1);
        else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
            ui->adjustTempBy(TempModalTarget::Brew, -5);
    });
    stepCb(brewTempInc, this, [](lv_event_t *e) {
        auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
        const lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_SHORT_CLICKED)
            ui->adjustTempBy(TempModalTarget::Brew, 1);
        else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
            ui->adjustTempBy(TempModalTarget::Brew, 5);
    });
    stepCb(brewTargetDec, this, [](lv_event_t *e) {
        auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
        const lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_SHORT_CLICKED)
            ui->adjustBrewTargetBy(-1);
        else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
            ui->adjustBrewTargetBy(-5);
    });
    stepCb(brewTargetInc, this, [](lv_event_t *e) {
        auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
        const lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_SHORT_CLICKED)
            ui->adjustBrewTargetBy(1);
        else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
            ui->adjustBrewTargetBy(5);
    });

    // Actions: Flush (held) + Brew. Tare lives in the scale strip, away from Flush.
    lv_obj_t *actRow = ui8048::makeFlexRow(right, INNER_W, 60, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, 16);
    brewFlushBtn = ui8048::makePillButton(actRow, 120, 54, ui8048::icons::WATER, "Flush", &font_text_16b,
                                          ui8048::PillVariant::Outline, pal);
    lv_obj_set_style_radius(brewFlushBtn.btn, 12, 0);
    lv_obj_add_event_cb(
        brewFlushBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->onFlush();
            ui->touchFlushHeld = true;
        },
        LV_EVENT_PRESSED, this);

    brewStartBtn = ui8048::makePillButton(actRow, 10, 54, ui8048::icons::PLAY, "Brew", &font_text_20b,
                                          ui8048::PillVariant::Accent, pal);
    lv_obj_set_flex_grow(brewStartBtn.btn, 1);
    lv_obj_set_style_radius(brewStartBtn.btn, 12, 0);
    lv_obj_add_event_cb(
        brewStartBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->controller->activate(); },
        LV_EVENT_SHORT_CLICKED, this);
}

// =========================================================================
// Status Page (731 x 437) — Style 1 Full-Width Curve + Capsule Stop/Done
// =========================================================================
void Sunton8048UI::buildStatusPage(lv_obj_t *parent) {
    statusPage = ui8048::makeBox(parent, WORK_W, CONTENT_H);
    lv_obj_add_flag(statusPage, LV_OBJ_FLAG_HIDDEN);

    // --- Chart View ---
    statusChartContainer = ui8048::makeFlexCol(statusPage, WORK_W, CONTENT_H);

    // Readouts: Time | Weight / target + progress | Pressure | Flow
    lv_obj_t *readouts = ui8048::makeFlexRow(statusChartContainer, WORK_W, 80, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(readouts, 24, 0);

    auto makeReadout = [&](lv_coord_t w, const char *title, uint32_t swatch, lv_obj_t **outKey, lv_obj_t **outVal,
                           lv_obj_t **outUnit, lv_obj_t **outSwatch) -> lv_obj_t * {
        lv_obj_t *col = ui8048::makeFlexCol(readouts, w, 70, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, 0);
        lv_obj_t *kRow = ui8048::makeFlexRow(col, LV_SIZE_CONTENT, 18, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 6);
        if (outSwatch) {
            *outSwatch = ui8048::makeBox(kRow, 14, 3);
            lv_obj_set_style_bg_color(*outSwatch, lv_color_hex(swatch), 0);
            lv_obj_set_style_bg_opa(*outSwatch, LV_OPA_COVER, 0);
        }
        *outKey = ui8048::makeLabel(kRow, title, &font_text_14, pal.fg2);
        lv_obj_t *vRow = ui8048::makeFlexRow(col, LV_SIZE_CONTENT, 46, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, 4);
        *outVal = ui8048::makeLabel(vRow, "--", &font_num_40b, pal.fg);
        *outUnit = ui8048::makeLabel(vRow, "", &font_text_16, pal.fg2);
        lv_obj_set_style_pad_bottom(*outUnit, 6, 0);
        return col;
    };
    auto readoutDivider = [&]() {
        dividers.push_back(ui8048::makeVLine(readouts, 52, pal.line));
        lv_obj_set_style_pad_hor(dividers.back(), 0, 0);
    };
    lv_obj_t *timeUnit = nullptr;
    makeReadout(140, "Time", 0, &statusTimeKey, &statusTimerLabel, &timeUnit, nullptr);
    lv_obj_add_flag(timeUnit, LV_OBJ_FLAG_HIDDEN);
    readoutDivider();
    lv_obj_t *weightCol = makeReadout(208, "Weight", 0, &statusWeightKey, &statusYieldLabel, &statusYieldTargetLabel, nullptr);
    lv_obj_set_style_pad_left(weightCol, 20, 0);
    statusProgressTrack = ui8048::makeBox(weightCol, 160, 3);
    lv_obj_set_style_radius(statusProgressTrack, 2, 0);
    lv_obj_set_style_bg_color(statusProgressTrack, lv_color_hex(pal.line), 0);
    lv_obj_set_style_bg_opa(statusProgressTrack, LV_OPA_COVER, 0);
    statusProgressFill = ui8048::makeBox(statusProgressTrack, 0, 3);
    lv_obj_set_style_radius(statusProgressFill, 2, 0);
    lv_obj_set_style_bg_color(statusProgressFill, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_bg_opa(statusProgressFill, LV_OPA_COVER, 0);
    readoutDivider();
    lv_obj_t *pressCol = makeReadout(176, "Pressure", pal.press, &statusStatPressKey, &statusStatPressVal,
                                     &statusStatPressUnit, &statusStatPressBar);
    lv_obj_set_style_pad_left(pressCol, 20, 0);
    readoutDivider();
    lv_obj_t *flowCol = makeReadout(170, "Flow", pal.flow, &statusStatFlowKey, &statusStatFlowVal, &statusStatFlowUnit,
                                    &statusStatFlowBar);
    lv_obj_set_style_pad_left(flowCol, 20, 0);
    ui8048::setTextIfChanged(statusStatPressUnit, "bar");
    ui8048::setTextIfChanged(statusStatFlowUnit, "ml/s");

    // Full-width live chart
    lv_obj_t *chartWrap = ui8048::makeFlexCol(statusChartContainer, WORK_W, 272, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    statusShotChart.create(chartWrap, 684, 264, pal);

    dividers.push_back(ui8048::makeHLine(statusChartContainer, WORK_W, pal.line));

    // Legend + Stop/Done
    lv_obj_t *bot = ui8048::makeFlexRow(statusChartContainer, WORK_W, 82, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 16);
    lv_obj_set_style_pad_hor(bot, 24, 0);

    lv_obj_t *legend = ui8048::makeBox(bot, 460, 60);
    struct LegendDef {
        const char *text;
        bool dashed;
        lv_coord_t x;
        lv_coord_t y;
        lv_coord_t w;
    };
    // Fixed cells keep each target under its measured trace when the scale entries are hidden
    const LegendDef defs[STATUS_LEGEND_COUNT] = {
        {"Pressure", false, 0, 0, 104},     {"Boiler", false, 104, 0, 142}, {"Target T --", true, 104, 32, 142},
        {"Water flow", false, 246, 0, 112}, {"Cup flow", false, 358, 0, 102}, {"Weight", false, 246, 32, 112},
        {"Target P", true, 0, 32, 104},
    };
    for (int i = 0; i < STATUS_LEGEND_COUNT; i++) {
        statusLegendItems[i] = ui8048::makeFlexRow(legend, defs[i].w, 24, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 8);
        lv_obj_set_pos(statusLegendItems[i], defs[i].x, defs[i].y);
        lv_obj_t *mark = ui8048::makeFlexRow(statusLegendItems[i], 20, 3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 3);
        const int segs = defs[i].dashed ? 3 : 1;
        for (int k = 0; k < segs; k++) {
            lv_obj_t *seg = ui8048::makeBox(mark, defs[i].dashed ? 5 : 20, 3);
            lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(seg, lv_color_hex(legendColor(i, pal)), 0);
            statusLegendMarks[i].push_back(seg);
        }
        statusLegendTexts[i] = ui8048::makeLabel(statusLegendItems[i], defs[i].text, &font_text_16, pal.fg2);
    }

    statusActionBtn = ui8048::makePillButton(bot, 200, 56, ui8048::icons::STOP, "Stop", &font_text_20b, ui8048::PillVariant::Danger, pal);
    lv_obj_set_style_radius(statusActionBtn.btn, 12, 0);
    lv_obj_add_event_cb(
        statusActionBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->controller->isActive()) {
                ui->controller->deactivate();
            } else {
                ui->controller->deactivate();
                ui->controller->clear();
            }
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);

    // --- Progress View (Alternative when progress mode is selected in settings) ---
    statusProgContainer = ui8048::makeFlexCol(statusPage, WORK_W, CONTENT_H);
    lv_obj_add_flag(statusProgContainer, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *progBody = ui8048::makeFlexCol(statusProgContainer, WORK_W, 360, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(progBody, 28, 0);

    lv_obj_t *pHdr = ui8048::makeFlexRow(progBody, WORK_W - 56, 36, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    statusProgPhase = ui8048::makeLabel(pHdr, "Brewing", &font_text_22b, pal.fg);
    statusProgProfile = ui8048::makeLabel(pHdr, "", &font_text_14, pal.fg2);

    statusProgBar = lv_bar_create(progBody);
    lv_obj_set_size(statusProgBar, WORK_W - 56, 8);
    lv_bar_set_range(statusProgBar, 0, 100);
    lv_obj_set_style_radius(statusProgBar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(statusProgBar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(statusProgBar, lv_color_hex(pal.bgAct), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(statusProgBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(statusProgBar, lv_color_hex(pal.accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(statusProgBar, LV_OPA_COVER, LV_PART_INDICATOR);

    lv_obj_t *pGrid = ui8048::makeFlexRow(progBody, WORK_W - 56, 110, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *g1 = ui8048::makeFlexCol(pGrid, 200, 96, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, 6);
    statusProgTimeKey = ui8048::makeLabel(g1, "Time", &font_text_12, pal.fg2);
    statusProgTimeVal = ui8048::makeLabel(g1, "0:00", &font_num_48, pal.fg);

    dividers.push_back(ui8048::makeVLine(pGrid, 64, pal.line));

    lv_obj_t *g2 = ui8048::makeFlexCol(pGrid, 210, 96, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, 6);
    statusProgYieldKey = ui8048::makeLabel(g2, "Yield", &font_text_12, pal.fg2);
    statusProgYieldVal = ui8048::makeLabel(g2, "0.0g", &font_num_48, pal.fg);

    dividers.push_back(ui8048::makeVLine(pGrid, 64, pal.line));

    lv_obj_t *g3 = ui8048::makeFlexCol(pGrid, 190, 96, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, 6);
    statusProgPressKey = ui8048::makeLabel(g3, "Pressure / Flow", &font_text_12, pal.fg2);
    statusProgPressVal = ui8048::makeLabel(g3, "0.0 bar", &font_num_22b, pal.press);
    statusProgFlowVal = ui8048::makeLabel(g3, "0.0 ml/s", &font_num_22b, pal.flow);

    dividers.push_back(ui8048::makeHLine(statusProgContainer, WORK_W, pal.line));

    lv_obj_t *pFoot = ui8048::makeFlexRow(statusProgContainer, WORK_W, 76, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(pFoot, 28, 0);
    statusProgActionBtn = ui8048::makePillButton(pFoot, 184, 48, ui8048::icons::STOP, "Stop", &font_text_16b, ui8048::PillVariant::Danger, pal);
    lv_obj_add_event_cb(
        statusProgActionBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->controller->isActive()) {
                ui->controller->deactivate();
            } else {
                ui->controller->deactivate();
                ui->controller->clear();
            }
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Profiles Page (731 x 437) — Master-Detail List + Large Curve Preview
// =========================================================================
void Sunton8048UI::buildProfilesPage(lv_obj_t *parent) {
    profilesPage = ui8048::makeFlexRow(parent, WORK_W, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(profilesPage, LV_OBJ_FLAG_HIDDEN);

    // Left scrollable list (242 x 437)
    profilesList = ui8048::makeFlexCol(profilesPage, 242, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 0);
    lv_obj_add_flag(profilesList, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(profilesList, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(profilesList, LV_SCROLLBAR_MODE_AUTO);

    dividers.push_back(ui8048::makeVLine(profilesPage, CONTENT_H, pal.line));

    // Right Detail Pane (488 x 437)
    lv_obj_t *detail = ui8048::makeFlexCol(profilesPage, 488, CONTENT_H, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(detail, 24, 0);
    lv_obj_set_style_pad_ver(detail, 20, 0);

    lv_obj_t *top = ui8048::makeFlexCol(detail, 440, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 10);
    profileDetailName = ui8048::makeLabel(top, "", &font_text_22b, pal.fg);
    lv_label_set_long_mode(profileDetailName, LV_LABEL_LONG_DOT);
    lv_obj_set_width(profileDetailName, 440);

    dividers.push_back(ui8048::makeHLine(top, 440, pal.line));
    profileDetailMeta = ui8048::makeLabel(top, "", &font_num_12, pal.fg2);
    dividers.push_back(ui8048::makeHLine(top, 440, pal.line));

    profileDetailChart.create(top, 440, 206, pal);

    lv_obj_t *actRow = ui8048::makeFlexRow(detail, 440, 48, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 12);
    profileDeleteBtn = ui8048::makePillButton(actRow, 128, 48, ui8048::icons::TRASH, "Delete", &font_text_14,
                                              ui8048::PillVariant::Outline, pal);
    lv_obj_add_event_cb(
        profileDeleteBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onProfileDeleteClicked(); },
        LV_EVENT_CLICKED, this);

    profileLoadBtn = ui8048::makePillButton(actRow, 300, 48, nullptr, "Load Profile", &font_text_16b,
                                            ui8048::PillVariant::Accent, pal);
    lv_obj_set_flex_grow(profileLoadBtn.btn, 1);
    lv_obj_add_event_cb(
        profileLoadBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onProfileLoadClicked(); },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Steam Page (731 x 437)
// =========================================================================
void Sunton8048UI::buildSteamPage(lv_obj_t *parent) {
    steamPage = ui8048::makeFlexRow(parent, WORK_W, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(steamPage, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *left = ui8048::makeFlexCol(steamPage, 466, CONTENT_H, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, 14);
    steamGauge.create(left, 236, 20.0f, 160.0f, "°C", "Steam Boiler", ui8048::ArcGauge::Role::Temp, pal);
    lv_obj_add_flag(steamGauge.root(), LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        steamGauge.root(),
        [](lv_event_t *e) {
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->openTempModal(TempModalTarget::Steam);
        },
        LV_EVENT_CLICKED, this);
    steamStatusLabel = ui8048::makeLabel(left, "Heating", &font_text_12, pal.fg2);

    dividers.push_back(ui8048::makeVLine(steamPage, CONTENT_H, pal.line));

    lv_obj_t *right = ui8048::makeFlexCol(steamPage, 264, CONTENT_H, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(right, 24, 0);
    lv_obj_set_style_pad_ver(right, 28, 0);

    lv_obj_t *tGrp = ui8048::makeFlexCol(right, 216, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 16);
    steamTargetKey = ui8048::makeLabel(tGrp, "Target Temperature", &font_text_12, pal.fg2);
    lv_obj_t *sRow = ui8048::makeFlexRow(tGrp, 216, 54, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    steamDecBtn = ui8048::makeCircleStepper(sRow, 48, "−", pal, 10);

    steamTargetBtn = lv_btn_create(sRow);
    lv_obj_remove_style_all(steamTargetBtn);
    lv_obj_clear_flag(steamTargetBtn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(steamTargetBtn, 96, 48);
    lv_obj_set_style_radius(steamTargetBtn, 8, 0);
    lv_obj_set_style_border_side(steamTargetBtn, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(steamTargetBtn, 1, 0);
    lv_obj_set_style_border_color(steamTargetBtn, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_bg_color(steamTargetBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(steamTargetBtn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    steamTargetVal = ui8048::makeLabel(steamTargetBtn, "145°", &font_num_36, pal.fg);
    lv_obj_center(steamTargetVal);
    lv_obj_add_event_cb(
        steamTargetBtn,
        [](lv_event_t *e) {
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->openTempModal(TempModalTarget::Steam);
        },
        LV_EVENT_CLICKED, this);

    steamIncBtn = ui8048::makeCircleStepper(sRow, 48, "+", pal, 10);

    lv_obj_add_event_cb(
        steamDecBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            const lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_SHORT_CLICKED)
                ui->adjustTempBy(TempModalTarget::Steam, -1);
            else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
                ui->adjustTempBy(TempModalTarget::Steam, -5);
        },
        LV_EVENT_ALL, this);
    lv_obj_add_event_cb(
        steamIncBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            const lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_SHORT_CLICKED)
                ui->adjustTempBy(TempModalTarget::Steam, 1);
            else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
                ui->adjustTempBy(TempModalTarget::Steam, 5);
        },
        LV_EVENT_ALL, this);

    steamToggleBtn = ui8048::makePillButton(right, 216, 56, ui8048::icons::STEAM, "Turn Off", &font_text_16b, ui8048::PillVariant::Accent, pal);
    lv_obj_add_event_cb(
        steamToggleBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->dualBoiler) {
                ui->controller->toggleSteamHeater();
                ui->markDirty();
            }
        },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Water Page (731 x 437)
// =========================================================================
void Sunton8048UI::buildWaterPage(lv_obj_t *parent) {
    waterPage = ui8048::makeFlexRow(parent, WORK_W, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(waterPage, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *left = ui8048::makeFlexCol(waterPage, 466, CONTENT_H, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, 14);
    waterGauge.create(left, 236, 20.0f, 100.0f, "°C", "Hot Water", ui8048::ArcGauge::Role::Press, pal);
    lv_obj_add_flag(waterGauge.root(), LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        waterGauge.root(),
        [](lv_event_t *e) {
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->openTempModal(TempModalTarget::Water);
        },
        LV_EVENT_CLICKED, this);
    waterStatusLabel = ui8048::makeLabel(left, "Idle", &font_text_12, pal.fg2);

    dividers.push_back(ui8048::makeVLine(waterPage, CONTENT_H, pal.line));

    lv_obj_t *right = ui8048::makeFlexCol(waterPage, 264, CONTENT_H, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(right, 24, 0);
    lv_obj_set_style_pad_ver(right, 28, 0);

    lv_obj_t *tGrp = ui8048::makeFlexCol(right, 216, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 16);
    waterTargetKey = ui8048::makeLabel(tGrp, "Target Temperature", &font_text_12, pal.fg2);
    lv_obj_t *wRow = ui8048::makeFlexRow(tGrp, 216, 54, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    waterDecBtn = ui8048::makeCircleStepper(wRow, 48, "−", pal, 10);

    waterTargetBtn = lv_btn_create(wRow);
    lv_obj_remove_style_all(waterTargetBtn);
    lv_obj_clear_flag(waterTargetBtn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(waterTargetBtn, 96, 48);
    lv_obj_set_style_radius(waterTargetBtn, 8, 0);
    lv_obj_set_style_border_side(waterTargetBtn, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(waterTargetBtn, 1, 0);
    lv_obj_set_style_border_color(waterTargetBtn, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_bg_color(waterTargetBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(waterTargetBtn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    waterTargetVal = ui8048::makeLabel(waterTargetBtn, "88°", &font_num_36, pal.fg);
    lv_obj_center(waterTargetVal);
    lv_obj_add_event_cb(
        waterTargetBtn,
        [](lv_event_t *e) {
            static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->openTempModal(TempModalTarget::Water);
        },
        LV_EVENT_CLICKED, this);

    waterIncBtn = ui8048::makeCircleStepper(wRow, 48, "+", pal, 10);

    lv_obj_add_event_cb(
        waterDecBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            const lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_SHORT_CLICKED)
                ui->adjustTempBy(TempModalTarget::Water, -1);
            else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
                ui->adjustTempBy(TempModalTarget::Water, -5);
        },
        LV_EVENT_ALL, this);
    lv_obj_add_event_cb(
        waterIncBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            const lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_SHORT_CLICKED)
                ui->adjustTempBy(TempModalTarget::Water, 1);
            else if (code == LV_EVENT_LONG_PRESSED || code == LV_EVENT_LONG_PRESSED_REPEAT)
                ui->adjustTempBy(TempModalTarget::Water, 5);
        },
        LV_EVENT_ALL, this);

    waterActionBtn = ui8048::makePillButton(right, 216, 56, ui8048::icons::WATER, "Dispense", &font_text_16b, ui8048::PillVariant::Accent, pal);
    lv_obj_add_event_cb(
        waterActionBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (ui->dualBoiler) {
                ui->controller->toggleWaterValve();
            } else {
                ui->controller->isActive() ? ui->controller->deactivate() : ui->controller->activate();
            }
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Grind Page (731 x 437)
// =========================================================================
void Sunton8048UI::buildGrindPage(lv_obj_t *parent) {
    grindPage = ui8048::makeFlexRow(parent, WORK_W, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(grindPage, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *left = ui8048::makeFlexCol(grindPage, 466, CONTENT_H, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_hor(left, 28, 0);
    lv_obj_set_style_pad_ver(left, 24, 0);

    lv_obj_t *top = ui8048::makeFlexRow(left, 410, 26, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    grindTitle = ui8048::makeLabel(top, "Grind", &font_text_12, pal.fg2);
    lv_obj_t *gTabs = ui8048::makeFlexRow(top, LV_SIZE_CONTENT, 24, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 12);
    grindModeWeightTab = makeUnderlineTab(gTabs, "Weight", pal);
    grindModeTimeTab = makeUnderlineTab(gTabs, "Time", pal);
    lv_obj_add_event_cb(
        grindModeWeightTab,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->getSettings().setVolumetricTarget(true);
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        grindModeTimeTab,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->getSettings().setVolumetricTarget(false);
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);

    lv_obj_t *mid = ui8048::makeFlexCol(left, 410, LV_SIZE_CONTENT, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, 10);
    grindHeroVal = ui8048::makeLabel(mid, "18.0g", &font_num_72, pal.fg);
    grindScaleVal = ui8048::makeLabel(mid, "Scale 0.0 g", &font_num_12, pal.fg2);

    lv_obj_t *botWrap = ui8048::makeFlexCol(left, 410, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 14);
    dividers.push_back(ui8048::makeHLine(botWrap, 410, pal.line));
    lv_obj_t *gRow = ui8048::makeFlexRow(botWrap, 410, 52, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    grindDecBtn = ui8048::makeCircleStepper(gRow, 48, "−", pal, 10);
    grindAdjustKey = ui8048::makeLabel(gRow, "Dose", &font_text_12, pal.fg2);
    grindIncBtn = ui8048::makeCircleStepper(gRow, 48, "+", pal, 10);

    lv_obj_add_event_cb(
        grindDecBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->lowerGrindTarget();
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        grindIncBtn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->raiseGrindTarget();
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);

    dividers.push_back(ui8048::makeVLine(grindPage, CONTENT_H, pal.line));

    lv_obj_t *right = ui8048::makeFlexCol(grindPage, 264, CONTENT_H, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, 12);
    lv_obj_set_style_pad_hor(right, 24, 0);
    lv_obj_set_style_pad_ver(right, 28, 0);

    grindActionBtn = ui8048::makePillButton(right, 216, 60, ui8048::icons::GRIND, "Grind", &font_text_16b, ui8048::PillVariant::Accent, pal);
    lv_obj_add_event_cb(
        grindActionBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->controller->isGrindActive() ? ui->controller->deactivateGrind() : ui->controller->activateGrind();
            ui->markDirty();
        },
        LV_EVENT_CLICKED, this);

    grindTareBtn = ui8048::makePillButton(right, 216, 48, nullptr, "Tare", &font_text_14, ui8048::PillVariant::Outline, pal);
    lv_obj_add_event_cb(
        grindTareBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onTareAll(); },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Info Page (731 x 437)
// =========================================================================
void Sunton8048UI::buildInfoPage(lv_obj_t *parent) {
    infoPage = ui8048::makeFlexRow(parent, WORK_W, CONTENT_H, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_flag(infoPage, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *left = ui8048::makeFlexCol(infoPage, 442, CONTENT_H, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, 0);
    lv_obj_set_style_pad_hor(left, 28, 0);

    auto addRow = [&](const char *k, const lv_font_t *vFont, uint32_t vCol, lv_obj_t **outK, lv_obj_t **outV,
                      bool bottomDiv) -> lv_obj_t * {
        lv_obj_t *row = ui8048::makeFlexRow(left, 386, 40, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 12);
        *outK = ui8048::makeLabel(row, k, &font_text_12, pal.fg2);
        *outV = ui8048::makeLabel(row, "--", vFont, vCol);
        lv_label_set_long_mode(*outV, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(*outV, 280, 0);
        lv_obj_set_style_text_align(*outV, LV_TEXT_ALIGN_RIGHT, 0);
        if (bottomDiv)
            dividers.push_back(ui8048::makeHLine(left, 386, pal.line));
        return row;
    };

    addRow("Wi-Fi", &font_text_14, pal.fg, &infoWifiKey, &infoWifiVal, true);
    addRow("Web UI", &font_num_12, pal.press, &infoUrlKey, &infoUrlVal, true);
    addRow("Display", &font_num_12, pal.fg, &infoDisplayKey, &infoDisplayVal, true);
    addRow("Controller", &font_num_12, pal.fg, &infoControllerKey, &infoControllerVal, true);

    lv_obj_t *themeRow = ui8048::makeFlexRow(left, 386, 42, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 12);
    infoThemeKey = ui8048::makeLabel(themeRow, "Theme", &font_text_12, pal.fg2);
    lv_obj_t *themeTabs = ui8048::makeFlexRow(themeRow, LV_SIZE_CONTENT, 28, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 18);
    infoThemeDarkTab = makeUnderlineTab(themeTabs, "Dark", pal);
    infoThemeLightTab = makeUnderlineTab(themeTabs, "Light", pal);
    lv_obj_set_ext_click_area(infoThemeDarkTab, 10);
    lv_obj_set_ext_click_area(infoThemeLightTab, 10);
    lv_obj_add_event_cb(
        infoThemeDarkTab,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onSetThemeMode(0); },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        infoThemeLightTab,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onSetThemeMode(1); },
        LV_EVENT_CLICKED, this);
    dividers.push_back(ui8048::makeHLine(left, 386, pal.line));

    lv_obj_t *chanRow = ui8048::makeFlexRow(left, 386, 42, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 12);
    infoChannelKey = ui8048::makeLabel(chanRow, "Channel", &font_text_12, pal.fg2);
    lv_obj_t *chanTabs = ui8048::makeFlexRow(chanRow, LV_SIZE_CONTENT, 28, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 18);
    infoChannelReleaseTab = makeUnderlineTab(chanTabs, "Release", pal);
    infoChannelNightlyTab = makeUnderlineTab(chanTabs, "Nightly", pal);
    lv_obj_set_ext_click_area(infoChannelReleaseTab, 10);
    lv_obj_set_ext_click_area(infoChannelNightlyTab, 10);
    lv_obj_add_event_cb(
        infoChannelReleaseTab,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onSetOtaChannel("latest"); },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        infoChannelNightlyTab,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onSetOtaChannel("nightly"); },
        LV_EVENT_CLICKED, this);
    dividers.push_back(ui8048::makeHLine(left, 386, pal.line));

    // Firmware Update section (always accessible on screen)
    lv_obj_t *otaCol = ui8048::makeFlexCol(left, 386, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 12);
    lv_obj_set_style_pad_top(otaCol, 12, 0);

    lv_obj_t *otaHdr = ui8048::makeFlexRow(otaCol, 386, 22, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 8);
    infoUpdateKey = ui8048::makeLabel(otaHdr, "Firmware", &font_text_12, pal.fg2);
    infoUpdateVal = ui8048::makeLabel(otaHdr, "Not checked", &font_num_12, pal.fg2);
    lv_label_set_long_mode(infoUpdateVal, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(infoUpdateVal, 290, 0);

    lv_obj_t *otaBtns = ui8048::makeFlexRow(otaCol, 386, 44, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 12);
    infoCheckUpdateBtn = ui8048::makePillButton(otaBtns, 186, 44, ui8048::icons::UPDATE, "Check Updates", &font_text_14,
                                                ui8048::PillVariant::Outline, pal);
    lv_obj_set_flex_grow(infoCheckUpdateBtn.btn, 1);
    lv_obj_add_event_cb(
        infoCheckUpdateBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onOtaCheckClicked(); },
        LV_EVENT_CLICKED, this);

    infoStartUpdateBtn = ui8048::makePillButton(otaBtns, 186, 44, ui8048::icons::DOWNLOAD, "Update", &font_text_14,
                                                ui8048::PillVariant::Accent, pal);
    lv_obj_set_flex_grow(infoStartUpdateBtn.btn, 1);
    lv_obj_add_flag(infoStartUpdateBtn.btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        infoStartUpdateBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onOtaUpdateClicked(); },
        LV_EVENT_CLICKED, this);

    dividers.push_back(ui8048::makeVLine(infoPage, CONTENT_H, pal.line));

    lv_obj_t *right = ui8048::makeFlexCol(infoPage, 288, CONTENT_H, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, 14);
    infoQrBox = ui8048::makeBox(right, 204, 204);
    lv_obj_set_style_bg_color(infoQrBox, lv_color_hex(0xFFFFFF), 0); // invariant-ok: ui-theme-color QR codes scan only dark-on-white
    lv_obj_set_style_bg_opa(infoQrBox, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(infoQrBox, 10, 0);
    infoQr = lv_qrcode_create(infoQrBox, 180, lv_color_hex(0x11100F), lv_color_hex(0xFFFFFF)); // invariant-ok: ui-theme-color QR codes scan only dark-on-white
    lv_obj_center(infoQr);
    infoQrCaption = ui8048::makeLabel(right, "", &font_num_12, pal.fg2);
}

// =========================================================================
// Brew Confirm Modal Overlay (on workspaceScreen)
// =========================================================================
void Sunton8048UI::buildConfirmModal(lv_obj_t *parent) {
    confirmBackdrop = ui8048::makeBox(parent, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(confirmBackdrop, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(confirmBackdrop, 0, 0);
    lv_obj_set_style_bg_color(confirmBackdrop, lv_color_hex(0x000000), 0); // invariant-ok: ui-theme-color black scrim behind a modal in both themes
    lv_obj_set_style_bg_opa(confirmBackdrop, LV_OPA_70, 0);
    lv_obj_add_flag(confirmBackdrop, LV_OBJ_FLAG_HIDDEN);

    confirmDialog = ui8048::makeFlexCol(confirmBackdrop, 420, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 16);
    lv_obj_center(confirmDialog);
    lv_obj_set_style_bg_color(confirmDialog, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_bg_opa(confirmDialog, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(confirmDialog, 1, 0);
    lv_obj_set_style_border_color(confirmDialog, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_radius(confirmDialog, 14, 0);
    lv_obj_set_style_pad_all(confirmDialog, 24, 0);

    lv_obj_t *hdr = ui8048::makeFlexRow(confirmDialog, 372, 24, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 8);
    confirmIcon = ui8048::makeLabel(hdr, ui8048::icons::WARN, &font_icons_15, pal.warn);
    confirmTitle = ui8048::makeLabel(hdr, "Active Warnings", &font_text_16b, pal.warn);

    confirmMessage = ui8048::makeLabel(confirmDialog, "Start brew with active warnings?", &font_text_14, pal.fg2);
    lv_obj_set_width(confirmMessage, 372);
    lv_label_set_long_mode(confirmMessage, LV_LABEL_LONG_WRAP);

    lv_obj_t *btns = ui8048::makeFlexRow(confirmDialog, 372, 46, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 10);
    confirmCancelBtn = ui8048::makePillButton(btns, 180, 44, nullptr, "Cancel", &font_text_14, ui8048::PillVariant::Outline, pal);
    confirmProceedBtn = ui8048::makePillButton(btns, 180, 44, nullptr, "Brew Anyway", &font_text_14, ui8048::PillVariant::Accent, pal);

    lv_obj_add_event_cb(
        confirmCancelBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->controller->cancelBrewConfirm(); },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        confirmProceedBtn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->setBrewConfirmVisible(false);
            ui->controller->activate(true);
        },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Reusable Action Confirm Modal (Delete Profile / Install OTA)
// =========================================================================
void Sunton8048UI::buildActionModal(lv_obj_t *parent) {
    actionBackdrop = ui8048::makeBox(parent, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(actionBackdrop, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(actionBackdrop, 0, 0);
    lv_obj_set_style_bg_color(actionBackdrop, lv_color_hex(0x000000), 0); // invariant-ok: ui-theme-color black scrim behind a modal in both themes
    lv_obj_set_style_bg_opa(actionBackdrop, LV_OPA_70, 0);
    lv_obj_add_flag(actionBackdrop, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        actionBackdrop,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (lv_event_get_target(e) == ui->actionBackdrop)
                ui->closeActionModal();
        },
        LV_EVENT_CLICKED, this);

    actionDialog = ui8048::makeFlexCol(actionBackdrop, 420, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, 16);
    lv_obj_center(actionDialog);
    lv_obj_set_style_bg_color(actionDialog, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_bg_opa(actionDialog, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(actionDialog, 1, 0);
    lv_obj_set_style_border_color(actionDialog, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_radius(actionDialog, 14, 0);
    lv_obj_set_style_pad_all(actionDialog, 24, 0);

    lv_obj_t *hdr = ui8048::makeFlexRow(actionDialog, 372, 24, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 8);
    actionIcon = ui8048::makeLabel(hdr, ui8048::icons::TRASH, &font_icons_15, pal.danger);
    actionTitle = ui8048::makeLabel(hdr, "Delete Profile", &font_text_16b, pal.fg);

    actionMessage = ui8048::makeLabel(actionDialog, "", &font_text_14, pal.fg2);
    lv_obj_set_width(actionMessage, 372);
    lv_label_set_long_mode(actionMessage, LV_LABEL_LONG_WRAP);

    lv_obj_t *btns = ui8048::makeFlexRow(actionDialog, 372, 46, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 10);
    actionCancelBtn = ui8048::makePillButton(btns, 180, 44, nullptr, "Cancel", &font_text_14, ui8048::PillVariant::Outline, pal);
    actionConfirmBtn = ui8048::makePillButton(btns, 180, 44, nullptr, "Delete", &font_text_14, ui8048::PillVariant::Danger, pal);

    lv_obj_add_event_cb(
        actionCancelBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->closeActionModal(); },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        actionConfirmBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->onActionModalConfirmed(); },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Quick Temperature Modal (Slider + ±10 / ±1 precision steps)
// =========================================================================
void Sunton8048UI::buildTempModal(lv_obj_t *parent) {
    tempBackdrop = ui8048::makeBox(parent, SCREEN_W, SCREEN_H);
    lv_obj_add_flag(tempBackdrop, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(tempBackdrop, 0, 0);
    lv_obj_set_style_bg_color(tempBackdrop, lv_color_hex(0x000000), 0); // invariant-ok: ui-theme-color black scrim behind a modal in both themes
    lv_obj_set_style_bg_opa(tempBackdrop, LV_OPA_70, 0);
    lv_obj_add_flag(tempBackdrop, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        tempBackdrop,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            if (lv_event_get_target(e) == ui->tempBackdrop)
                ui->closeTempModal();
        },
        LV_EVENT_CLICKED, this);

    tempDialog = ui8048::makeFlexCol(tempBackdrop, 440, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 14);
    lv_obj_center(tempDialog);
    lv_obj_set_style_bg_color(tempDialog, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_bg_opa(tempDialog, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tempDialog, 1, 0);
    lv_obj_set_style_border_color(tempDialog, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_radius(tempDialog, 14, 0);
    lv_obj_set_style_pad_all(tempDialog, 24, 0);

    lv_obj_t *hdr = ui8048::makeFlexRow(tempDialog, 392, 22, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    tempTitle = ui8048::makeLabel(hdr, "Target Temperature", &font_text_16b, pal.fg);
    tempCurrentLbl = ui8048::makeLabel(hdr, "", &font_num_12, pal.fg2);

    tempValueLbl = ui8048::makeLabel(tempDialog, "93°C", &font_num_48, pal.fg);

    lv_obj_t *sliderBlock = ui8048::makeFlexCol(tempDialog, 392, LV_SIZE_CONTENT, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, 10);
    lv_obj_set_style_pad_top(sliderBlock, 4, 0);

    tempSlider = lv_slider_create(sliderBlock);
    lv_obj_set_size(tempSlider, 368, 10);
    lv_slider_set_range(tempSlider, 0, 110);
    lv_slider_set_value(tempSlider, 93, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(tempSlider, 16);
    lv_obj_set_style_radius(tempSlider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(tempSlider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(tempSlider, lv_color_hex(pal.bgAct), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(tempSlider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(tempSlider, lv_color_hex(pal.accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(tempSlider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(tempSlider, lv_color_hex(pal.fg), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(tempSlider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_border_width(tempSlider, 2, LV_PART_KNOB);
    lv_obj_set_style_border_color(tempSlider, lv_color_hex(pal.accent), LV_PART_KNOB);
    lv_obj_set_style_pad_all(tempSlider, 8, LV_PART_KNOB);
    lv_obj_add_event_cb(
        tempSlider,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->setTempModalValue(static_cast<int>(lv_slider_get_value(ui->tempSlider)));
        },
        LV_EVENT_VALUE_CHANGED, this);

    lv_obj_t *mmRow = ui8048::makeFlexRow(sliderBlock, 392, 16, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER);
    tempMinLbl = ui8048::makeLabel(mmRow, "0°C", &font_num_12, pal.fg3);
    tempMaxLbl = ui8048::makeLabel(mmRow, "110°C", &font_num_12, pal.fg3);

    lv_obj_t *stepRow = ui8048::makeFlexRow(tempDialog, 392, 42, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 8);
    tempDec10Btn = ui8048::makePillButton(stepRow, 90, 40, nullptr, "−10", &font_num_16, ui8048::PillVariant::Outline, pal);
    tempDec1Btn = ui8048::makePillButton(stepRow, 90, 40, nullptr, "−1", &font_num_16, ui8048::PillVariant::Outline, pal);
    tempInc1Btn = ui8048::makePillButton(stepRow, 90, 40, nullptr, "+1", &font_num_16, ui8048::PillVariant::Outline, pal);
    tempInc10Btn = ui8048::makePillButton(stepRow, 90, 40, nullptr, "+10", &font_num_16, ui8048::PillVariant::Outline, pal);

    lv_obj_add_event_cb(
        tempDec10Btn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->setTempModalValue(ui->tempModalValue - 10);
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        tempDec1Btn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->setTempModalValue(ui->tempModalValue - 1);
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        tempInc1Btn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->setTempModalValue(ui->tempModalValue + 1);
        },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        tempInc10Btn.btn,
        [](lv_event_t *e) {
            auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
            ui->setTempModalValue(ui->tempModalValue + 10);
        },
        LV_EVENT_CLICKED, this);

    dividers.push_back(ui8048::makeHLine(tempDialog, 392, pal.line));

    lv_obj_t *btns = ui8048::makeFlexRow(tempDialog, 392, 46, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, 12);
    tempCancelBtn = ui8048::makePillButton(btns, 190, 44, nullptr, "Cancel", &font_text_14, ui8048::PillVariant::Outline, pal);
    tempApplyBtn = ui8048::makePillButton(btns, 190, 44, nullptr, "Apply", &font_text_14, ui8048::PillVariant::Accent, pal);

    lv_obj_add_event_cb(
        tempCancelBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->closeTempModal(); },
        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(
        tempApplyBtn.btn,
        [](lv_event_t *e) { static_cast<Sunton8048UI *>(lv_event_get_user_data(e))->applyTempModal(); },
        LV_EVENT_CLICKED, this);
}

// =========================================================================
// Live Theme Re-Application (Dark / Light)
// =========================================================================
void Sunton8048UI::applyThemeToWidgets() {
    auto bgColor = lv_color_hex(pal.bg);
    for (lv_obj_t *scr : {standbyScreen, welcomeScreen, workspaceScreen}) {
        if (scr)
            lv_obj_set_style_bg_color(scr, bgColor, 0);
    }
    for (lv_obj_t *div : dividers) {
        if (div)
            lv_obj_set_style_bg_color(div, lv_color_hex(pal.line), 0);
    }

    // Standby
    lv_obj_set_style_text_color(standbyBrand, lv_color_hex(pal.fg3), 0);
    lv_obj_set_style_text_color(standbyClock, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(standbySub, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(standbyError, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_bg_color(standbyOtaBar, lv_color_hex(pal.bgAct), LV_PART_MAIN);
    lv_obj_set_style_bg_color(standbyOtaBar, lv_color_hex(pal.accent), LV_PART_INDICATOR);
    lv_obj_set_style_text_color(standbyOtaDetail, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(standbyHint, lv_color_hex(pal.fg3), 0);

    // Welcome
    lv_obj_set_style_text_color(welcomeBrand, lv_color_hex(pal.fg3), 0);
    lv_obj_set_style_text_color(welcomeTitle, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(welcomeDesc, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(welcomeNetKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(welcomeNetVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(welcomeUrlKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(welcomeUrlVal, lv_color_hex(pal.press), 0);
    lv_obj_set_style_text_color(welcomeQrCaption, lv_color_hex(pal.fg2), 0);
    ui8048::applyPillStyle(welcomeContinueBtn, pal);

    // Rail & Topbar
    for (int i = 0; i < 7; i++) {
        if (navItems[i].btn)
            lv_obj_set_style_bg_color(navItems[i].btn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    }
    lv_obj_set_style_text_color(topbarBrand, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(topbarProfileLabel, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_bg_color(topbarPhaseDot, lv_color_hex(pal.fg3), 0);
    lv_obj_set_style_text_color(topbarPhaseLabel, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_bg_color(topbarWarnPill, lv_color_hex(pal.warnBg), 0);
    lv_obj_set_style_border_color(topbarWarnPill, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_text_color(topbarWarnIcon, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_text_color(topbarWarnText, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_text_color(topbarTelemetry, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_bg_color(topbarThemeBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(topbarThemeIcon, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_bg_color(topbarUpdateBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(topbarUpdateIcon, lv_color_hex(pal.accent), 0);
    lv_obj_set_style_text_color(topbarClock, lv_color_hex(pal.fg), 0);

    // Brew
    brewBoilerGauge.applyTheme(pal);
    brewPressureGauge.applyTheme(pal);
    brewProfileChart.applyTheme(pal);
    lv_obj_set_style_text_color(brewProfileName, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(brewInKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(brewInVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_line_color(brewArrow, lv_color_hex(pal.accent), 0);
    lv_obj_set_style_text_color(brewOutKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(brewOutVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(brewRatioVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_bg_color(brewLegendPressLine, lv_color_hex(pal.press), 0);
    lv_obj_set_style_text_color(brewLegendPressText, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_bg_color(brewLegendFlowLine, lv_color_hex(pal.flow), 0);
    lv_obj_set_style_text_color(brewLegendFlowText, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(brewScaleKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(brewScaleVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(brewScaleMode, lv_color_hex(pal.fg3), 0);
    lv_obj_set_style_text_color(brewTempTitle, lv_color_hex(pal.fg2), 0);
    styleStepperBox(brewTempBox, pal);
    styleStepperBox(brewTargetBox, pal);
    styleStepButton(brewTempDec, pal);
    styleStepButton(brewTempInc, pal);
    styleStepButton(brewTargetDec, pal);
    styleStepButton(brewTargetInc, pal);
    lv_obj_set_style_bg_color(brewTempBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(brewTempVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(brewTargetVal, lv_color_hex(pal.fg), 0);
    ui8048::applyPillStyle(brewProfilesBtn, pal);
    if (brewProfilesBtn.label)
        lv_obj_set_style_text_color(brewProfilesBtn.label, lv_color_hex(pal.accent), 0);
    ui8048::applyPillStyle(brewSetDoseBtn, pal);
    ui8048::applyPillStyle(weightPlotBtn, pal);
    ui8048::applyPillStyle(brewTareBtn, pal);
    ui8048::applyPillStyle(brewSaveBtn, pal);
    ui8048::applyPillStyle(brewSaveNewBtn, pal);
    ui8048::applyPillStyle(brewResetBtn, pal);
    ui8048::applyPillStyle(brewFlushBtn, pal);
    ui8048::applyPillStyle(brewStartBtn, pal);

    // Status
    statusShotChart.applyTheme(pal);
    lv_obj_set_style_text_color(statusTimeKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusTimerLabel, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusWeightKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusYieldLabel, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusYieldTargetLabel, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_bg_color(statusProgressTrack, lv_color_hex(pal.line), 0);
    lv_obj_set_style_bg_color(statusProgressFill, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_bg_color(statusStatPressBar, lv_color_hex(pal.press), 0);
    lv_obj_set_style_text_color(statusStatPressKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusStatPressVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusStatPressUnit, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_bg_color(statusStatFlowBar, lv_color_hex(pal.flow), 0);
    lv_obj_set_style_text_color(statusStatFlowKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusStatFlowVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusStatFlowUnit, lv_color_hex(pal.fg2), 0);
    for (int i = 0; i < STATUS_LEGEND_COUNT; i++) {
        lv_obj_set_style_text_color(statusLegendTexts[i], lv_color_hex(pal.fg2), 0);
        for (lv_obj_t *seg : statusLegendMarks[i])
            lv_obj_set_style_bg_color(seg, lv_color_hex(legendColor(i, pal)), 0);
    }
    ui8048::applyPillStyle(statusActionBtn, pal);

    lv_obj_set_style_text_color(statusProgPhase, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusProgProfile, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_bg_color(statusProgBar, lv_color_hex(pal.bgAct), LV_PART_MAIN);
    lv_obj_set_style_bg_color(statusProgBar, lv_color_hex(pal.accent), LV_PART_INDICATOR);
    lv_obj_set_style_text_color(statusProgTimeKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusProgTimeVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusProgYieldKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusProgYieldVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(statusProgPressKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(statusProgPressVal, lv_color_hex(pal.press), 0);
    lv_obj_set_style_text_color(statusProgFlowVal, lv_color_hex(pal.flow), 0);
    ui8048::applyPillStyle(statusProgActionBtn, pal);

    // Profiles
    profileDetailChart.applyTheme(pal);
    lv_obj_set_style_text_color(profileDetailName, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(profileDetailMeta, lv_color_hex(pal.fg2), 0);
    ui8048::applyPillStyle(profileDeleteBtn, pal);
    ui8048::applyPillStyle(profileLoadBtn, pal);
    renderedProfilesGen = -1; // force list restyle

    // Steam / Water / Grind
    steamGauge.applyTheme(pal);
    lv_obj_set_style_text_color(steamStatusLabel, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(steamTargetKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_border_color(steamTargetBtn, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_bg_color(steamTargetBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(steamTargetVal, lv_color_hex(pal.fg), 0);
    ui8048::styleCircleStepper(steamDecBtn, pal);
    ui8048::styleCircleStepper(steamIncBtn, pal);
    ui8048::applyPillStyle(steamToggleBtn, pal);

    waterGauge.applyTheme(pal);
    lv_obj_set_style_text_color(waterStatusLabel, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(waterTargetKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_border_color(waterTargetBtn, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_bg_color(waterTargetBtn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(waterTargetVal, lv_color_hex(pal.fg), 0);
    ui8048::styleCircleStepper(waterDecBtn, pal);
    ui8048::styleCircleStepper(waterIncBtn, pal);
    ui8048::applyPillStyle(waterActionBtn, pal);

    lv_obj_set_style_text_color(grindTitle, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(grindHeroVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(grindScaleVal, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(grindAdjustKey, lv_color_hex(pal.fg2), 0);
    ui8048::styleCircleStepper(grindDecBtn, pal);
    ui8048::styleCircleStepper(grindIncBtn, pal);
    ui8048::applyPillStyle(grindActionBtn, pal);
    ui8048::applyPillStyle(grindTareBtn, pal);

    // Info
    lv_obj_set_style_text_color(infoWifiKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(infoWifiVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(infoUrlKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(infoUrlVal, lv_color_hex(pal.press), 0);
    lv_obj_set_style_text_color(infoDisplayKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(infoDisplayVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(infoControllerKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(infoControllerVal, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(infoThemeKey, lv_color_hex(pal.fg2), 0);
    const bool isLight = currentThemeMode == 1;
    styleUnderlineTab(infoThemeDarkTab, !isLight, pal);
    styleUnderlineTab(infoThemeLightTab, isLight, pal);
    lv_obj_set_style_text_color(infoChannelKey, lv_color_hex(pal.fg2), 0);
    const bool isRelease = controller ? (controller->getSettings().getOTAChannel() == "latest") : true;
    styleUnderlineTab(infoChannelReleaseTab, isRelease, pal);
    styleUnderlineTab(infoChannelNightlyTab, !isRelease, pal);
    lv_obj_set_style_text_color(infoUpdateKey, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(infoUpdateVal, lv_color_hex(updateAvailable ? pal.accent : pal.fg2), 0);
    ui8048::applyPillStyle(infoCheckUpdateBtn, pal);
    ui8048::applyPillStyle(infoStartUpdateBtn, pal);
    lv_obj_set_style_text_color(infoQrCaption, lv_color_hex(pal.fg2), 0);

    // Confirm Modal
    lv_obj_set_style_bg_color(confirmDialog, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_border_color(confirmDialog, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_text_color(confirmIcon, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_text_color(confirmTitle, lv_color_hex(pal.warn), 0);
    lv_obj_set_style_text_color(confirmMessage, lv_color_hex(pal.fg2), 0);
    ui8048::applyPillStyle(confirmCancelBtn, pal);
    ui8048::applyPillStyle(confirmProceedBtn, pal);

    // Action Confirm Modal
    lv_obj_set_style_bg_color(actionDialog, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_border_color(actionDialog, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_text_color(actionTitle, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(actionMessage, lv_color_hex(pal.fg2), 0);
    ui8048::applyPillStyle(actionCancelBtn, pal);
    ui8048::applyPillStyle(actionConfirmBtn, pal);

    // Quick Temp Modal
    lv_obj_set_style_bg_color(tempDialog, lv_color_hex(pal.bg), 0);
    lv_obj_set_style_border_color(tempDialog, lv_color_hex(pal.lineStrong), 0);
    lv_obj_set_style_text_color(tempTitle, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_text_color(tempCurrentLbl, lv_color_hex(pal.fg2), 0);
    lv_obj_set_style_text_color(tempValueLbl, lv_color_hex(pal.fg), 0);
    lv_obj_set_style_bg_color(tempSlider, lv_color_hex(pal.bgAct), LV_PART_MAIN);
    lv_obj_set_style_bg_color(tempSlider, lv_color_hex(pal.accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(tempSlider, lv_color_hex(pal.fg), LV_PART_KNOB);
    lv_obj_set_style_border_color(tempSlider, lv_color_hex(pal.accent), LV_PART_KNOB);
    lv_obj_set_style_text_color(tempMinLbl, lv_color_hex(pal.fg3), 0);
    lv_obj_set_style_text_color(tempMaxLbl, lv_color_hex(pal.fg3), 0);
    ui8048::applyPillStyle(tempDec10Btn, pal);
    ui8048::applyPillStyle(tempDec1Btn, pal);
    ui8048::applyPillStyle(tempInc1Btn, pal);
    ui8048::applyPillStyle(tempInc10Btn, pal);
    ui8048::applyPillStyle(tempCancelBtn, pal);
    ui8048::applyPillStyle(tempApplyBtn, pal);
}

// =========================================================================
// Screen State Updaters
// =========================================================================
void Sunton8048UI::updateTopbarAndRail() {
    const bool shotRunning = currentScreen == Screen8048::Status && controller->isActive();
    // Left Rail active indicator & Grind visibility
    for (int i = 0; i < 7; i++) {
        NavItem &it = navItems[i];
        if (it.screen == Screen8048::Grind) {
            if (grindAvailable)
                lv_obj_clear_flag(it.btn, LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(it.btn, LV_OBJ_FLAG_HIDDEN);
        }
        const bool active =
            (it.screen == Screen8048::Brew) ? (currentScreen == Screen8048::Brew || currentScreen == Screen8048::Status)
                                           : (currentScreen == it.screen);
        lv_obj_set_style_border_width(it.btn, active ? 3 : 0, 0);
        lv_obj_set_style_border_color(it.btn, lv_color_hex(pal.accent), 0);
        lv_obj_set_style_bg_color(it.btn, lv_color_hex(pal.bgAct), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(it.btn, active ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_color(it.icon, lv_color_hex(active ? pal.accent : pal.fg2), 0);
        lv_obj_set_style_text_color(it.label, lv_color_hex(active ? pal.accent : pal.fg2), 0);
        // Every rail target leaves the running shot, so the rail rests while one runs.
        lv_obj_set_style_opa(it.btn, shotRunning && !active ? LV_OPA_30 : LV_OPA_COVER, 0);
        if (shotRunning)
            lv_obj_clear_flag(it.btn, LV_OBJ_FLAG_CLICKABLE);
        else
            lv_obj_add_flag(it.btn, LV_OBJ_FLAG_CLICKABLE);
    }

    // Topbar: profile name off the Brew page (its title shows it); shot phase while on the shot page
    if (profileManager != nullptr) {
        ui8048::setTextIfChanged(topbarProfileLabel, profileManager->getSelectedProfile().label.c_str());
    }
    if (currentScreen == Screen8048::Brew)
        lv_obj_add_flag(topbarProfileLabel, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_clear_flag(topbarProfileLabel, LV_OBJ_FLAG_HIDDEN);
    const bool showPhase = currentScreen == Screen8048::Status && !shotPhaseName.isEmpty();
    if (showPhase) {
        ui8048::setTextIfChanged(topbarPhaseLabel, shotPhaseName.c_str());
        lv_obj_clear_flag(topbarPhaseDot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(topbarPhaseLabel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(topbarPhaseDot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(topbarPhaseLabel, LV_OBJ_FLAG_HIDDEN);
    }

    // Topbar warning pill — ONLY visible when an actual warning is active; flatten newlines to " · " for single-line pill.
    String warnLabels = controller->getWarnings().getLabels();
    if (!warnLabels.isEmpty()) {
        // The shot page has no room for every warning: show the first and how many more.
        if (currentScreen == Screen8048::Status) {
            int extra = 0;
            for (int i = warnLabels.indexOf('\n'); i >= 0; i = warnLabels.indexOf('\n', i + 1))
                extra++;
            if (extra > 0)
                warnLabels = warnLabels.substring(0, warnLabels.indexOf('\n')) + " +" + String(extra);
        }
        warnLabels.replace("\n", " · ");
        lv_obj_clear_flag(topbarWarnPill, LV_OBJ_FLAG_HIDDEN);
        ui8048::setTextIfChanged(topbarWarnText, warnLabels.c_str());
    } else {
        lv_obj_add_flag(topbarWarnPill, LV_OBJ_FLAG_HIDDEN);
    }

    // Topbar compact telemetry (Brew has its gauges, the shot page its readouts)
    lv_obj_set_style_max_width(topbarWarnText, currentScreen == Screen8048::Status ? 190 : 260, 0);
    if (currentScreen == Screen8048::Brew || currentScreen == Screen8048::Status) {
        lv_obj_add_flag(topbarTelemetry, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(topbarTelemetry, LV_OBJ_FLAG_HIDDEN);
        char tbuf[32];
        if (pressureAvailable)
            snprintf(tbuf, sizeof(tbuf), "%.1f°C · %.1f bar", currentTemp, pressure);
        else
            snprintf(tbuf, sizeof(tbuf), "%.1f°C", currentTemp);
        ui8048::setTextIfChanged(topbarTelemetry, tbuf);
    }

    // Status icons + 1-tap theme toggle (shows sun in dark mode, moon in light mode)
    ui8048::setTextIfChanged(topbarThemeIcon, currentThemeMode == 1 ? ui8048::icons::MOON : ui8048::icons::SUN);
    if (updateAvailable)
        lv_obj_clear_flag(topbarUpdateBtn, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(topbarUpdateBtn, LV_OBJ_FLAG_HIDDEN);

    const bool ctrlConn = controller->getClientController()->isConnected();
    ui8048::setTextIfChanged(topbarLinkIcon, ctrlConn ? ui8048::icons::LINK : ui8048::icons::UNLINK);
    lv_obj_set_style_text_color(topbarLinkIcon, lv_color_hex(ctrlConn ? pal.fg2 : pal.warn), 0);

    ui8048::setTextIfChanged(topbarWifiIcon, wifiConnected ? ui8048::icons::WIFI_ON : ui8048::icons::WIFI_DISCONNECTED);
    lv_obj_set_style_text_color(topbarWifiIcon, lv_color_hex(wifiConnected ? pal.fg2 : pal.fg3), 0);

    char clk[16];
    formatClock(controller->getSettings(), clk, sizeof(clk));
    ui8048::setTextIfChanged(topbarClock, clk);
}

void Sunton8048UI::updateStandbyScreen() {
    char clk[16];
    formatClock(controller->getSettings(), clk, sizeof(clk));
    ui8048::setTextIfChanged(standbyClock, clk);

    const bool ctrlConn = controller->getClientController()->isConnected();
    ui8048::setTextIfChanged(standbyLinkIcon, ctrlConn ? ui8048::icons::LINK : ui8048::icons::UNLINK);
    lv_obj_set_style_text_color(standbyLinkIcon, lv_color_hex(ctrlConn ? pal.fg3 : pal.warn), 0);
    ui8048::setTextIfChanged(standbyWifiIcon, wifiConnected ? ui8048::icons::WIFI_ON : ui8048::icons::WIFI_DISCONNECTED);
    lv_obj_set_style_text_color(standbyWifiIcon, lv_color_hex(wifiConnected ? pal.fg3 : pal.fg3), 0);
    if (updateAvailable)
        lv_obj_clear_flag(standbyUpdateIcon, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(standbyUpdateIcon, LV_OBJ_FLAG_HIDDEN);

    char sub[64];
    const char *profName = profileManager ? profileManager->getSelectedProfile().label.c_str() : "";
    snprintf(sub, sizeof(sub), "%.1f°C · %s", currentTemp, profName);
    ui8048::setTextIfChanged(standbySub, sub);

    const bool isUpdatingNow = controller->isUpdating() || otaUpdating;
    const bool hasErr = isUpdatingNow || controller->getSystemState() != SYSTEM_READY;
    if (hasErr) {
        lv_obj_clear_flag(standbyError, LV_OBJ_FLAG_HIDDEN);
        if (isUpdatingNow) {
            ui8048::setTextIfChanged(standbyError, "Updating Firmware");
            lv_obj_clear_flag(standbyOtaBar, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(standbyOtaDetail, LV_OBJ_FLAG_HIDDEN);
            const int pct = LV_CLAMP(0, otaProgress, 100);
            lv_bar_set_value(standbyOtaBar, pct, LV_ANIM_OFF);
            const char *phaseStr = "Preparing";
            switch (otaPhase) {
            case 1:
                phaseStr = "Display";
                break;
            case 2:
                phaseStr = "Filesystem";
                break;
            case 3:
                phaseStr = "Controller";
                break;
            case 4:
                phaseStr = "Restarting";
                break;
            case 5:
                phaseStr = "Failed";
                break;
            default:
                break;
            }
            char detail[48];
            if (otaPhase == 4 || otaPhase == 5)
                snprintf(detail, sizeof(detail), "%s", phaseStr);
            else
                snprintf(detail, sizeof(detail), "%s · %d%%", phaseStr, pct);
            ui8048::setTextIfChanged(standbyOtaDetail, detail);
        } else {
            ui8048::setTextIfChanged(standbyError, controller->getSystemStateMessage().c_str());
            lv_obj_add_flag(standbyOtaBar, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(standbyOtaDetail, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_add_flag(standbyHint, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(standbyError, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(standbyOtaBar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(standbyOtaDetail, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(standbyHint, LV_OBJ_FLAG_HIDDEN);
    }
}

void Sunton8048UI::updateWelcomeScreen() {
    const auto &settings = controller->getSettings();
    const String net = apActive ? String("GaggiMate") : (wifiConnected ? settings.getWifiSsid() : String("GaggiMate"));
    const String url = apActive ? String("http://4.4.4.1/") : ("http://" + WiFi.localIP().toString() + "/");
    ui8048::setTextIfChanged(welcomeNetVal, net.c_str());
    ui8048::setTextIfChanged(welcomeUrlVal, url.c_str());
    updateAccessQrCode(welcomeQr, welcomeQrCaption);
}

void Sunton8048UI::updateBrewPage() {
    if (profileManager == nullptr)
        return;
    const auto &settings = controller->getSettings();
    const Profile &selected = profileManager->getSelectedProfile();

    // Boiler gauge: value, setpoint notch, and whether it has settled at the setpoint
    const float brewTgt = selected.temperature;
    char tVal[16];
    snprintf(tVal, sizeof(tVal), "%.1f", currentTemp);
    brewBoilerGauge.setValues(currentTemp, brewTgt, tVal, "Boiler");
    if (controller->getWarnings().isTemperatureStable())
        brewBoilerGauge.setStatus("Ready", pal.ok);
    else if (currentTemp < brewTgt)
        brewBoilerGauge.setStatus("Heating", pal.temp);
    else
        brewBoilerGauge.setStatus("Cooling", pal.fg2);

    // Pressure gauge turns red while pressure is left in the boiler
    if (pressureAvailable) {
        lv_obj_clear_flag(brewPressureGauge.root(), LV_OBJ_FLAG_HIDDEN);
        const float maxP = settings.getPressureScaling() > 0 ? settings.getPressureScaling() : 12.0f;
        brewPressureGauge.setRange(0.0f, maxP);
        char pVal[16];
        snprintf(pVal, sizeof(pVal), "%.1f", pressure);
        brewPressureGauge.setValues(pressure, -1.0f, pVal, "Pressure");
        if (pressure >= PRESSURE_ALERT_ON)
            brewPressureAlert = true;
        else if (pressure < PRESSURE_ALERT_OFF)
            brewPressureAlert = false;
        brewPressureGauge.setAlert(brewPressureAlert);
    } else {
        lv_obj_add_flag(brewPressureGauge.root(), LV_OBJ_FLAG_HIDDEN);
    }

    // Header: name, then Profiles or the save actions once the profile is edited
    ui8048::setTextIfChanged(brewProfileName, selected.label.c_str());
    if (profileDirty) {
        lv_obj_add_flag(brewProfilesBtn.btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(brewDirtyRow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_max_width(brewProfileName, 214, 0);
    } else {
        lv_obj_clear_flag(brewProfilesBtn.btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(brewDirtyRow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_max_width(brewProfileName, 316, 0);
    }

    // Meta: dose in -> weight (or time) out, ratio when both are known
    auto fmtGrams = [](float g, char *buf, size_t len) {
        if (fabsf(g - roundf(g)) < 0.05f)
            snprintf(buf, len, "%.0f g", g);
        else
            snprintf(buf, len, "%.1f g", g);
    };
    const bool isVol = selected.isVolumetric();
    const bool hasDose = selected.dose > 0.05f;
    char inBuf[16], outBuf[16], ratioBuf[16];
    if (hasDose)
        fmtGrams(selected.dose, inBuf, sizeof(inBuf));
    else
        snprintf(inBuf, sizeof(inBuf), "--");
    if (isVol)
        fmtGrams(selected.getTotalVolume(), outBuf, sizeof(outBuf));
    else
        formatDuration(static_cast<unsigned long>(selected.getTotalDuration() * 1000.0f), outBuf, sizeof(outBuf));
    ui8048::setTextIfChanged(brewInVal, inBuf);
    ui8048::setTextIfChanged(brewOutVal, outBuf);
    ui8048::setTextIfChanged(brewOutKey, isVol ? "out" : "time");
    if (isVol && hasDose) {
        const float r = selected.getTotalVolume() / selected.dose;
        if (fabsf(r - roundf(r)) < 0.05f)
            snprintf(ratioBuf, sizeof(ratioBuf), "1 : %.0f", r);
        else
            snprintf(ratioBuf, sizeof(ratioBuf), "1 : %.1f", r);
    } else {
        ratioBuf[0] = '\0';
    }
    ui8048::setTextIfChanged(brewRatioVal, ratioBuf);

    const bool proCurve = selected.type == "pro" && !selected.phases.empty();
    if (proCurve)
        lv_obj_clear_flag(brewLegendRow, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(brewLegendRow, LV_OBJ_FLAG_HIDDEN);

    const float totalDur = selected.getTotalDuration();
    if (selected.id != brewChartProfileId || profilesGeneration != brewChartProfileGen || fabsf(totalDur - brewChartDuration) >= 0.05f) {
        brewChartProfileId = selected.id;
        brewChartProfileGen = profilesGeneration;
        brewChartDuration = totalDur;
        brewProfileChart.render(selected);
    }

    // Scale / SmartDose strip
    const auto dosing = SmartDose.getUIState();
    const bool scaleHealthy = controller->isScaleSourceHealthy(controller->getEffectiveScaleSource());
    const bool showScaleStrip = scaleHealthy || dosing.state != 0;
    if (showScaleStrip != lastBrewScaleVisible || proCurve != lastBrewLegendVisible) {
        lastBrewScaleVisible = showScaleStrip;
        lastBrewLegendVisible = proCurve;
        if (showScaleStrip) {
            lv_obj_clear_flag(brewScaleDivider, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(brewScaleRow, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(brewScaleDivider, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(brewScaleRow, LV_OBJ_FLAG_HIDDEN);
        }
        const lv_coord_t h = (showScaleStrip ? BREW_CHART_H_SCALE : BREW_CHART_H_NOSCALE) + (proCurve ? 0 : 24);
        brewProfileChart.setSize(498 - 48, h);
    }
    if (showScaleStrip) {
        const float w = dosing.state != 0 ? dosing.weight : static_cast<float>(activeWeight);
        char wbuf[20];
        snprintf(wbuf, sizeof(wbuf), "%.1f g", w);
        ui8048::setTextIfChanged(brewScaleVal, wbuf);

        const char *modeStr = dosing.state == 1 ? "Cup" : (dosing.state == 2 ? "Manual" : (dosing.state == 3 ? "Portafilter" : ""));
        ui8048::setTextIfChanged(brewScaleMode, modeStr);

        if (dosing.available)
            lv_obj_clear_flag(brewSetDoseBtn.btn, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(brewSetDoseBtn.btn, LV_OBJ_FLAG_HIDDEN);
    }

    // Steppers (always adjustable, scale or not)
    styleUnderlineTab(brewModeWeightTab, isVol, pal);
    styleUnderlineTab(brewModeTimeTab, !isVol, pal);

    char tempStr[12];
    snprintf(tempStr, sizeof(tempStr), "%.0f °C", brewTgt);
    ui8048::setTextIfChanged(brewTempVal, tempStr);

    char tgtStr[16];
    if (isVol)
        fmtGrams(selected.getTotalVolume(), tgtStr, sizeof(tgtStr));
    else
        formatDuration(static_cast<unsigned long>(selected.getTotalDuration() * 1000.0f), tgtStr, sizeof(tgtStr));
    ui8048::setTextIfChanged(brewTargetVal, tgtStr);
}

void Sunton8048UI::updateStatusPage() {
    if (profileManager == nullptr)
        return;
    const auto &settings = controller->getSettings();
    const bool chartMode = settings.getStatusDisplayMode() == STATUS_DISPLAY_CHART && pressureAvailable && isChartShot();

    if (chartMode) {
        lv_obj_clear_flag(statusChartContainer, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(statusProgContainer, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(statusChartContainer, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(statusProgContainer, LV_OBJ_FLAG_HIDDEN);
    }

    String phaseName = "Brewing";
    String profName = profileManager->getSelectedProfile().label;
    unsigned long elapsedMs = 0;
    float curVol = 0.0f;
    float tgtVol = profileManager->getSelectedProfile().getTotalVolume();
    float progressPct = 0.0f;
    bool active = false;
    bool isVol = controller->isVolumetricAvailable() && profileManager->getSelectedProfile().isVolumetric();

    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        if (process == nullptr)
            process = controller->getLastProcess();
        if (process != nullptr && process->getType() == MODE_BREW) {
            auto *bp = static_cast<BrewProcess *>(process);
            active = process->isActive();
            profName = bp->profile.label;
            curVol = static_cast<float>(bp->currentVolume);
            tgtVol = static_cast<float>(bp->getBrewVolume());
            isVol = bp->target == ProcessTarget::VOLUMETRIC;

            if (active && !bp->profile.phases.empty() && bp->phaseIndex < bp->profile.phases.size()) {
                phaseName = bp->currentPhase.name;
            } else if (!active && settings.isDelayAdjust() && !process->isComplete()) {
                phaseName = "Calibrating...";
            } else {
                phaseName = "Finished";
            }

            unsigned long now = ::millis();
            if (!active && bp->finished > 0)
                now = bp->finished;
            elapsedMs = (bp->processStarted > 0 && now >= bp->processStarted) ? (now - bp->processStarted) : 0;

            if (isVol && tgtVol > 0.0f) {
                progressPct = LV_CLAMP(0.0f, curVol / tgtVol * 100.0f, 100.0f);
            } else {
                const unsigned long totalMs = bp->getTotalDuration();
                progressPct = totalMs > 0 ? LV_CLAMP(0.0f, static_cast<float>(elapsedMs) / totalMs * 100.0f, 100.0f) : 0.0f;
            }
        }
    }

    char timeBuf[16], yBuf[16], yTgtBuf[20], pBuf[20], fBuf[20], wBuf[16];
    formatDuration(elapsedMs, timeBuf, sizeof(timeBuf));
    snprintf(yBuf, sizeof(yBuf), "%.1f", curVol);
    if (isVol && tgtVol > 0.0f)
        snprintf(yTgtBuf, sizeof(yTgtBuf), "/ %.0f g", tgtVol);
    else
        snprintf(yTgtBuf, sizeof(yTgtBuf), "g");

    const float shownP = active ? pressure : statusShotChart.getMaxPressure();
    const float shownF = active ? controller->getCurrentPumpFlow() : statusShotChart.getAvgFlow();
    snprintf(wBuf, sizeof(wBuf), "%.1fg", curVol);
    shotPhaseName = phaseName;

    const ui8048::PillVariant btnVar = active ? ui8048::PillVariant::Danger : ui8048::PillVariant::Accent;
    const char *btnIco = active ? ui8048::icons::STOP : ui8048::icons::CHECK;
    const char *btnTxt = active ? "Stop" : "Done";

    if (chartMode) {
        snprintf(pBuf, sizeof(pBuf), "%.1f", shownP);
        snprintf(fBuf, sizeof(fBuf), "%.1f", shownF);
        ui8048::setTextIfChanged(statusTimerLabel, timeBuf);
        ui8048::setTextIfChanged(statusYieldLabel, yBuf);
        ui8048::setTextIfChanged(statusYieldTargetLabel, yTgtBuf);
        lv_obj_set_width(statusProgressFill, static_cast<lv_coord_t>(lroundf(160.0f * progressPct / 100.0f)));

        ui8048::setTextIfChanged(statusStatPressKey, active ? "Pressure" : "Peak");
        ui8048::setTextIfChanged(statusStatPressVal, pBuf);
        ui8048::setTextIfChanged(statusStatFlowKey, active ? "Flow" : "Avg flow");
        ui8048::setTextIfChanged(statusStatFlowVal, fBuf);

        // Legend: target temperature text, scale traces only when a scale reports
        char tgtTemp[24];
        snprintf(tgtTemp, sizeof(tgtTemp), "Target T %.0f °C", profileManager->getSelectedProfile().temperature);
        ui8048::setTextIfChanged(statusLegendTexts[2], tgtTemp);
        const bool scaleTraces = controller->isScaleSourceHealthy(controller->getEffectiveScaleSource());
        for (int i : {4, 5}) {
            const bool show = scaleTraces && (i == 4 || plotWeight);
            if (show)
                lv_obj_clear_flag(statusLegendItems[i], LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(statusLegendItems[i], LV_OBJ_FLAG_HIDDEN);
        }

        if (statusActionBtn.variant != btnVar) {
            statusActionBtn.variant = btnVar;
            ui8048::applyPillStyle(statusActionBtn, pal);
        }
        ui8048::setTextIfChanged(statusActionBtn.icon, btnIco);
        ui8048::setTextIfChanged(statusActionBtn.label, btnTxt);
    } else {
        ui8048::setTextIfChanged(statusProgPhase, phaseName.c_str());
        ui8048::setTextIfChanged(statusProgProfile, profName.c_str());
        lv_bar_set_value(statusProgBar, static_cast<int32_t>(lroundf(progressPct)), LV_ANIM_OFF);
        ui8048::setTextIfChanged(statusProgTimeVal, timeBuf);
        ui8048::setTextIfChanged(statusProgYieldVal, wBuf);
        ui8048::setTextIfChanged(statusProgPressKey, active ? "Pressure / Flow" : "Peak / Avg");
        snprintf(pBuf, sizeof(pBuf), "%.1f bar", shownP);
        snprintf(fBuf, sizeof(fBuf), "%.1f ml/s", shownF);
        ui8048::setTextIfChanged(statusProgPressVal, pBuf);
        ui8048::setTextIfChanged(statusProgFlowVal, fBuf);

        if (statusProgActionBtn.variant != btnVar) {
            statusProgActionBtn.variant = btnVar;
            ui8048::applyPillStyle(statusProgActionBtn, pal);
        }
        ui8048::setTextIfChanged(statusProgActionBtn.icon, btnIco);
        ui8048::setTextIfChanged(statusProgActionBtn.label, btnTxt);
    }
}

void Sunton8048UI::updateProfilesPage() {
    if (renderedProfilesGen != profilesGeneration) {
        rebuildProfileList();
        refreshProfileDetail();
    }
}

void Sunton8048UI::rebuildProfileList() {
    lv_obj_clean(profilesList);
    profileRows.clear();

    std::vector<Profile> copy;
    std::vector<String> ids;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        copy = favoritedProfiles;
        ids = favoritedProfileIds;
        renderedProfilesGen = profilesGeneration;
    }

    const String selectedId = profileManager ? profileManager->getSelectedProfile().id : String();
    for (size_t i = 0; i < copy.size(); i++) {
        const Profile &p = copy[i];
        const bool isPreview = static_cast<int>(i) == previewProfileIdx;
        const bool isActive = ids[i] == selectedId;

        lv_obj_t *row = lv_btn_create(profilesList);
        lv_obj_remove_style_all(row);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(row, 242, 62);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(row, 16, 0);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(pal.line), 0);
        if (isPreview) {
            lv_obj_set_style_bg_color(row, lv_color_hex(pal.bgSub), 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            lv_obj_set_style_border_side(row, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_width(row, 2, 0);
            lv_obj_set_style_border_color(row, lv_color_hex(pal.accent), 0);
        }

        lv_obj_t *txtCol = ui8048::makeFlexCol(row, 186, LV_SIZE_CONTENT, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, 3);
        lv_obj_clear_flag(txtCol, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *nameLbl = ui8048::makeLabel(txtCol, p.label.c_str(), &font_text_14, isPreview ? pal.fg : pal.fg2);
        lv_label_set_long_mode(nameLbl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nameLbl, 184);

        char sub[32], dur[12];
        formatDuration(static_cast<unsigned long>(p.getTotalDuration() * 1000.0f), dur, sizeof(dur));
        if (p.isVolumetric())
            snprintf(sub, sizeof(sub), "%.0f°C · %.0fg", p.temperature, p.getTotalVolume());
        else
            snprintf(sub, sizeof(sub), "%.0f°C · %s", p.temperature, dur);
        ui8048::makeLabel(txtCol, sub, &font_num_12, pal.fg3);

        if (isActive) {
            ui8048::makeLabel(row, ui8048::icons::CHECK, &font_icons_15, pal.accent);
        }

        lv_obj_set_user_data(row, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
        lv_obj_add_event_cb(
            row,
            [](lv_event_t *e) {
                auto *ui = static_cast<Sunton8048UI *>(lv_event_get_user_data(e));
                ui->previewProfileIdx = static_cast<int>(
                    reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_target(e))));
                ui->rebuildProfileList();
                ui->refreshProfileDetail();
            },
            LV_EVENT_CLICKED, this);
        profileRows.push_back(row);
    }
}

void Sunton8048UI::refreshProfileDetail() {
    Profile prof{};
    String id;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        if (favoritedProfiles.empty()) {
            if (profileManager) {
                prof = profileManager->getSelectedProfile();
                id = prof.id;
            }
        } else {
            const int idx = LV_CLAMP(0, previewProfileIdx, static_cast<int>(favoritedProfiles.size()) - 1);
            prof = favoritedProfiles[idx];
            id = favoritedProfileIds[idx];
        }
    }
    ui8048::setTextIfChanged(profileDetailName, prof.label.c_str());

    char meta[80], dur[12];
    formatDuration(static_cast<unsigned long>(prof.getTotalDuration() * 1000.0f), dur, sizeof(dur));
    const unsigned phaseCnt = static_cast<unsigned>(prof.getPhaseCount());
    const char *phaseWord = phaseCnt == 1 ? "phase" : "phases";
    if (prof.dose > 0.05f && prof.isVolumetric())
        snprintf(meta, sizeof(meta), "IN %.0fg  ·  OUT %.0fg  ·  %s  ·  %.0f°C  ·  %u %s", prof.dose,
                 prof.getTotalVolume(), dur, prof.temperature, phaseCnt, phaseWord);
    else if (prof.isVolumetric())
        snprintf(meta, sizeof(meta), "OUT %.0fg  ·  %s  ·  %.0f°C  ·  %u %s", prof.getTotalVolume(), dur,
                 prof.temperature, phaseCnt, phaseWord);
    else if (prof.dose > 0.05f)
        snprintf(meta, sizeof(meta), "IN %.0fg  ·  %s  ·  %.0f°C  ·  %u %s", prof.dose, dur, prof.temperature,
                 phaseCnt, phaseWord);
    else
        snprintf(meta, sizeof(meta), "%.0f°C  ·  %s  ·  %u %s", prof.temperature, dur, phaseCnt, phaseWord);
    ui8048::setTextIfChanged(profileDetailMeta, meta);
    profileDetailChart.render(prof);

    bool canDel = false;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        canDel = canDeleteProfile(id);
    }
    if (canDel)
        lv_obj_clear_flag(profileDeleteBtn.btn, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(profileDeleteBtn.btn, LV_OBJ_FLAG_HIDDEN);

    const bool isCurrent = profileManager && id == profileManager->getSelectedProfile().id;
    ui8048::setTextIfChanged(profileLoadBtn.label, isCurrent ? "Back to Brew" : "Load Profile");
}

void Sunton8048UI::updateSteamPage() {
    const float curT = dualBoiler ? currentSteamTemp : currentTemp;
    const float tgtT = static_cast<float>(controller->getSettings().getTargetSteamTemp());
    const bool steamOn = controller->isSteamHeaterActive();

    char vBuf[16], cBuf[28], tBuf[12];
    snprintf(vBuf, sizeof(vBuf), "%.0f", curT);
    snprintf(cBuf, sizeof(cBuf), "Steam · %.0f°C", tgtT);
    steamGauge.setValues(curT, tgtT, vBuf, cBuf);

    snprintf(tBuf, sizeof(tBuf), "%.0f°", tgtT);
    ui8048::setTextIfChanged(steamTargetVal, tBuf);

    ui8048::setTextIfChanged(steamStatusLabel, steamOn ? "Heating" : "Off");

    if (dualBoiler) {
        lv_obj_clear_flag(steamToggleBtn.btn, LV_OBJ_FLAG_HIDDEN);
        const ui8048::PillVariant v = steamOn ? ui8048::PillVariant::Accent : ui8048::PillVariant::Outline;
        if (steamToggleBtn.variant != v) {
            steamToggleBtn.variant = v;
            ui8048::applyPillStyle(steamToggleBtn, pal);
        }
        ui8048::setTextIfChanged(steamToggleBtn.label, steamOn ? "Turn Off" : "Turn On");
    } else {
        lv_obj_add_flag(steamToggleBtn.btn, LV_OBJ_FLAG_HIDDEN);
    }
}

void Sunton8048UI::updateWaterPage() {
    const bool active = dualBoiler ? controller->isWaterValveActive() : controller->isActive();
    const float waterTgt = static_cast<float>(controller->getSettings().getTargetWaterTemp());
    char vBuf[16], cBuf[28], tBuf[12];
    snprintf(vBuf, sizeof(vBuf), "%.0f", currentTemp);
    snprintf(cBuf, sizeof(cBuf), "Water · %.0f°C", waterTgt);
    waterGauge.setValues(currentTemp, waterTgt, vBuf, cBuf);

    snprintf(tBuf, sizeof(tBuf), "%.0f°", waterTgt);
    ui8048::setTextIfChanged(waterTargetVal, tBuf);
    ui8048::setTextIfChanged(waterStatusLabel, active ? "Dispensing" : "Idle");

    const ui8048::PillVariant v = active ? ui8048::PillVariant::Danger : ui8048::PillVariant::Accent;
    if (waterActionBtn.variant != v) {
        waterActionBtn.variant = v;
        ui8048::applyPillStyle(waterActionBtn, pal);
    }
    ui8048::setTextIfChanged(waterActionBtn.icon, active ? ui8048::icons::STOP : ui8048::icons::WATER);
    ui8048::setTextIfChanged(waterActionBtn.label, active ? "Stop" : "Dispense");
}

void Sunton8048UI::updateGrindPage() {
    const auto &settings = controller->getSettings();
    const bool volAvail = controller->isVolumetricAvailable();
    const bool isVol = volAvail && settings.isVolumetricTarget();
    const bool active = controller->isGrindActive();

    if (volAvail) {
        lv_obj_clear_flag(grindModeWeightTab, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(grindModeTimeTab, LV_OBJ_FLAG_HIDDEN);
        styleUnderlineTab(grindModeWeightTab, isVol, pal);
        styleUnderlineTab(grindModeTimeTab, !isVol, pal);
    } else {
        lv_obj_add_flag(grindModeWeightTab, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(grindModeTimeTab, LV_OBJ_FLAG_HIDDEN);
    }

    char hero[20];
    if (isVol) {
        snprintf(hero, sizeof(hero), "%.1fg", settings.getTargetGrindVolume());
        lv_obj_clear_flag(grindScaleVal, LV_OBJ_FLAG_HIDDEN);
        char sbuf[24];
        snprintf(sbuf, sizeof(sbuf), "Scale %.1f g", activeWeight);
        ui8048::setTextIfChanged(grindScaleVal, sbuf);
        ui8048::setTextIfChanged(grindAdjustKey, "Dose");
    } else {
        formatDuration(settings.getTargetGrindDuration(), hero, sizeof(hero));
        lv_obj_add_flag(grindScaleVal, LV_OBJ_FLAG_HIDDEN);
        ui8048::setTextIfChanged(grindAdjustKey, "Duration");
    }
    ui8048::setTextIfChanged(grindHeroVal, hero);

    const ui8048::PillVariant v = active ? ui8048::PillVariant::Danger : ui8048::PillVariant::Accent;
    if (grindActionBtn.variant != v) {
        grindActionBtn.variant = v;
        ui8048::applyPillStyle(grindActionBtn, pal);
    }
    ui8048::setTextIfChanged(grindActionBtn.icon, active ? ui8048::icons::STOP : ui8048::icons::GRIND);
    ui8048::setTextIfChanged(grindActionBtn.label, active ? "Stop" : "Grind");
}

void Sunton8048UI::updateInfoPage() {
    const auto &settings = controller->getSettings();
    const String net = apActive ? String("GaggiMate (AP)") : (wifiConnected ? settings.getWifiSsid() : String("Disconnected"));
    const String ip = apActive ? String("http://4.4.4.1/") : ("http://" + WiFi.localIP().toString() + "/");

    ui8048::setTextIfChanged(infoWifiVal, net.c_str());
    ui8048::setTextIfChanged(infoUrlVal, ip.c_str());
    ui8048::setTextIfChanged(infoDisplayVal, BUILD_GIT_VERSION);
    ui8048::setTextIfChanged(infoControllerVal, controller->getSystemInfo().version.c_str());

    const bool isLight = settings.getThemeMode() == 1;
    styleUnderlineTab(infoThemeDarkTab, !isLight, pal);
    styleUnderlineTab(infoThemeLightTab, isLight, pal);

    const bool isRelease = settings.getOTAChannel() == "latest";
    styleUnderlineTab(infoChannelReleaseTab, isRelease, pal);
    styleUnderlineTab(infoChannelNightlyTab, !isRelease, pal);

    // Firmware update status + action buttons
    String otaStatus;
    uint32_t otaStatusCol = pal.fg2;
    if (otaUpdating || controller->isUpdating()) {
        otaStatus = "Updating...";
        otaStatusCol = pal.accent;
    } else if (otaChecking) {
        otaStatus = "Checking...";
        otaStatusCol = pal.fg2;
    } else if (!wifiConnected) {
        otaStatus = "Connect Wi-Fi";
        otaStatusCol = pal.fg3;
    } else if (otaLastFailed) {
        otaStatus = "Last update failed";
        otaStatusCol = pal.danger;
    } else if (updateAvailable) {
        if (!otaLatestVersion.isEmpty())
            otaStatus = "v" + otaLatestVersion + " available";
        else
            otaStatus = "Update available";
        otaStatusCol = pal.accent;
    } else if (otaCheckedOnce) {
        otaStatus = otaLatestVersion.isEmpty() ? String("Up to date") : ("v" + otaLatestVersion + " · Up to date");
        otaStatusCol = pal.fg2;
    } else {
        otaStatus = "Tap Check for updates";
        otaStatusCol = pal.fg3;
    }
    ui8048::setTextIfChanged(infoUpdateVal, otaStatus.c_str());
    lv_obj_set_style_text_color(infoUpdateVal, lv_color_hex(otaStatusCol), 0);

    ui8048::setTextIfChanged(infoCheckUpdateBtn.label, otaChecking ? "Checking..." : (updateAvailable ? "Check" : "Check Updates"));

    const bool showInstall = updateAvailable && wifiConnected && !otaUpdating && !controller->isUpdating();
    if (showInstall)
        lv_obj_clear_flag(infoStartUpdateBtn.btn, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(infoStartUpdateBtn.btn, LV_OBJ_FLAG_HIDDEN);

    updateAccessQrCode(infoQr, infoQrCaption);
}

void Sunton8048UI::updateConfirmModal() {
    if (brewConfirmVisible) {
        lv_obj_clear_flag(confirmBackdrop, LV_OBJ_FLAG_HIDDEN);
        const String labels = controller->getWarnings().getLabels();
        String msg = labels.isEmpty() ? String("Active warnings detected. Start brew anyway?")
                                      : (labels + ". Start brew anyway?");
        ui8048::setTextIfChanged(confirmMessage, msg.c_str());
    } else {
        lv_obj_add_flag(confirmBackdrop, LV_OBJ_FLAG_HIDDEN);
    }
}

void Sunton8048UI::updateActionModal() {
    if (actionModalKind == ActionModalKind::None) {
        lv_obj_add_flag(actionBackdrop, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(actionBackdrop, LV_OBJ_FLAG_HIDDEN);

    if (actionModalKind == ActionModalKind::DeleteProfile) {
        ui8048::setTextIfChanged(actionIcon, ui8048::icons::TRASH);
        lv_obj_set_style_text_color(actionIcon, lv_color_hex(pal.danger), 0);
        lv_obj_set_style_border_color(actionDialog, lv_color_hex(pal.danger), 0);
        ui8048::setTextIfChanged(actionTitle, "Delete Profile");

        String msg = "Delete \"" + pendingDeleteProfileLabel + "\"? This cannot be undone.";
        if (pendingDeleteIsActive)
            msg += " Another profile will be selected.";
        ui8048::setTextIfChanged(actionMessage, msg.c_str());

        if (actionConfirmBtn.variant != ui8048::PillVariant::Danger) {
            actionConfirmBtn.variant = ui8048::PillVariant::Danger;
            ui8048::applyPillStyle(actionConfirmBtn, pal);
        }
        ui8048::setTextIfChanged(actionConfirmBtn.label, "Delete");
    } else if (actionModalKind == ActionModalKind::InstallOta) {
        ui8048::setTextIfChanged(actionIcon, ui8048::icons::DOWNLOAD);
        lv_obj_set_style_text_color(actionIcon, lv_color_hex(pal.accent), 0);
        lv_obj_set_style_border_color(actionDialog, lv_color_hex(pal.accent), 0);
        ui8048::setTextIfChanged(actionTitle, "Install Firmware Update");

        String targetDesc;
        if (otaDisplayAvailable && otaControllerAvailable)
            targetDesc = "display and controller";
        else if (otaControllerAvailable)
            targetDesc = "controller";
        else
            targetDesc = "display";

        String msg = "Install ";
        if (!otaLatestVersion.isEmpty())
            msg += "v" + otaLatestVersion + " ";
        msg += "to " + targetDesc + "? The machine will enter standby and restart when finished.";
        ui8048::setTextIfChanged(actionMessage, msg.c_str());

        if (actionConfirmBtn.variant != ui8048::PillVariant::Accent) {
            actionConfirmBtn.variant = ui8048::PillVariant::Accent;
            ui8048::applyPillStyle(actionConfirmBtn, pal);
        }
        ui8048::setTextIfChanged(actionConfirmBtn.label, "Install");
    }
}

void Sunton8048UI::updateTempModal() {
    if (tempModalTarget == TempModalTarget::None) {
        lv_obj_add_flag(tempBackdrop, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(tempBackdrop, LV_OBJ_FLAG_HIDDEN);

    const char *title = "Brew Temperature";
    float liveT = currentTemp;
    const char *liveLbl = "Boiler";
    if (tempModalTarget == TempModalTarget::Steam) {
        title = "Steam Temperature";
        liveT = dualBoiler ? currentSteamTemp : currentTemp;
        liveLbl = "Steam";
    } else if (tempModalTarget == TempModalTarget::Water) {
        title = "Water Temperature";
        liveT = currentTemp;
        liveLbl = "Water";
    }
    ui8048::setTextIfChanged(tempTitle, title);

    char curBuf[32], valBuf[16], minBuf[12], maxBuf[12];
    snprintf(curBuf, sizeof(curBuf), "%s %.1f°C", liveLbl, liveT);
    snprintf(valBuf, sizeof(valBuf), "%d°C", tempModalValue);
    snprintf(minBuf, sizeof(minBuf), "%d°C", tempModalMin);
    snprintf(maxBuf, sizeof(maxBuf), "%d°C", tempModalMax);

    ui8048::setTextIfChanged(tempCurrentLbl, curBuf);
    ui8048::setTextIfChanged(tempValueLbl, valBuf);
    ui8048::setTextIfChanged(tempMinLbl, minBuf);
    ui8048::setTextIfChanged(tempMaxLbl, maxBuf);
    if (tempSlider && lv_slider_get_value(tempSlider) != tempModalValue) {
        lv_slider_set_value(tempSlider, tempModalValue, LV_ANIM_OFF);
    }
}
