#include "Charts8048.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <esp32-hal-psram.h>

namespace ui8048 {

namespace {
constexpr lv_coord_t CHART_SCALE = 1000;
constexpr lv_coord_t DOT_RADIUS = 3;
constexpr lv_coord_t PAD_LEFT = 24;
constexpr lv_coord_t PAD_TOP = 16;
constexpr lv_coord_t PAD_RIGHT = 8;
constexpr lv_coord_t PAD_BOTTOM = 10;
constexpr float PROFILE_STEP = 0.1f;
constexpr float PROFILE_MIN_RANGE = 10.0f;
constexpr uint32_t ZOOM_ANIM_MS = 400;
constexpr int32_t ZOOM_ANIM_STEPS = 1000;
// The shot chart has two scales, as fractions of its height: bar from 0 up to
// BAR_AREA_TOP, and a temperature strip with its own ticks above TEMP_BAND_BOTTOM.
// They overlap at the top only: on the default 12 bar axis the strip starts just above 10 bar.
constexpr float BAR_AREA_TOP = 0.92f;
constexpr float TEMP_BAND_BOTTOM = 0.78f;
constexpr float TEMP_BAND_MIN = 80.0f;
constexpr float TEMP_BAND_MAX = 100.0f;
constexpr lv_coord_t SHOT_PAD_LEFT = 32; // room for "100"

float applyEasing(float t, TransitionType type) {
    if (t <= 0.0f)
        return 0.0f;
    if (t >= 1.0f)
        return 1.0f;
    switch (type) {
    case TransitionType::LINEAR:
        return t;
    case TransitionType::EASE_IN:
        return t * t;
    case TransitionType::EASE_OUT:
        return 1.0f - (1.0f - t) * (1.0f - t);
    case TransitionType::EASE_IN_OUT:
        return t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
    default:
        return 1.0f;
    }
}

lv_coord_t scaleY(float value, float maxVal) {
    if (maxVal <= 0.001f)
        return 0;
    const int32_t s = lroundf((value / maxVal) * CHART_SCALE);
    return static_cast<lv_coord_t>(LV_CLAMP(0, s, CHART_SCALE));
}

// Temperatures outside the strip sit on its edge; the end label keeps the real value.
lv_coord_t scaleTempY(float celsius) {
    const float t = (celsius - TEMP_BAND_MIN) / (TEMP_BAND_MAX - TEMP_BAND_MIN);
    return scaleY(TEMP_BAND_BOTTOM + LV_CLAMP(0.0f, t, 1.0f) * (1.0f - TEMP_BAND_BOTTOM), 1.0f);
}

float growRange(float range, float value, float step) {
    while (value > range)
        range += step;
    return range;
}

void styleBaseChart(lv_obj_t *chart, uint16_t pointCnt) {
    lv_obj_remove_style_all(chart);
    lv_obj_clear_flag(chart, LV_OBJ_FLAG_SCROLLABLE);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, pointCnt);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, CHART_SCALE);
    lv_chart_set_div_line_count(chart, 0, 0);
    lv_obj_set_style_bg_opa(chart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_left(chart, PAD_LEFT, LV_PART_MAIN);
    lv_obj_set_style_pad_top(chart, PAD_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_right(chart, PAD_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(chart, PAD_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);
}

void drawAxisAndGrid(lv_obj_t *chart, lv_draw_ctx_t *drawCtx, const Palette &pal, float yRange,
                     float areaTop = 1.0f, bool tempStrip = false) {
    lv_area_t content;
    lv_obj_get_content_coords(chart, &content);
    const lv_coord_t h = lv_area_get_height(&content);
    if (h <= 0)
        return;

    lv_draw_line_dsc_t grid;
    lv_draw_line_dsc_init(&grid);
    grid.color = lv_color_hex(pal.line);
    grid.width = 1;
    grid.opa = LV_OPA_COVER;

    lv_draw_label_dsc_t lbl;
    lv_draw_label_dsc_init(&lbl);
    lbl.font = &font_num_14;
    lbl.color = lv_color_hex(pal.fg2);
    lbl.opa = LV_OPA_COVER;

    const lv_coord_t padLeft = lv_obj_get_style_pad_left(chart, LV_PART_MAIN);
    auto tick = [&](float ratio, float value) {
        const lv_coord_t y = content.y2 - static_cast<lv_coord_t>(lroundf(ratio * h));
        const lv_point_t p1 = {content.x1, y};
        const lv_point_t p2 = {content.x2, y};
        lv_draw_line(drawCtx, &grid, &p1, &p2);

        char buf[8];
        snprintf(buf, sizeof(buf), "%d", static_cast<int>(lroundf(value)));
        const lv_area_t ta = {static_cast<lv_coord_t>(content.x1 - padLeft), static_cast<lv_coord_t>(y - 8),
                              static_cast<lv_coord_t>(content.x1 - 6), static_cast<lv_coord_t>(y + 9)};
        lv_draw_label(drawCtx, &lbl, &ta, buf, nullptr);
    };
    const float step = yRange > 12.0f ? 4.0f : 3.0f;
    for (float v = 0.0f; v <= yRange + 0.01f; v += step) {
        const float ratio = v / yRange * areaTop;
        // A grown axis can put a bar tick on top of the strip's lower tick
        if (!tempStrip || fabsf(ratio - TEMP_BAND_BOTTOM) * h >= 16.0f)
            tick(ratio, v);
    }
    if (tempStrip) {
        lbl.color = lv_color_hex(pal.temp);
        tick(TEMP_BAND_BOTTOM, TEMP_BAND_MIN);
        tick(1.0f, TEMP_BAND_MAX);
    }
}

void drawPhaseMarker(lv_draw_ctx_t *drawCtx, const lv_area_t &content, const Palette &pal, lv_coord_t x,
                     lv_coord_t nextX, const char *name, lv_coord_t &lastLabelRight) {
    lv_draw_line_dsc_t vline;
    lv_draw_line_dsc_init(&vline);
    vline.color = lv_color_hex(pal.lineStrong);
    vline.width = 1;
    vline.opa = LV_OPA_80;
    vline.dash_width = 2;
    vline.dash_gap = 4;
    const lv_point_t top = {x, content.y1};
    const lv_point_t bot = {x, content.y2};
    lv_draw_line(drawCtx, &vline, &top, &bot);

    if (name == nullptr || name[0] == '\0')
        return;

    const lv_coord_t labelX = static_cast<lv_coord_t>(x + 5);
    const lv_coord_t rightLimit = static_cast<lv_coord_t>(LV_MIN(content.x2, nextX - 6));
    const lv_coord_t availW = static_cast<lv_coord_t>(rightLimit - labelX);
    if (labelX <= lastLabelRight + 6 || availW < 28)
        return;

    char fitted[24];
    const size_t fullLen = std::strlen(name);
    lv_coord_t textW = lv_txt_get_width(name, static_cast<uint32_t>(fullLen), &font_text_14, 0, LV_TEXT_FLAG_NONE);
    if (textW <= availW) {
        snprintf(fitted, sizeof(fitted), "%s", name);
    } else {
        // Trim ASCII characters cleanly and append ellipsis if at least 3 chars fit.
        static constexpr const char *ELLIPSIS = "\xE2\x80\xA6";
        size_t bestLen = 0;
        lv_coord_t bestW = 0;
        const size_t cap = LV_MIN(fullLen, sizeof(fitted) - 4);
        for (size_t n = cap; n >= 3; n--) {
            // Avoid splitting UTF-8 continuation bytes
            if ((static_cast<unsigned char>(name[n]) & 0xC0) == 0x80)
                continue;
            std::memcpy(fitted, name, n);
            std::memcpy(fitted + n, ELLIPSIS, 4);
            const lv_coord_t w = lv_txt_get_width(fitted, static_cast<uint32_t>(n + 3), &font_text_14, 0, LV_TEXT_FLAG_NONE);
            if (w <= availW) {
                bestLen = n;
                bestW = w;
                break;
            }
        }
        if (bestLen < 3)
            return;
        std::memcpy(fitted, name, bestLen);
        std::memcpy(fitted + bestLen, ELLIPSIS, 4);
        textW = bestW;
    }

    lv_draw_label_dsc_t lbl;
    lv_draw_label_dsc_init(&lbl);
    lbl.font = &font_text_14;
    lbl.color = lv_color_hex(pal.fg2);
    lbl.opa = LV_OPA_COVER;
    const lv_area_t ta = {labelX, static_cast<lv_coord_t>(content.y1 - 15),
                          static_cast<lv_coord_t>(LV_MIN(rightLimit, labelX + textW + 2)),
                          static_cast<lv_coord_t>(content.y1)};
    lv_draw_label(drawCtx, &lbl, &ta, fitted, nullptr);
    lastLabelRight = static_cast<lv_coord_t>(labelX + textW);
}
} // namespace

// ---------------- ProfileChart8048 ----------------

void ProfileChart8048::create(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, const Palette &palette) {
    pal = palette;
    wrapper = makeBox(parent, w, h);

    chart = lv_chart_create(wrapper);
    styleBaseChart(chart, PROFILE_CHART_POINTS);
    lv_obj_set_size(chart, w, h);

    series[0] = lv_chart_add_series(chart, lv_color_hex(pal.press), LV_CHART_AXIS_PRIMARY_Y);
    series[1] = lv_chart_add_series(chart, lv_color_hex(pal.flow), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < PROFILE_CHART_POINTS; j++)
            points[i][j] = LV_CHART_POINT_NONE;
        lv_chart_set_ext_y_array(chart, series[i], points[i]);
    }

    lv_obj_add_event_cb(chart, bgDrawCb, LV_EVENT_DRAW_MAIN_BEGIN, this);
    lv_obj_add_event_cb(chart, partDrawCb, LV_EVENT_DRAW_PART_BEGIN, this);

    simpleLabel = makeLabel(wrapper, "", &font_text_14, pal.fg2);
    lv_obj_center(simpleLabel);
    lv_obj_add_flag(simpleLabel, LV_OBJ_FLAG_HIDDEN);
}

void ProfileChart8048::setSize(lv_coord_t w, lv_coord_t h) {
    if (wrapper)
        lv_obj_set_size(wrapper, w, h);
    if (chart)
        lv_obj_set_size(chart, w, h);
}

void ProfileChart8048::applyTheme(const Palette &palette) {
    pal = palette;
    if (chart) {
        lv_chart_set_series_color(chart, series[0], lv_color_hex(pal.press));
        lv_chart_set_series_color(chart, series[1], lv_color_hex(pal.flow));
        lv_chart_refresh(chart);
    }
    if (simpleLabel)
        lv_obj_set_style_text_color(simpleLabel, lv_color_hex(pal.fg2), 0);
}

void ProfileChart8048::render(const Profile &profile) {
    if (chart == nullptr || simpleLabel == nullptr)
        return;

    if (profile.type != "pro" || profile.phases.empty()) {
        lv_obj_add_flag(chart, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(simpleLabel, LV_OBJ_FLAG_HIDDEN);
        const int totalS = static_cast<int>(lroundf(profile.getTotalDuration()));
        const unsigned phaseCnt = static_cast<unsigned>(profile.getPhaseCount());
        char buf[48];
        snprintf(buf, sizeof(buf), "%u %s · %d:%02d", phaseCnt, phaseCnt == 1 ? "phase" : "phases", totalS / 60,
                 totalS % 60);
        setTextIfChanged(simpleLabel, buf);
        return;
    }

    lv_obj_clear_flag(chart, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(simpleLabel, LV_OBJ_FLAG_HIDDEN);

    const float total = profile.getTotalDuration();
    float pressure[PROFILE_CHART_POINTS] = {};
    float flow[PROFILE_CHART_POINTS] = {};
    bool pMarks[PROFILE_CHART_POINTS] = {};
    phaseLabelCount = 0;
    for (int i = 0; i < MAX_PHASE_LABELS; i++) {
        phasePointIdx[i] = -1;
        phaseNames[i][0] = '\0';
    }

    bool phasePending = false;
    char pendingName[18] = {};
    int out = 0;
    float maxVal = PROFILE_MIN_RANGE;

    if (total > 0.0f) {
        size_t phaseIdx = 0;
        float time = 0.0f;
        float phaseTime = 0.0f;
        float curP = 0.0f, curF = 0.0f;
        float startP = 0.0f, startF = 0.0f;
        float effP = profile.phases[0].pumpAdvanced.pressure;
        float effF = profile.phases[0].pumpAdvanced.flow;

        while (phaseIdx < profile.phases.size() && out < PROFILE_CHART_POINTS) {
            const Phase &phase = profile.phases[phaseIdx];
            const bool simple = phase.pumpIsSimple;
            const bool isPressure = !simple && phase.pumpAdvanced.target == PumpTarget::PUMP_TARGET_PRESSURE;
            const float trans = phase.transition.duration > 0.0f ? phase.transition.duration : phase.duration;
            const float alpha = trans > 0.0f ? applyEasing(phaseTime / trans, phase.transition.type) : 1.0f;
            const float limP = simple ? 0.0f : phase.pumpAdvanced.pressure;
            const float limF = simple ? 0.0f : phase.pumpAdvanced.flow;
            curF = !simple && !isPressure ? startF + (effF - startF) * alpha : limF;
            curP = isPressure ? startP + (effP - startP) * alpha : limP;

            while (out < PROFILE_CHART_POINTS && time >= total * out / (PROFILE_CHART_POINTS - 1)) {
                pressure[out] = LV_MAX(curP, 0.0f);
                flow[out] = LV_MAX(curF, 0.0f);
                pMarks[out] = phasePending;
                if (phasePending && phaseLabelCount < MAX_PHASE_LABELS) {
                    phasePointIdx[phaseLabelCount] = out;
                    snprintf(phaseNames[phaseLabelCount], sizeof(phaseNames[0]), "%s", pendingName);
                    phaseLabelCount++;
                }
                phasePending = false;
                maxVal = LV_MAX(maxVal, LV_MAX(pressure[out], flow[out]));
                out++;
            }
            time += PROFILE_STEP;
            phaseTime += PROFILE_STEP;
            if (phaseTime >= phase.duration) {
                phaseTime = 0.0f;
                if (++phaseIdx < profile.phases.size()) {
                    phasePending = true;
                    snprintf(pendingName, sizeof(pendingName), "%s", profile.phases[phaseIdx].name.c_str());
                    startF = curF;
                    startP = curP;
                    const PumpAdvanced &next = profile.phases[phaseIdx].pumpAdvanced;
                    effF = next.flow == -1 ? curF : next.flow;
                    effP = next.pressure == -1 ? curP : next.pressure;
                }
            }
        }
    }

    yRange = growRange(PROFILE_MIN_RANGE, maxVal * 1.08f, 2.0f);
    for (int i = 0; i < PROFILE_CHART_POINTS; i++) {
        const bool valid = i < out;
        const bool lastValid = out > 0 && i >= out;
        const int src = lastValid ? out - 1 : i;
        points[0][i] = (valid || lastValid) ? scaleY(pressure[src], yRange) : LV_CHART_POINT_NONE;
        points[1][i] = (valid || lastValid) ? scaleY(flow[src], yRange) : LV_CHART_POINT_NONE;
        phaseMarks[i] = valid && pMarks[i];
    }
    lv_chart_refresh(chart);
}

void ProfileChart8048::bgDrawCb(lv_event_t *e) {
    auto *self = static_cast<ProfileChart8048 *>(lv_event_get_user_data(e));
    if (self == nullptr)
        return;
    lv_obj_t *chart = lv_event_get_target(e);
    lv_draw_ctx_t *drawCtx = lv_event_get_draw_ctx(e);
    drawAxisAndGrid(chart, drawCtx, self->pal, self->yRange);

    lv_area_t content;
    lv_obj_get_content_coords(chart, &content);
    const lv_coord_t w = lv_area_get_width(&content);
    lv_coord_t lastLabelRight = static_cast<lv_coord_t>(content.x1 - 10);
    for (int k = 0; k < self->phaseLabelCount; k++) {
        const int idx = self->phasePointIdx[k];
        if (idx <= 0 || idx >= PROFILE_CHART_POINTS)
            continue;
        const lv_coord_t x = static_cast<lv_coord_t>(content.x1 + w * idx / (PROFILE_CHART_POINTS - 1));
        lv_coord_t nextX = content.x2;
        if (k + 1 < self->phaseLabelCount && self->phasePointIdx[k + 1] > idx &&
            self->phasePointIdx[k + 1] < PROFILE_CHART_POINTS) {
            nextX = static_cast<lv_coord_t>(content.x1 + w * self->phasePointIdx[k + 1] / (PROFILE_CHART_POINTS - 1));
        }
        drawPhaseMarker(drawCtx, content, self->pal, x, nextX, self->phaseNames[k], lastLabelRight);
    }
}

void ProfileChart8048::partDrawCb(lv_event_t *e) {
    auto *dsc = lv_event_get_draw_part_dsc(e);
    auto *self = static_cast<ProfileChart8048 *>(lv_event_get_user_data(e));
    if (dsc == nullptr || self == nullptr || dsc->part != LV_PART_ITEMS || dsc->line_dsc == nullptr)
        return;
    const bool isFlow = dsc->sub_part_ptr == self->series[1];
    dsc->line_dsc->width = isFlow ? 2 : 3;
    dsc->line_dsc->opa = LV_OPA_COVER;
}

// ---------------- ShotChart8048 ----------------

void ShotChart8048::create(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, const Palette &palette) {
    pal = palette;
    chart = lv_chart_create(parent);
    styleBaseChart(chart, SHOT_CHART_POINTS);
    lv_obj_set_size(chart, w, h);

    lv_obj_set_style_pad_left(chart, SHOT_PAD_LEFT, LV_PART_MAIN);
    lv_obj_set_style_pad_right(chart, 88, LV_PART_MAIN);
    for (int s = 0; s < SER_COUNT; s++) {
        series[s] = lv_chart_add_series(chart, lv_color_hex(pal.fg), LV_CHART_AXIS_PRIMARY_Y);
        for (int j = 0; j < SHOT_CHART_POINTS; j++)
            points[s][j] = LV_CHART_POINT_NONE;
        lv_chart_set_ext_y_array(chart, series[s], points[s]);
    }

    applyTheme(palette);
    lv_obj_add_event_cb(chart, labelsCb, LV_EVENT_DRAW_MAIN_END, this);
    lv_obj_add_event_cb(chart, bgDrawCb, LV_EVENT_DRAW_MAIN_BEGIN, this);
    lv_obj_add_event_cb(chart, partDrawCb, LV_EVENT_DRAW_PART_BEGIN, this);
    lv_obj_add_event_cb(chart, partDrawCb, LV_EVENT_DRAW_PART_END, this);

    if (history == nullptr) {
        history = static_cast<Sample *>(ps_malloc(SHOT_HISTORY_POINTS * sizeof(Sample)));
        reset(12.0f);
    } else {
        render();
    }
}

void ShotChart8048::applyTheme(const Palette &palette) {
    pal = palette;
    if (chart == nullptr)
        return;
    const uint32_t colors[SER_COUNT] = {pal.flow, pal.press, pal.temp, pal.temp, pal.out, pal.fg2, pal.press};
    for (int s = 0; s < SER_COUNT; s++)
        lv_chart_set_series_color(chart, series[s], lv_color_hex(colors[s]));
    lv_chart_refresh(chart);
}

void ShotChart8048::reset(float initialRange) {
    lv_anim_del(this, zoomAnimCb);
    historyStart = 0;
    historyCount = 0;
    pendingPhase = false;
    pendingPhaseName[0] = '\0';
    yRange = initialRange > 0.0f ? initialRange : 12.0f;
    maxPressure = 0.0f;
    flowSum = 0.0f;
    flowSamples = 0;
    zoom = 0.0f;
    render();
}

void ShotChart8048::markPhase(const char *phaseName) {
    pendingPhase = true;
    snprintf(pendingPhaseName, sizeof(pendingPhaseName), "%s", phaseName ? phaseName : "");
}

void ShotChart8048::pushSample(float pressure, float targetPressure, float flow, float temp, float targetTemp,
                               float weightFlow, float weight) {
    if (history == nullptr)
        return;
    maxPressure = LV_MAX(maxPressure, pressure);
    flowSum += flow;
    flowSamples++;

    if (historyCount == SHOT_HISTORY_POINTS) {
        historyStart = (historyStart + 1) % SHOT_HISTORY_POINTS;
        historyCount--;
    }
    Sample &dst = history[(historyStart + historyCount) % SHOT_HISTORY_POINTS];
    dst.values[SER_TARGET_PRESSURE] = targetPressure > 0.0f ? targetPressure : NAN;
    dst.values[SER_FLOW] = flow;
    dst.values[SER_PRESSURE] = pressure;
    dst.values[SER_TEMP] = temp;
    dst.values[SER_TARGET_TEMP] = targetTemp;
    dst.values[SER_WEIGHT_FLOW] = weightFlow;
    dst.values[SER_WEIGHT] = weight / 10.0f;
    for (int s = 0; s < SER_COUNT; s++) {
        if (s != SER_TEMP && s != SER_TARGET_TEMP && std::isfinite(dst.values[s]))
            yRange = growRange(yRange, dst.values[s], 3.0f);
    }
    dst.phaseStart = pendingPhase;
    snprintf(dst.phaseName, sizeof(dst.phaseName), "%s", pendingPhase ? pendingPhaseName : "");
    pendingPhase = false;
    pendingPhaseName[0] = '\0';
    historyCount++;
    render();
}

void ShotChart8048::finishAndZoomOut() {
    live = false;
    lv_anim_del(this, zoomAnimCb);
    if (historyCount <= SHOT_CHART_POINTS) {
        zoom = 1.0f;
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, this);
    lv_anim_set_exec_cb(&a, zoomAnimCb);
    lv_anim_set_values(&a, 0, ZOOM_ANIM_STEPS);
    lv_anim_set_time(&a, ZOOM_ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
}

void ShotChart8048::zoomAnimCb(void *var, int32_t value) {
    auto *self = static_cast<ShotChart8048 *>(var);
    self->zoom = static_cast<float>(value) / ZOOM_ANIM_STEPS;
    self->render();
}

void ShotChart8048::render() {
    if (chart == nullptr)
        return;
    const int total = history != nullptr ? historyCount : 0;
    const int count = LV_MIN(total, SHOT_CHART_POINTS);
    const float windowStart = (total - count) * (1.0f - zoom);
    const float step = count > 1 ? (total - 1 - windowStart) / (count - 1) : 0.0f;

    int prev = -1;
    for (int j = 0; j < SHOT_CHART_POINTS; j++) {
        phaseMarks[j] = false;
        visiblePhaseNames[j][0] = '\0';
        if (j >= count) {
            for (int s = 0; s < SER_COUNT; s++)
                points[s][j] = LV_CHART_POINT_NONE;
            continue;
        }
        const int pick = j == count - 1 ? total - 1 : static_cast<int>(lroundf(windowStart + j * step));
        bool skippedGap[SER_COUNT] = {};
        for (int k = prev < 0 ? pick : prev + 1; k <= pick; k++) {
            const Sample &sk = history[(historyStart + k) % SHOT_HISTORY_POINTS];
            // Preserve dropouts even when zooming out skips the missing sample.
            for (int s = 0; k < pick && s < SER_COUNT; s++)
                skippedGap[s] |= !std::isfinite(sk.values[s]);
            if (sk.phaseStart) {
                phaseMarks[j] = true;
                snprintf(visiblePhaseNames[j], sizeof(visiblePhaseNames[0]), "%s", sk.phaseName);
            }
        }
        prev = pick;
        const Sample &sm = history[(historyStart + pick) % SHOT_HISTORY_POINTS];
        for (int s = 0; s < SER_COUNT; s++) {
            const bool missing = skippedGap[s] || !std::isfinite(sm.values[s]);
            const bool temperature = s == SER_TEMP || s == SER_TARGET_TEMP;
            points[s][j] = missing       ? LV_CHART_POINT_NONE
                           : temperature ? scaleTempY(sm.values[s])
                                         : scaleY(sm.values[s] * BAR_AREA_TOP, yRange);
        }
    }
    pointCount = static_cast<uint16_t>(count);
    lv_chart_refresh(chart);
}

void ShotChart8048::bgDrawCb(lv_event_t *e) {
    auto *self = static_cast<ShotChart8048 *>(lv_event_get_user_data(e));
    if (self == nullptr)
        return;
    lv_obj_t *chart = lv_event_get_target(e);
    lv_draw_ctx_t *drawCtx = lv_event_get_draw_ctx(e);
    drawAxisAndGrid(chart, drawCtx, self->pal, self->yRange, BAR_AREA_TOP, true);

    lv_area_t content;
    lv_obj_get_content_coords(chart, &content);
    const lv_coord_t w = lv_area_get_width(&content);
    lv_coord_t lastLabelRight = static_cast<lv_coord_t>(content.x1 - 10);
    for (int j = 1; j < self->pointCount; j++) {
        if (!self->phaseMarks[j])
            continue;
        const lv_coord_t x = static_cast<lv_coord_t>(content.x1 + w * j / (SHOT_CHART_POINTS - 1));
        lv_coord_t nextX = content.x2;
        for (int j2 = j + 1; j2 < self->pointCount; j2++) {
            if (self->phaseMarks[j2]) {
                nextX = static_cast<lv_coord_t>(content.x1 + w * j2 / (SHOT_CHART_POINTS - 1));
                break;
            }
        }
        drawPhaseMarker(drawCtx, content, self->pal, x, nextX, self->visiblePhaseNames[j], lastLabelRight);
    }
}

void ShotChart8048::formatEndLabel(int series, float value, char *buf, size_t len) {
    if (!std::isfinite(value)) {
        snprintf(buf, len, "--");
        return;
    }
    switch (series) {
    case SER_PRESSURE:
        snprintf(buf, len, "%.1f bar", value);
        break;
    case SER_FLOW:
        snprintf(buf, len, "%.1f ml/s", value);
        break;
    case SER_TEMP:
        snprintf(buf, len, "%.1f °C", value);
        break;
    case SER_WEIGHT_FLOW:
        snprintf(buf, len, "%.1f g/s", value);
        break;
    case SER_WEIGHT:
        snprintf(buf, len, "%.1f g", value * 10.0f); // stored /10 to share the bar axis
        break;
    default:
        snprintf(buf, len, "%.1f", value);
        break;
    }
}

void ShotChart8048::labelsCb(lv_event_t *e) {
    auto *self = static_cast<ShotChart8048 *>(lv_event_get_user_data(e));
    if (self->pointCount < 2)
        return;
    lv_area_t area;
    lv_obj_get_content_coords(self->chart, &area);
    const int last = self->pointCount - 1;
    const int x = area.x1 + last * lv_area_get_width(&area) / (SHOT_CHART_POINTS - 1) + 8;
    struct Label {
        int y;
        int series;
    } labels[SER_COUNT];
    int count = 0;
    for (int s = 0; s < SER_COUNT; s++) {
        // Targets are explained by the legend; label only measured traces.
        if (s == SER_TARGET_PRESSURE || s == SER_TARGET_TEMP)
            continue;
        const auto value = self->points[s][last];
        if (value == LV_CHART_POINT_NONE)
            continue;
        const int y = area.y2 - value * lv_area_get_height(&area) / CHART_SCALE;
        int pos = count++;
        while (pos && labels[pos - 1].y > y) {
            labels[pos] = labels[pos - 1];
            pos--;
        }
        labels[pos] = {y, s};
    }

    lv_draw_label_dsc_t text;
    lv_draw_label_dsc_init(&text);
    text.font = &font_text_16b;
    constexpr int spacing = 21;
    const Sample &latest = self->history[(self->historyStart + self->historyCount - 1) % SHOT_HISTORY_POINTS];
    int top = area.y1;
    char buf[20];
    for (int i = 0; i < count; i++) {
        const int s = labels[i].series;
        const int bottom = area.y2 - (count - i - 1) * spacing;
        const int y = LV_CLAMP(top, labels[i].y, bottom);
        top = y + spacing;
        formatEndLabel(s, latest.values[s], buf, sizeof(buf));
        text.color = self->series[s]->color;
        lv_area_t box;
        lv_area_set(&box, x, y - 10, x + 84, y + 10);
        lv_draw_label(lv_event_get_draw_ctx(e), &text, &box, buf, nullptr);
    }
}

void ShotChart8048::partDrawCb(lv_event_t *e) {
    auto *dsc = lv_event_get_draw_part_dsc(e);
    auto *self = static_cast<ShotChart8048 *>(lv_event_get_user_data(e));
    if (dsc == nullptr || self == nullptr || dsc->part != LV_PART_ITEMS || dsc->line_dsc == nullptr ||
        dsc->sub_part_ptr == nullptr)
        return;

    int idx = -1;
    for (int s = 0; s < SER_COUNT; s++) {
        if (self->series[s] == dsc->sub_part_ptr) {
            idx = s;
            break;
        }
    }
    if (idx < 0)
        return;

    if (lv_event_get_code(e) == LV_EVENT_DRAW_PART_BEGIN) {
        if (idx == SER_TARGET_PRESSURE || idx == SER_TARGET_TEMP) {
            dsc->line_dsc->width = 2;
            dsc->line_dsc->dash_width = 0;
            dsc->line_dsc->dash_gap = 0;
            // LVGL only dashes level lines, so dash by sample interval (about five pixels) to cover
            // sloping targets. Pressure gets the longer dash.
            const bool gap = idx == SER_TARGET_PRESSURE ? dsc->id % 3 == 2 : dsc->id % 2 == 1;
            dsc->line_dsc->opa = gap ? LV_OPA_TRANSP : LV_OPA_90;
        } else {
            dsc->line_dsc->width = idx == SER_PRESSURE ? 3 : 2;
            dsc->line_dsc->dash_width = 0;
            dsc->line_dsc->dash_gap = 0;
            dsc->line_dsc->opa = LV_OPA_COVER;
        }
        return;
    }

    // Endpoint dots on measured traces
    if (idx == SER_TARGET_PRESSURE || idx == SER_TARGET_TEMP || dsc->p2 == nullptr || self->pointCount < 2 ||
        dsc->id != static_cast<uint32_t>(self->pointCount - 2))
        return;
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.radius = LV_RADIUS_CIRCLE;
    dot.bg_color = dsc->line_dsc->color;
    dot.bg_opa = LV_OPA_COVER;
    const lv_area_t area = {static_cast<lv_coord_t>(dsc->p2->x - DOT_RADIUS),
                            static_cast<lv_coord_t>(dsc->p2->y - DOT_RADIUS),
                            static_cast<lv_coord_t>(dsc->p2->x + DOT_RADIUS),
                            static_cast<lv_coord_t>(dsc->p2->y + DOT_RADIUS)};
    lv_draw_rect(dsc->draw_ctx, &dot, &area);
}

} // namespace ui8048
