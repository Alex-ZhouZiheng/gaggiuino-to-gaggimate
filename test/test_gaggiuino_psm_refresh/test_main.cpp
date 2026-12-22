#include <unity.h>

#include <cstdint>

#include "../../lib/Stm32EspCompat/src/GaggiuinoPsmState.h"
#include "PressureController/PressureController.h"
#include "peripherals/GaggiuinoPumpPolicy.h"
#include "peripherals/PressureTiming.h"

namespace {

enum class Mode { POWER, PRESSURE, FLOW };

struct PumpRig {
    GaggiuinoPsmState state{};
    unsigned duty = 0; // 0.1 % steps
    unsigned divider = 1;
    bool authorized = false;
    Mode mode = Mode::POWER;
    float pressure = 0.0f;
    float flow = 0.0f;
    bool resetRequested = false;
    uint32_t clearCount = 0;

    void stop() {
        duty = 0;
        authorized = false;
        state.clear();
        ++clearCount;
        mode = Mode::POWER;
        pressure = 0.0f;
        flow = 0.0f;
        resetRequested = true;
    }

    void setDuty(unsigned value) {
        if (!authorized || value > GaggiuinoPsmState::FULL) {
            stop();
            return;
        }
        duty = value;
        if (value == 0) {
            state.clear();
            ++clearCount;
        }
    }

    void command(Mode newMode, float newPower, float newPressure, float newFlow, bool invalidated = false) {
        const bool wanted =
            newMode == Mode::POWER ? newPower > 0.0f : (newMode == Mode::FLOW ? newFlow > 0.0f : newPressure > 0.0f);
        if (!wanted) {
            stop();
            return;
        }
        authorized = true;
        const bool changedMode = (mode != newMode);
        const bool pressureOff = pumpPressureOff(newMode == Mode::PRESSURE, newMode == Mode::FLOW, newPressure,
                                                 PressureController::kPressureOffThreshold);
        const PumpRefreshAction action = pumpRefreshAction(changedMode, invalidated, pressureOff);
        if (action.clearOutput) {
            setDuty(0);
        }
        if (action.resetController) {
            resetRequested = true;
        }
        mode = newMode;
        pressure = newPressure;
        flow = newFlow;
        if (newMode == Mode::POWER) {
            setDuty(GaggiuinoPsmState::fromPercent(newPower));
        }
    }

    bool edge() {
        if (!authorized || duty == 0) {
            return false;
        }
        return state.advance(duty, divider);
    }
};

struct MatrixResult {
    uint64_t groups = 0;
    uint64_t sumDuty = 0;
    uint64_t firedGroups = 0;
    uint64_t firedEdges = 0;
    uint64_t firstHalfFired = 0;
    uint64_t secondHalfFired = 0;
};

MatrixResult runContinuousRefresh(unsigned mainsHz, unsigned divider, PressureControlRate controlRate, Mode mode,
                                  unsigned startDuty, bool rampDuty, bool commandFirstOnTie, uint32_t cmdOffsetTicks,
                                  uint32_t ctrlOffsetTicks, unsigned durationSec) {
    // 6000 ticks/sec makes 50, 60, 100, 120 Hz and integer milliseconds exact.
    constexpr uint32_t kTicksPerSec = 6000;
    constexpr uint32_t kTicksPerMs = 6;
    const uint32_t edgeFreq = mainsHz * divider;
    const uint32_t edgePeriodTicks = kTicksPerSec / edgeFreq;
    const uint32_t cmdPeriodTicks = 100 * kTicksPerMs; // 100 ms display refresh
    const uint32_t totalTicks = durationSec * kTicksPerSec;

    PumpRig rig;
    rig.divider = divider;

    float target = 1.0f;
    rig.command(mode, 0.0f, mode == Mode::PRESSURE ? target : 9.0f, mode == Mode::FLOW ? target : 0.0f);
    rig.setDuty(startDuty);

    uint32_t nextEdge = edgePeriodTicks;
    uint32_t nextCmd = cmdOffsetTicks == 0 ? cmdPeriodTicks : cmdOffsetTicks;
    uint8_t ctrlIndex = 0;
    uint32_t nextCtrl = ctrlOffsetTicks == 0 ? pressureControlIntervalMs(controlRate, ctrlIndex) * kTicksPerMs
                                             : ctrlOffsetTicks;

    unsigned currentDuty = startDuty;
    uint32_t cmdStep = 0;
    MatrixResult res{};

    auto doCommand = [&]() {
        ++cmdStep;
        target = 1.0f + 0.05f * static_cast<float>(cmdStep % 160);
        rig.command(mode, 0.0f, mode == Mode::PRESSURE ? target : 9.0f, mode == Mode::FLOW ? target : 0.0f);
        nextCmd += cmdPeriodTicks;
    };

    auto doControl = [&]() {
        if (rampDuty) {
            currentDuty = 50u + ((currentDuty - 50u + 7u) % 251u); // 5.0..30.0 %
        }
        rig.setDuty(currentDuty);
        ctrlIndex = (ctrlIndex + 1) % 3;
        nextCtrl += pressureControlIntervalMs(controlRate, ctrlIndex) * kTicksPerMs;
    };

    auto doEdge = [&]() {
        const unsigned phaseBefore = rig.state.phase;
        const unsigned dutyBefore = rig.duty;
        const bool fired = rig.edge();
        if (phaseBefore == 0) {
            ++res.groups;
            res.sumDuty += dutyBefore;
            if (fired) {
                ++res.firedGroups;
                ++res.firstHalfFired;
            }
        } else if (fired) {
            ++res.secondHalfFired;
        }
        if (fired) {
            ++res.firedEdges;
        }
        nextEdge += edgePeriodTicks;
    };

    while (true) {
        uint32_t t = nextEdge;
        if (nextCmd < t)
            t = nextCmd;
        if (nextCtrl < t)
            t = nextCtrl;
        if (t > totalTicks)
            break;

        if (commandFirstOnTie) {
            if (nextCmd == t)
                doCommand();
            if (nextCtrl == t)
                doControl();
            if (nextEdge == t)
                doEdge();
        } else {
            if (nextEdge == t)
                doEdge();
            if (nextCmd == t)
                doCommand();
            if (nextCtrl == t)
                doControl();
        }
    }

    return res;
}

} // namespace

static void test_pressure_refresh_preserves_residue() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 3.0f, 0.0f);
    rig.setDuty(200);

    // 4 complete groups (8 edges) accumulate residue = 800, no fire yet.
    for (int i = 0; i < 8; ++i) {
        TEST_ASSERT_FALSE(rig.edge());
    }
    TEST_ASSERT_EQUAL_UINT(800, rig.state.residue);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);

    // Same-mode pressure refresh must keep duty and residue.
    rig.command(Mode::PRESSURE, 0.0f, 3.2f, 0.0f);
    TEST_ASSERT_EQUAL_UINT(200, rig.duty);
    TEST_ASSERT_EQUAL_UINT(800, rig.state.residue);

    // Next group reaches 1000 and fires both half-waves.
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
}

static void test_flow_refresh_preserves_residue() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::FLOW, 0.0f, 9.0f, 1.5f);
    rig.setDuty(250);

    // 3 complete groups (6 edges) -> residue = 750.
    for (int i = 0; i < 6; ++i) {
        TEST_ASSERT_FALSE(rig.edge());
    }
    TEST_ASSERT_EQUAL_UINT(750, rig.state.residue);

    // Same-mode flow refresh keeps residue and duty.
    rig.command(Mode::FLOW, 0.0f, 9.0f, 1.8f);
    TEST_ASSERT_EQUAL_UINT(250, rig.duty);
    TEST_ASSERT_EQUAL_UINT(750, rig.state.residue);

    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_TRUE(rig.edge());
}

static void test_secondary_limit_refresh_preserves_state() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 2.0f);
    rig.setDuty(500);

    // 1st group -> residue 500, no fire.
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);

    // Change only flow limit in PRESSURE mode.
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 2.5f);
    TEST_ASSERT_EQUAL_UINT(500, rig.duty);
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);

    // Next group fires both halves.
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_TRUE(rig.edge());

    // Change only pressure limit in FLOW mode (above 0.2 bar).
    rig.command(Mode::FLOW, 0.0f, 8.0f, 2.0f);
    rig.setDuty(500);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    rig.command(Mode::FLOW, 0.0f, 7.0f, 2.0f);
    TEST_ASSERT_EQUAL_UINT(500, rig.duty);
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_TRUE(rig.edge());
}

static void test_repeat_command_preserves_pending_pair() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 5.0f, 0.0f);
    rig.setDuty(1000);

    // First half-wave fires; phase becomes 1, fire stays true.
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(1, rig.state.phase);
    TEST_ASSERT_TRUE(rig.state.fire);

    // Repeating identical command between half-waves must not break the pair.
    rig.command(Mode::PRESSURE, 0.0f, 5.0f, 0.0f);
    TEST_ASSERT_EQUAL_UINT(1, rig.state.phase);
    TEST_ASSERT_TRUE(rig.state.fire);
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);
}

static void test_positive_duty_update_between_halves() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 5.0f, 0.0f);
    rig.setDuty(1000);

    // First half-wave decides fire=true.
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(1, rig.state.phase);

    // Lower positive duty between halves: second half must still use original fire=true.
    rig.setDuty(100);
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);

    // Subsequent group uses new duty=100 (10 %).
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(100, rig.state.residue);
}

static void test_fractional_power_is_delivered() {
    const float powers[] = {0.4f, 3.9f, 5.9f, 10.9f, 35.7f, 67.9f, 99.9f, 100.0f};
    for (unsigned divider : {1u, 2u}) {
        for (float power : powers) {
            PumpRig rig;
            rig.divider = divider;
            rig.command(Mode::POWER, power, 0.0f, 0.0f);
            unsigned fired = 0;
            for (unsigned i = 0; i < 1000 * divider; ++i)
                fired += rig.edge();
            TEST_ASSERT_EQUAL_UINT(static_cast<unsigned>(power * 10.0f + 0.5f) * divider, fired);
        }
    }
}

static void test_duty_conversion_limits() {
    TEST_ASSERT_EQUAL_UINT(0, GaggiuinoPsmState::fromPercent(0.0f));
    TEST_ASSERT_EQUAL_UINT(0, GaggiuinoPsmState::fromPercent(0.04f));
    TEST_ASSERT_EQUAL_UINT(1, GaggiuinoPsmState::fromPercent(0.1f));
    TEST_ASSERT_EQUAL_UINT(GaggiuinoPsmState::FULL, GaggiuinoPsmState::fromPercent(99.99f));
    TEST_ASSERT_EQUAL_UINT(GaggiuinoPsmState::FULL, GaggiuinoPsmState::fromPercent(100.0f));
    TEST_ASSERT_EQUAL_UINT(6, GaggiuinoPsmState::toPercent(59));
    TEST_ASSERT_EQUAL_UINT(100, GaggiuinoPsmState::toPercent(GaggiuinoPsmState::FULL));
}

static void test_refresh_matrix_constant_duty() {
    const unsigned mainsList[] = {50, 60};
    const unsigned divList[] = {1, 2};
    const PressureControlRate rateList[] = {PressureControlRate::Hz50, PressureControlRate::Hz60};
    const Mode modeList[] = {Mode::PRESSURE, Mode::FLOW};
    const unsigned dutyList[] = {4, 39, 50, 59, 100, 109, 150, 200, 250, 300};

    for (unsigned mains : mainsList) {
        for (unsigned div : divList) {
            for (PressureControlRate rate : rateList) {
                for (Mode mode : modeList) {
                    for (unsigned duty : dutyList) {
                        for (int tie = 0; tie < 2; ++tie) {
                            const uint32_t cmdOffset = tie == 0 ? 0 : 13;
                            const uint32_t ctrlOffset = tie == 0 ? 0 : 7;
                            const MatrixResult res = runContinuousRefresh(mains, div, rate, mode, duty, false,
                                                                          tie == 0, cmdOffset, ctrlOffset, 10);
                            const uint64_t expectedGroups = res.sumDuty / GaggiuinoPsmState::FULL;
                            TEST_ASSERT_EQUAL_UINT64(10u * mains, res.groups);
                            TEST_ASSERT_EQUAL_UINT64(expectedGroups, res.firedGroups);
                            if (div == 2) {
                                TEST_ASSERT_EQUAL_UINT64(res.firstHalfFired, res.secondHalfFired);
                                TEST_ASSERT_EQUAL_UINT64(2 * res.firedGroups, res.firedEdges);
                            } else {
                                TEST_ASSERT_EQUAL_UINT64(res.firedGroups, res.firedEdges);
                            }
                        }
                    }
                }
            }
        }
    }
}

static void test_refresh_matrix_ramp_duty() {
    const unsigned mainsList[] = {50, 60};
    const unsigned divList[] = {1, 2};
    const PressureControlRate rateList[] = {PressureControlRate::Hz50, PressureControlRate::Hz60};
    const Mode modeList[] = {Mode::PRESSURE, Mode::FLOW};

    for (unsigned mains : mainsList) {
        for (unsigned div : divList) {
            for (PressureControlRate rate : rateList) {
                for (Mode mode : modeList) {
                    for (int tie = 0; tie < 2; ++tie) {
                        const MatrixResult res = runContinuousRefresh(mains, div, rate, mode, 50, true, tie == 0,
                                                                      tie == 0 ? 0 : 19, tie == 0 ? 0 : 11, 10);
                        const uint64_t expectedGroups = res.sumDuty / GaggiuinoPsmState::FULL;
                        TEST_ASSERT_EQUAL_UINT64(10u * mains, res.groups);
                        TEST_ASSERT_EQUAL_UINT64(expectedGroups, res.firedGroups);
                        TEST_ASSERT_TRUE(res.firedGroups > 0);
                        if (div == 2) {
                            TEST_ASSERT_EQUAL_UINT64(res.firstHalfFired, res.secondHalfFired);
                            TEST_ASSERT_EQUAL_UINT64(2 * res.firedGroups, res.firedEdges);
                        } else {
                            TEST_ASSERT_EQUAL_UINT64(res.firedGroups, res.firedEdges);
                        }
                    }
                }
            }
        }
    }
}

static void test_mode_change_clears_state() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f);
    rig.setDuty(1000);
    TEST_ASSERT_TRUE(rig.edge()); // phase=1, fire=true
    rig.resetRequested = false;

    rig.command(Mode::FLOW, 0.0f, 9.0f, 2.0f);
    TEST_ASSERT_EQUAL_UINT(0, rig.duty);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);
    TEST_ASSERT_FALSE(rig.state.fire);
    TEST_ASSERT_TRUE(rig.resetRequested);
}

static void test_invalidated_token_clears_state() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f);
    rig.setDuty(600);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(600, rig.state.residue);
    rig.resetRequested = false;

    // Same mode and target, but previous command token was invalidated.
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f, /*invalidated=*/true);
    TEST_ASSERT_EQUAL_UINT(0, rig.duty);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);
    TEST_ASSERT_FALSE(rig.state.fire);
    TEST_ASSERT_TRUE(rig.resetRequested);
}

static void test_explicit_stop_discards_pending_half() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f);
    rig.setDuty(1000);

    // First half fires.
    TEST_ASSERT_TRUE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(1, rig.state.phase);
    TEST_ASSERT_TRUE(rig.state.fire);

    // Explicit stop immediately clears state and never emits a completion half-wave.
    rig.command(Mode::POWER, 0.0f, 0.0f, 0.0f);
    TEST_ASSERT_FALSE(rig.authorized);
    TEST_ASSERT_EQUAL_UINT(0, rig.duty);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_FALSE(rig.state.fire);
    TEST_ASSERT_FALSE(rig.edge());
}

static void test_zero_duty_clears_state() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f);
    rig.setDuty(600);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(600, rig.state.residue);

    rig.setDuty(0);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);
    TEST_ASSERT_FALSE(rig.state.fire);
    TEST_ASSERT_FALSE(rig.edge());
}

static void test_low_pressure_cutoff() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 5.0f, 0.0f);
    rig.setDuty(500);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);
    rig.resetRequested = false;

    // PRESSURE with 0 < pressure < 0.2 synchronously clears output without forcing resetController.
    rig.command(Mode::PRESSURE, 0.0f, 0.1f, 0.0f);
    TEST_ASSERT_EQUAL_UINT(0, rig.duty);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_FALSE(rig.resetRequested);

    // FLOW with pressure == 0 means no pressure limit -> must NOT trigger pressureOff.
    rig.command(Mode::FLOW, 0.0f, 0.0f, 2.0f);
    rig.setDuty(500);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);
    rig.command(Mode::FLOW, 0.0f, 0.0f, 2.5f);
    TEST_ASSERT_EQUAL_UINT(500, rig.duty);
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);

    // FLOW with 0 < pressure < 0.2 triggers synchronous cutoff without resetController.
    rig.resetRequested = false;
    rig.command(Mode::FLOW, 0.0f, 0.15f, 2.5f);
    TEST_ASSERT_EQUAL_UINT(0, rig.duty);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_FALSE(rig.resetRequested);

    // Exact threshold (0.2 bar) is NOT off (strict '<'), for both PRESSURE and FLOW.
    rig.command(Mode::PRESSURE, 0.0f, PressureController::kPressureOffThreshold, 0.0f);
    rig.setDuty(500);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);
    rig.command(Mode::PRESSURE, 0.0f, PressureController::kPressureOffThreshold, 0.0f);
    TEST_ASSERT_EQUAL_UINT(500, rig.duty);
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);

    rig.command(Mode::FLOW, 0.0f, PressureController::kPressureOffThreshold, 2.0f);
    rig.setDuty(500);
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);
    rig.command(Mode::FLOW, 0.0f, PressureController::kPressureOffThreshold, 2.5f);
    TEST_ASSERT_EQUAL_UINT(500, rig.duty);
    TEST_ASSERT_EQUAL_UINT(500, rig.state.residue);
}

static void test_pressure_off_policy_matrix() {
    constexpr float kThresh = PressureController::kPressureOffThreshold;
    // POWER mode: never triggers pressureOff.
    TEST_ASSERT_FALSE(pumpPressureOff(false, false, 0.0f, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(false, false, 0.1f, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(false, false, kThresh, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(false, false, 0.3f, kThresh));

    // PRESSURE mode: strict '< kThresh'.
    TEST_ASSERT_TRUE(pumpPressureOff(true, false, 0.0f, kThresh));
    TEST_ASSERT_TRUE(pumpPressureOff(true, false, 0.1f, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(true, false, kThresh, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(true, false, 0.3f, kThresh));

    // FLOW mode: pressure == 0 means no pressure limit (NOT off); 0 < p < kThresh is off; >= kThresh is NOT off.
    TEST_ASSERT_FALSE(pumpPressureOff(false, true, 0.0f, kThresh));
    TEST_ASSERT_TRUE(pumpPressureOff(false, true, 0.1f, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(false, true, kThresh, kThresh));
    TEST_ASSERT_FALSE(pumpPressureOff(false, true, 0.3f, kThresh));
}

static void test_reauthorization_starts_clean() {
    PumpRig rig;
    rig.divider = 2;
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f);
    rig.setDuty(1000);
    TEST_ASSERT_TRUE(rig.edge()); // phase=1, fire=true

    // Stop then re-authorize.
    rig.command(Mode::POWER, 0.0f, 0.0f, 0.0f);
    rig.command(Mode::PRESSURE, 0.0f, 6.0f, 0.0f);
    rig.setDuty(200);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.phase);
    TEST_ASSERT_EQUAL_UINT(0, rig.state.residue);
    TEST_ASSERT_FALSE(rig.state.fire);
    // Must not inherit previous fire=true.
    TEST_ASSERT_FALSE(rig.edge());
    TEST_ASSERT_EQUAL_UINT(200, rig.state.residue);
}

void setUp(void) {}
void tearDown(void) {}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_pressure_refresh_preserves_residue);
    RUN_TEST(test_flow_refresh_preserves_residue);
    RUN_TEST(test_secondary_limit_refresh_preserves_state);
    RUN_TEST(test_repeat_command_preserves_pending_pair);
    RUN_TEST(test_positive_duty_update_between_halves);
    RUN_TEST(test_fractional_power_is_delivered);
    RUN_TEST(test_duty_conversion_limits);
    RUN_TEST(test_refresh_matrix_constant_duty);
    RUN_TEST(test_refresh_matrix_ramp_duty);
    RUN_TEST(test_mode_change_clears_state);
    RUN_TEST(test_invalidated_token_clears_state);
    RUN_TEST(test_explicit_stop_discards_pending_half);
    RUN_TEST(test_zero_duty_clears_state);
    RUN_TEST(test_low_pressure_cutoff);
    RUN_TEST(test_pressure_off_policy_matrix);
    RUN_TEST(test_reauthorization_starts_clean);
    return UNITY_END();
}
