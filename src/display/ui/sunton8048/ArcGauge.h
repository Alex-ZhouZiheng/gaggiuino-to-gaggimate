#pragma once

#include <display/ui/sunton8048/Theme8048.h>
#include <lvgl.h>

namespace ui8048 {

// 240-degree precision arc gauge with 25 radial ticks, active value arc,
// outer setpoint notch, centered value + unit, an optional status line under
// the value, and a caption in the arc's bottom gap.
class ArcGauge {
  public:
    // Which data colour the value arc uses.
    enum class Role { Temp, Press };

    // unitInline puts the unit after the value ("93.0 °C") instead of under it.
    void create(lv_obj_t *parent, lv_coord_t size, float minVal, float maxVal, const char *unit, const char *label,
                Role role, const Palette &palette, bool unitInline = false);
    // A target outside [min, max] hides the setpoint notch.
    void setValues(float currentVal, float targetVal, const char *valueText, const char *captionText);
    void setRange(float minVal, float maxVal);
    // Status line under the value, e.g. "Heating". Empty text hides it.
    void setStatus(const char *text, uint32_t colorHex);
    // Alert paints the value arc and the value in the danger colour.
    void setAlert(bool alert);
    void applyTheme(const Palette &palette);
    lv_obj_t *root() const { return container; }

  private:
    static void drawCb(lv_event_t *e);
    void onDraw(lv_draw_ctx_t *drawCtx);
    void applyValueColor();

    lv_obj_t *container = nullptr;
    lv_obj_t *valueRow = nullptr;
    lv_obj_t *valueLabel = nullptr;
    lv_obj_t *unitLabel = nullptr;
    lv_obj_t *statusRow = nullptr;
    lv_obj_t *statusDot = nullptr;
    lv_obj_t *statusLabel = nullptr;
    lv_obj_t *captionLabel = nullptr;

    lv_coord_t gaugeSize = 136;
    float minV = 0.0f;
    float maxV = 100.0f;
    float curV = 0.0f;
    float tgtV = 0.0f;
    bool alertOn = false;
    uint32_t statusColor = 0;
    Role roleKind = Role::Temp;
    Palette pal = PALETTE_DARK;
};

} // namespace ui8048
