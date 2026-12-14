#pragma once

#include <cstring>
#include <display/ui/sunton8048/fonts/Fonts8048.h>
#include <lvgl.h>

namespace ui8048 {

struct Palette {
    uint32_t bg;
    uint32_t bgSub;      // filled controls: steppers, secondary buttons
    uint32_t bgAct;      // pressed state and the active rail item
    uint32_t line;
    uint32_t lineStrong;
    uint32_t fg;
    uint32_t fg2;
    uint32_t fg3;
    uint32_t accent;     // interface accent: primary button, active rail item, links
    uint32_t accentFg;   // text on an accent fill
    uint32_t press;      // pressure data
    uint32_t flow;       // water (pump) flow data
    uint32_t temp;       // temperature data
    uint32_t out;        // cup (scale) flow data
    uint32_t ok;         // boiler at temperature
    uint32_t danger;     // Stop, pressure left in the boiler
    uint32_t warn;       // active warnings
    uint32_t warnBg;
    uint32_t tickOff;
};

// Slate blue. Each data series owns one hue: pressure blue, water flow green,
// temperature coral, cup flow violet. Pressure shares the accent blue; nothing
// else does.
constexpr Palette PALETTE_DARK = {
    .bg = 0x0C131A,
    .bgSub = 0x162431,
    .bgAct = 0x1E3142,
    .line = 0x293844,
    .lineStrong = 0x3D5163,
    .fg = 0xEDF5FF,
    .fg2 = 0x9BAEBE,
    .fg3 = 0x5F7385,
    .accent = 0x7FBFFF,
    .accentFg = 0x0C131A,
    .press = 0x7FBFFF,
    .flow = 0x5EDBB6,
    .temp = 0xFF997E,
    .out = 0xC4A0FF,
    .ok = 0x5EDBB6,
    .danger = 0xDD534A,
    .warn = 0xF2B45C,
    .warnBg = 0x2A2214,
    .tickOff = 0x223241,
};

constexpr Palette PALETTE_LIGHT = {
    .bg = 0xF3F6F9,
    .bgSub = 0xE3EAF1,
    .bgAct = 0xD3DEE8,
    .line = 0xD3DDE6,
    .lineStrong = 0xAEBDCB,
    .fg = 0x0F1A24,
    .fg2 = 0x4D5F6F,
    .fg3 = 0x8796A4,
    .accent = 0x1F6FB8,
    .accentFg = 0xFFFFFF,
    .press = 0x1F6FB8,
    .flow = 0x13896A,
    .temp = 0xD2553A,
    .out = 0x7B55C9,
    .ok = 0x13896A,
    .danger = 0xC63A2F,
    .warn = 0xA86A12,
    .warnBg = 0xFBEFD9,
    .tickOff = 0xD5DEE6,
};

inline const Palette &paletteForTheme(int themeMode) { return themeMode == 1 ? PALETTE_LIGHT : PALETTE_DARK; }

enum class PillVariant { Outline, Accent, Danger, Ink };

inline void resetContainer(lv_obj_t *obj) {
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
}

inline lv_obj_t *makeBox(lv_obj_t *parent, lv_coord_t w, lv_coord_t h) {
    lv_obj_t *obj = lv_obj_create(parent);
    resetContainer(obj);
    lv_obj_set_size(obj, w, h);
    return obj;
}

inline lv_obj_t *makeFlexRow(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, lv_flex_align_t mainAlign = LV_FLEX_ALIGN_START,
                             lv_flex_align_t crossAlign = LV_FLEX_ALIGN_CENTER, lv_coord_t colGap = 0) {
    lv_obj_t *obj = makeBox(parent, w, h);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(obj, mainAlign, crossAlign, crossAlign);
    lv_obj_set_style_pad_column(obj, colGap, 0);
    return obj;
}

inline lv_obj_t *makeFlexCol(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, lv_flex_align_t mainAlign = LV_FLEX_ALIGN_START,
                             lv_flex_align_t crossAlign = LV_FLEX_ALIGN_START, lv_coord_t rowGap = 0) {
    lv_obj_t *obj = makeBox(parent, w, h);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(obj, mainAlign, crossAlign, crossAlign);
    lv_obj_set_style_pad_row(obj, rowGap, 0);
    return obj;
}

inline lv_obj_t *makeHLine(lv_obj_t *parent, lv_coord_t w, uint32_t colorHex) {
    lv_obj_t *line = makeBox(parent, w, 1);
    lv_obj_set_style_bg_color(line, lv_color_hex(colorHex), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    return line;
}

inline lv_obj_t *makeVLine(lv_obj_t *parent, lv_coord_t h, uint32_t colorHex) {
    lv_obj_t *line = makeBox(parent, 1, h);
    lv_obj_set_style_bg_color(line, lv_color_hex(colorHex), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    return line;
}

inline lv_obj_t *makeLabel(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t colorHex) {
    lv_obj_t *lbl = lv_label_create(parent);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(colorHex), 0);
    lv_label_set_text(lbl, text);
    return lbl;
}

inline void setTextIfChanged(lv_obj_t *label, const char *text) {
    if (label == nullptr || text == nullptr)
        return;
    const char *cur = lv_label_get_text(label);
    if (cur == nullptr || std::strcmp(cur, text) != 0) {
        lv_label_set_text(label, text);
    }
}

struct PillButton {
    lv_obj_t *btn = nullptr;
    lv_obj_t *icon = nullptr;
    lv_obj_t *label = nullptr;
    PillVariant variant = PillVariant::Outline;
};

inline void applyPillStyle(const PillButton &pb, const Palette &p) {
    if (pb.btn == nullptr)
        return;
    uint32_t bg = p.bg;
    lv_opa_t bgOpa = LV_OPA_TRANSP;
    uint32_t border = p.lineStrong;
    lv_coord_t borderW = 1;
    uint32_t fg = p.fg;
    uint32_t pressedBg = p.bgAct;

    switch (pb.variant) {
    case PillVariant::Outline:
        break;
    case PillVariant::Accent:
        bg = p.accent;
        bgOpa = LV_OPA_COVER;
        borderW = 0;
        fg = p.accentFg;
        pressedBg = p.accent;
        break;
    case PillVariant::Danger:
        bg = p.danger;
        bgOpa = LV_OPA_COVER;
        borderW = 0;
        fg = 0xFFFFFF;
        pressedBg = p.danger;
        break;
    case PillVariant::Ink:
        bg = p.fg;
        bgOpa = LV_OPA_COVER;
        borderW = 0;
        fg = p.bg;
        pressedBg = p.fg2;
        break;
    }

    lv_obj_set_style_bg_color(pb.btn, lv_color_hex(bg), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(pb.btn, bgOpa, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(pb.btn, lv_color_hex(border), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(pb.btn, borderW, LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_bg_color(pb.btn, lv_color_hex(pressedBg), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(pb.btn, pb.variant == PillVariant::Outline ? LV_OPA_COVER : LV_OPA_80,
                            LV_PART_MAIN | LV_STATE_PRESSED);

    if (pb.icon)
        lv_obj_set_style_text_color(pb.icon, lv_color_hex(fg), 0);
    if (pb.label)
        lv_obj_set_style_text_color(pb.label, lv_color_hex(fg), 0);
}

inline PillButton makePillButton(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, const char *iconGlyph, const char *text,
                                 const lv_font_t *textFont, PillVariant variant, const Palette &p) {
    PillButton pb;
    pb.variant = variant;
    pb.btn = lv_btn_create(parent);
    lv_obj_remove_style_all(pb.btn);
    lv_obj_clear_flag(pb.btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(pb.btn, w, h);
    lv_obj_set_style_radius(pb.btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_flex_flow(pb.btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pb.btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(pb.btn, 7, 0);
    lv_obj_set_style_pad_hor(pb.btn, 12, 0);

    if (iconGlyph != nullptr && iconGlyph[0] != '\0') {
        pb.icon = lv_label_create(pb.btn);
        lv_obj_set_style_text_font(pb.icon, &font_icons_15, 0);
        lv_label_set_text(pb.icon, iconGlyph);
    }
    if (text != nullptr && text[0] != '\0') {
        pb.label = lv_label_create(pb.btn);
        lv_obj_set_style_text_font(pb.label, textFont, 0);
        lv_label_set_text(pb.label, text);
    }
    applyPillStyle(pb, p);
    return pb;
}

inline lv_obj_t *makeCircleStepper(lv_obj_t *parent, lv_coord_t diameter, const char *symbol, const Palette &p,
                                   lv_coord_t extClick = 8) {
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_remove_style_all(btn);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(btn, diameter, diameter);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_width(btn, 1, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_border_color(btn, lv_color_hex(p.lineStrong), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(btn, lv_color_hex(p.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(btn, extClick);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_obj_set_style_text_font(lbl, diameter >= 46 ? &font_text_22b : &font_text_16b, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(p.fg), 0);
    lv_label_set_text(lbl, symbol);
    lv_obj_center(lbl);
    return btn;
}

inline void styleCircleStepper(lv_obj_t *btn, const Palette &p) {
    if (btn == nullptr)
        return;
    lv_obj_set_style_border_color(btn, lv_color_hex(p.lineStrong), LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_color(btn, lv_color_hex(p.bgAct), LV_PART_MAIN | LV_STATE_PRESSED);
    if (lv_obj_get_child_cnt(btn) > 0) {
        lv_obj_set_style_text_color(lv_obj_get_child(btn, 0), lv_color_hex(p.fg), 0);
    }
}

} // namespace ui8048
