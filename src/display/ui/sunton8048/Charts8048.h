#pragma once

#include <display/models/profile.h>
#include <display/ui/sunton8048/Theme8048.h>
#include <lvgl.h>

namespace ui8048 {

constexpr int PROFILE_CHART_POINTS = 100;
constexpr int SHOT_CHART_POINTS = 120;
constexpr int SHOT_HISTORY_POINTS = 480;
constexpr unsigned long SHOT_SAMPLE_INTERVAL_MS = 250;

class ProfileChart8048 {
  public:
    void create(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, const Palette &palette);
    void render(const Profile &profile);
    void applyTheme(const Palette &palette);
    void setSize(lv_coord_t w, lv_coord_t h);
    lv_obj_t *root() const { return wrapper; }

  private:
    static void bgDrawCb(lv_event_t *e);
    static void partDrawCb(lv_event_t *e);

    lv_obj_t *wrapper = nullptr;
    lv_obj_t *chart = nullptr;
    lv_obj_t *simpleLabel = nullptr;
    lv_chart_series_t *series[2] = {};
    lv_coord_t points[2][PROFILE_CHART_POINTS] = {};
    bool phaseMarks[PROFILE_CHART_POINTS] = {};
    static constexpr int MAX_PHASE_LABELS = 8;
    char phaseNames[MAX_PHASE_LABELS][18] = {};
    int phasePointIdx[MAX_PHASE_LABELS] = {-1, -1, -1, -1, -1, -1, -1, -1};
    int phaseLabelCount = 0;
    float yRange = 10.0f;
    Palette pal = PALETTE_DARK;
};

class ShotChart8048 {
  public:
    enum Series {
        // Drawing order: the last series is painted on top.
        SER_FLOW = 0,
        SER_PRESSURE,
        SER_TEMP,
        SER_TARGET_TEMP,
        SER_WEIGHT_FLOW,
        SER_WEIGHT,
        SER_TARGET_PRESSURE,
        SER_COUNT,
    };

    void create(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, const Palette &palette);
    void applyTheme(const Palette &palette);

    void reset(float initialRange = 12.0f);
    void markPhase(const char *phaseName);
    void pushSample(float pressure, float targetPressure, float flow, float temp, float targetTemp,
                    float weightFlow, float weight);
    void finishAndZoomOut();
    void render();

    float getMaxPressure() const { return maxPressure; }
    float getAvgFlow() const { return flowSamples > 0 ? flowSum / flowSamples : 0.0f; }
    bool isLive() const { return live; }
    void setLive(bool v) { live = v; }
    lv_obj_t *root() const { return chart; }

  private:
    struct Sample {
        float values[SER_COUNT];
        bool phaseStart;
        char phaseName[16];
    };

    static void bgDrawCb(lv_event_t *e);
    static void partDrawCb(lv_event_t *e);
    static void labelsCb(lv_event_t *e);
    static void formatEndLabel(int series, float value, char *buf, size_t len);
    static void zoomAnimCb(void *var, int32_t value);

    lv_obj_t *chart = nullptr;
    lv_chart_series_t *series[SER_COUNT] = {};
    lv_coord_t points[SER_COUNT][SHOT_CHART_POINTS] = {};
    bool phaseMarks[SHOT_CHART_POINTS] = {};
    char visiblePhaseNames[SHOT_CHART_POINTS][16] = {};
    uint16_t pointCount = 0;

    Sample *history = nullptr;
    uint16_t historyStart = 0;
    uint16_t historyCount = 0;
    bool pendingPhase = false;
    char pendingPhaseName[16] = {};

    float yRange = 12.0f;
    float maxPressure = 0.0f;
    float flowSum = 0.0f;
    uint16_t flowSamples = 0;
    bool live = false;
    float zoom = 0.0f;
    Palette pal = PALETTE_DARK;
};

} // namespace ui8048
