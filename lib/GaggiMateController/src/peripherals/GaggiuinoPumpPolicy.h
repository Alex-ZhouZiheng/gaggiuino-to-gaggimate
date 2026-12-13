#pragma once

struct PumpRefreshAction {
    bool clearOutput;
    bool resetController;
};

constexpr bool pumpPressureOff(bool pressureMode, bool flowMode, float pressure, float threshold) {
    return (pressureMode || (flowMode && pressure > 0.0f)) && pressure < threshold;
}

constexpr PumpRefreshAction pumpRefreshAction(bool changedMode, bool invalidated, bool pressureOff) {
    if (changedMode || invalidated)
        return {true, true};
    if (pressureOff)
        return {true, false};
    return {false, false};
}
