#include <unity.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#define ESP_LOGI(tag, fmt, ...) ((void)0)

#include "SimpleKalmanFilter/SimpleKalmanFilter.cpp"
#include "PressureController/PressureController.cpp"
#include "peripherals/PressureTiming.h"
#include "legacy_vectors.h"

namespace {

uint32_t floatBits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

struct ControllerRig {
    float rawP = 0.0f;
    float rawF = 0.0f;
    float sensorP = 0.0f;
    float out = 0.0f;
    int valve = 1;
    PressureController pc;

    explicit ControllerRig(float dt = 0.020f, float slewRate = PressureController::kDefaultMaxPressureRate)
        : pc(dt, &rawP, &rawF, &sensorP, &out, &valve) {
        if (slewRate > 0.0f) {
            pc.setSetpointSlewRate(slewRate);
        }
    }
};

void assertSlewStep(float previous, float current, float derivative, float rate, float elapsed) {
    TEST_ASSERT_TRUE(std::isfinite(current));
    TEST_ASSERT_TRUE(std::isfinite(derivative));
    const float derivTol = 8.0f * std::numeric_limits<float>::epsilon() * std::max(1.0f, rate);
    TEST_ASSERT_TRUE(std::fabs(derivative) <= rate + derivTol);
    const float tol = 8.0f * std::numeric_limits<float>::epsilon() * std::max(1.0f, std::fabs(previous));
    TEST_ASSERT_TRUE(std::fabs(current - previous) <= rate * elapsed + tol);
}

void warmUpSensor(ControllerRig &rig, float pressure, float dt = 0.020f, int steps = 40) {
    rig.sensorP = pressure;
    rig.valve = 0;
    for (int i = 0; i < steps; ++i) {
        rig.pc.update(PressureController::ControlMode::POWER, true, dt, dt);
    }
}

} // namespace

static void test_positive_step_rate_limited() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 0.5f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);

    rig.rawP = 9.0f;
    bool hitLimit = false;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 60; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, kDt);
        if (deriv >= kRate - 1e-4f) {
            hitLimit = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(hitLimit);
    TEST_ASSERT_TRUE(rig.pc.getFilteredSetpoint() > 5.0f);
}

static void test_negative_step_rate_limited() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 9.0f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);

    rig.rawP = 1.0f;
    bool hitNegLimit = false;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 60; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, kDt);
        if (deriv <= -kRate + 1e-4f) {
            hitNegLimit = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(hitNegLimit);
    TEST_ASSERT_TRUE(rig.pc.getFilteredSetpoint() < 5.0f);
}

static void test_step_to_zero_stops_output() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    rig.rawP = 9.0f;
    rig.sensorP = 3.0f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_TRUE(rig.out > 0.0f);

    rig.rawP = 0.0f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());
}

static void test_reversal_while_saturated() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 0.5f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 15; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, kDt);
        prev = rig.pc.getFilteredSetpoint();
    }
    TEST_ASSERT_TRUE(rig.pc.getFilteredSetpointDerivative() >= kRate - 1e-4f);

    // Reverse target while positively saturated.
    rig.rawP = 1.0f;
    bool wentNegative = false;
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, kDt);
        if (deriv < 0.0f) {
            wentNegative = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(wentNegative);
}

static void test_period_20ms() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 1.0f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, kDt);
        prev = rig.pc.getFilteredSetpoint();
    }
}

static void test_period_17_17_16ms() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    ControllerRig rig(pressureControlPeriodS(PressureControlRate::Hz60), kRate);
    rig.rawP = 1.0f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, 0.017f, 0.017f);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    bool hitLimit = false;
    for (uint8_t i = 0; i < 60; ++i) {
        const float dt = pressureControlIntervalMs(PressureControlRate::Hz60, i % 3) / 1000.0f;
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, dt, dt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, dt);
        if (deriv >= kRate - 1e-4f) {
            hitLimit = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(hitLimit);
}

static void test_elapsed_jitter() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    const float jitters[] = {0.012f, 0.016f, 0.017f, 0.020f, 0.025f, 0.031f};
    ControllerRig rig(0.020f, kRate);
    rig.rawP = 0.5f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, 0.020f, 0.020f);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 48; ++i) {
        const float dt = jitters[i % 6];
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, dt, dt);
        assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, dt);
        prev = rig.pc.getFilteredSetpoint();
    }
}

static void test_sample_time_differs_from_elapsed() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    ControllerRig rig(0.020f, kRate);
    rig.rawP = 0.5f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, 0.004f, 0.020f);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 30; ++i) {
        // Sensor sampleTime is 4 ms (250 Hz), controller elapsed is 20 ms (50 Hz).
        const float elapsed = 0.020f;
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, 0.004f, elapsed);
        assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, elapsed);
        prev = rig.pc.getFilteredSetpoint();
    }
    // At 9 bar/s over 20 ms, saturated step must be ~0.18 bar, NOT 9 * 0.004 = 0.036 bar.
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, 0.004f, 0.020f);
    const float delta = rig.pc.getFilteredSetpoint() - prev;
    TEST_ASSERT_FLOAT_WITHIN(0.01f, kRate * 0.020f, delta);
}

static void test_no_fresh_pressure() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 1.0f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 20; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, /*freshPressure=*/false, 0.0f, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        assertSlewStep(prev, cur, rig.pc.getFilteredSetpointDerivative(), kRate, kDt);
        TEST_ASSERT_TRUE(cur > prev);
        prev = cur;
    }
}

static void test_custom_slew_rate() {
    const float rates[] = {3.0f, 6.0f, 9.0f};
    constexpr float kDt = 0.020f;
    for (float rate : rates) {
        ControllerRig rig(kDt, rate);
        rig.rawP = 0.5f;
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);

        rig.rawP = 9.0f;
        float prev = rig.pc.getFilteredSetpoint();
        bool hitLimit = false;
        for (int i = 0; i < 60; ++i) {
            rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
            const float cur = rig.pc.getFilteredSetpoint();
            const float deriv = rig.pc.getFilteredSetpointDerivative();
            assertSlewStep(prev, cur, deriv, rate, kDt);
            if (deriv >= rate - 1e-4f) {
                hitLimit = true;
            }
            prev = cur;
        }
        TEST_ASSERT_TRUE(hitLimit);
    }
}

static void test_reset_zero_sensor() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 9.0f;
    rig.sensorP = 0.0f;

    // With slew enabled, reset() must seed from true 0.0f sensor pressure instead of jumping to rawP (9.0f).
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    float prev = rig.pc.getFilteredSetpoint();
    for (int i = 0; i < 20; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, kDt);
        prev = rig.pc.getFilteredSetpoint();
    }
    TEST_ASSERT_TRUE(rig.pc.getFilteredSetpoint() < 4.0f);
}

static void test_reset_nonzero_sensor() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 9.0f;
    rig.sensorP = 3.5f;
    for (int i = 0; i < 10; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    }

    rig.pc.reset();
    const float seeded = rig.pc.getFilteredSetpoint();
    TEST_ASSERT_TRUE(seeded > 1.0f && seeded < 4.5f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    float prev = seeded;
    for (int i = 0; i < 20; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, kDt);
        prev = rig.pc.getFilteredSetpoint();
    }
}

static void test_reinitialize_clears_derivative() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 0.5f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    rig.rawP = 9.0f;
    for (int i = 0; i < 10; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    }
    TEST_ASSERT_TRUE(rig.pc.getFilteredSetpointDerivative() > 1.0f);

    rig.pc.initSetpointFilter(2.0f);
    TEST_ASSERT_EQUAL_FLOAT(2.0f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    float prev = rig.pc.getFilteredSetpoint();
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    assertSlewStep(prev, rig.pc.getFilteredSetpoint(), rig.pc.getFilteredSetpointDerivative(), kRate, kDt);
}

static void test_low_pressure_then_restart() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 9.0f;
    rig.sensorP = 5.0f;
    for (int i = 0; i < 10; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    }

    // Low-pressure blooming (< 0.2 bar): output is 0 and reference is re-seeded to ~0.
    rig.rawP = 0.1f;
    rig.sensorP = 0.2f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);
    TEST_ASSERT_EQUAL_FLOAT(0.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    // Restart to 9 bar: every step from the ~0 reference must be slew-rate limited.
    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    bool hitLimit = false;
    for (int i = 0; i < 30; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, kDt);
        if (deriv >= kRate - 1e-4f) {
            hitLimit = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(hitLimit);
}

static void test_flow_with_pressure_limit() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    rig.rawP = 1.0f;
    rig.rawF = 2.0f;
    rig.pc.update(PressureController::ControlMode::FLOW, true, kDt, kDt);

    rig.rawP = 9.0f;
    float prev = rig.pc.getFilteredSetpoint();
    bool hitLimit = false;
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::FLOW, true, kDt, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, kDt);
        if (deriv >= kRate - 1e-4f) {
            hitLimit = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(hitLimit);
}

static void test_reset_high_residual_pressure() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    warmUpSensor(rig, 11.5f, kDt);

    rig.rawP = 1.1f;
    rig.valve = 1;
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);
}

static void test_reset_high_residual_then_pressure_drops() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    warmUpSensor(rig, 11.5f, kDt);

    rig.rawP = 1.1f;
    rig.valve = 1;
    rig.pc.reset();
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);

    rig.sensorP = 0.5f;
    bool recoveredPositive = false;
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.1f, rig.pc.getFilteredSetpoint());
        if (rig.out > 0.0f) {
            recoveredPositive = true;
        }
    }
    TEST_ASSERT_TRUE(recoveredPositive);
}

static void test_reset_uses_new_lower_target() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    rig.rawP = 9.0f;
    rig.sensorP = 8.0f;
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    }

    rig.rawP = 1.1f;
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());
}

static void test_reset_high_residual_flow_limited() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    warmUpSensor(rig, 11.5f, kDt);

    rig.rawF = 2.0f;
    rig.rawP = 1.1f;
    rig.valve = 1;
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    rig.pc.update(PressureController::ControlMode::FLOW, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);
}

static void test_reset_high_residual_pressure_flow_limited() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    warmUpSensor(rig, 11.5f, kDt);

    rig.rawP = 1.1f;
    rig.rawF = 2.0f;
    rig.valve = 1;
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);
}

static void test_reset_flow_without_pressure_limit() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    warmUpSensor(rig, 5.0f, kDt);

    rig.rawF = 2.0f;
    rig.rawP = 0.0f;
    rig.valve = 1;
    rig.pc.reset();
    TEST_ASSERT_FLOAT_WITHIN(0.25f, 5.0f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    rig.pc.update(PressureController::ControlMode::FLOW, true, kDt, kDt);
    TEST_ASSERT_TRUE(rig.out > 0.0f);
}

static void test_reset_high_residual_clears_derivative() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    rig.rawP = 0.5f;
    rig.sensorP = 11.5f;
    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    rig.rawP = 9.0f;
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    }
    TEST_ASSERT_TRUE(std::fabs(rig.pc.getFilteredSetpointDerivative()) > 1.0f);

    rig.rawP = 1.1f;
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.0f, rig.pc.getFilteredSetpointDerivative());
}

static void test_tare_reset_high_residual() {
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, PressureController::kDefaultMaxPressureRate);
    warmUpSensor(rig, 11.5f, kDt);

    rig.rawP = 1.1f;
    rig.valve = 1;
    rig.pc.tare();
    rig.pc.reset();
    TEST_ASSERT_EQUAL_FLOAT(1.1f, rig.pc.getFilteredSetpoint());
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.out);
}

static void test_reset_target_above_sensor_preserves_ramp() {
    constexpr float kRate = PressureController::kDefaultMaxPressureRate;
    constexpr float kDt = 0.020f;
    ControllerRig rig(kDt, kRate);
    warmUpSensor(rig, 3.5f, kDt);

    rig.rawP = 9.0f;
    rig.valve = 1;
    rig.pc.reset();
    const float seeded = rig.pc.getFilteredSetpoint();
    TEST_ASSERT_FLOAT_WITHIN(0.25f, 3.5f, seeded);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, rig.pc.getFilteredSetpointDerivative());

    float prev = seeded;
    bool hitLimit = false;
    for (int i = 0; i < 40; ++i) {
        rig.pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        const float cur = rig.pc.getFilteredSetpoint();
        const float deriv = rig.pc.getFilteredSetpointDerivative();
        assertSlewStep(prev, cur, deriv, kRate, kDt);
        if (deriv >= kRate - 1e-4f) {
            hitLimit = true;
        }
        prev = cur;
    }
    TEST_ASSERT_TRUE(hitLimit);
}

static void verifyHighResidualLegacy(bool explicitZero) {
    constexpr float kDt = 0.020f;
    float rawP = 0.0f, rawF = 0.0f, sensorP = 11.5f, out = 0.0f;
    int valve = 0;
    PressureController pc(kDt, &rawP, &rawF, &sensorP, &out, &valve);
    if (explicitZero) {
        pc.setSetpointSlewRate(0.0f);
    }
    for (int i = 0; i < 40; ++i) {
        pc.update(PressureController::ControlMode::POWER, true, kDt, kDt);
    }
    rawP = 1.1f;
    valve = 1;
    pc.reset();
    TEST_ASSERT_EQUAL_HEX32(kLegacyHighResidualAfterReset.filteredSetpointBits, floatBits(pc.getFilteredSetpoint()));
    TEST_ASSERT_EQUAL_HEX32(kLegacyHighResidualAfterReset.filteredSetpointDerivativeBits,
                            floatBits(pc.getFilteredSetpointDerivative()));
    TEST_ASSERT_EQUAL_HEX32(kLegacyHighResidualAfterReset.ctrlOutputBits, floatBits(out));

    const float postSensor[] = {11.5f, 8.0f, 4.0f, 1.5f, 0.5f};
    int nonSaturated = 0;
    for (int i = 0; i < 5; ++i) {
        sensorP = postSensor[i];
        pc.update(PressureController::ControlMode::PRESSURE, true, kDt, kDt);
        TEST_ASSERT_EQUAL_HEX32(kLegacyHighResidualSteps[i].filteredSetpointBits, floatBits(pc.getFilteredSetpoint()));
        TEST_ASSERT_EQUAL_HEX32(kLegacyHighResidualSteps[i].filteredSetpointDerivativeBits,
                                floatBits(pc.getFilteredSetpointDerivative()));
        TEST_ASSERT_EQUAL_HEX32(kLegacyHighResidualSteps[i].ctrlOutputBits, floatBits(out));
        if (out > 0.0f && out < 100.0f) {
            ++nonSaturated;
        }
    }
    TEST_ASSERT_TRUE(nonSaturated > 0);
}

static void test_reset_high_residual_disabled_legacy() {
    verifyHighResidualLegacy(/*explicitZero=*/false);
    verifyHighResidualLegacy(/*explicitZero=*/true);
}

static void verifyLegacyVectors(bool explicitZero) {
    float rawP = 0.0f, rawF = 0.0f, sensorP = 0.0f, out = 0.0f;
    int valve = 0;
    PressureController pc(0.020f, &rawP, &rawF, &sensorP, &out, &valve);
    if (explicitZero) {
        pc.setSetpointSlewRate(0.0f);
    }

    constexpr size_t kCount = sizeof(kLegacySteps) / sizeof(kLegacySteps[0]);
    int nonSaturated = 0;
    for (size_t i = 0; i < kCount; ++i) {
        const auto &s = kLegacySteps[i];
        rawP = s.rawPressureSetpoint;
        rawF = s.rawFlowSetpoint;
        sensorP = s.rawPressure;
        valve = s.valveStatus;
        if (s.doReset) {
            pc.reset();
        }
        pc.update(static_cast<PressureController::ControlMode>(s.mode), s.freshPressure, s.sampleTime, s.elapsed);
        TEST_ASSERT_EQUAL_HEX32(kLegacyExpected[i].filteredSetpointBits, floatBits(pc.getFilteredSetpoint()));
        TEST_ASSERT_EQUAL_HEX32(kLegacyExpected[i].filteredSetpointDerivativeBits,
                                floatBits(pc.getFilteredSetpointDerivative()));
        TEST_ASSERT_EQUAL_HEX32(kLegacyExpected[i].ctrlOutputBits, floatBits(out));
        if (out > 0.0f && out < 100.0f) {
            ++nonSaturated;
        }
    }
    // Guard against legacy vectors regressing to only 0% / 100% saturated endpoints.
    TEST_ASSERT_TRUE(nonSaturated >= 10);

    float rawP2 = 9.0f, rawF2 = 0.0f, sensorP2 = 0.0f, out2 = 0.0f;
    int valve2 = 1;
    PressureController pc2(0.020f, &rawP2, &rawF2, &sensorP2, &out2, &valve2);
    if (explicitZero) {
        pc2.setSetpointSlewRate(-5.0f); // invalid/non-positive disables slew rate
    }
    pc2.reset();
    pc2.update(PressureController::ControlMode::PRESSURE, true, 0.020f, 0.020f);
    TEST_ASSERT_EQUAL_HEX32(kLegacyZeroResetExpected.filteredSetpointBits, floatBits(pc2.getFilteredSetpoint()));
    TEST_ASSERT_EQUAL_HEX32(kLegacyZeroResetExpected.filteredSetpointDerivativeBits,
                            floatBits(pc2.getFilteredSetpointDerivative()));
    TEST_ASSERT_EQUAL_HEX32(kLegacyZeroResetExpected.ctrlOutputBits, floatBits(out2));
}

static void test_default_disabled_bit_exact() { verifyLegacyVectors(/*explicitZero=*/false); }

static void test_explicit_disabled_bit_exact() { verifyLegacyVectors(/*explicitZero=*/true); }

void setUp(void) {}
void tearDown(void) {}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_positive_step_rate_limited);
    RUN_TEST(test_negative_step_rate_limited);
    RUN_TEST(test_step_to_zero_stops_output);
    RUN_TEST(test_reversal_while_saturated);
    RUN_TEST(test_period_20ms);
    RUN_TEST(test_period_17_17_16ms);
    RUN_TEST(test_elapsed_jitter);
    RUN_TEST(test_sample_time_differs_from_elapsed);
    RUN_TEST(test_no_fresh_pressure);
    RUN_TEST(test_custom_slew_rate);
    RUN_TEST(test_reset_zero_sensor);
    RUN_TEST(test_reset_nonzero_sensor);
    RUN_TEST(test_reinitialize_clears_derivative);
    RUN_TEST(test_low_pressure_then_restart);
    RUN_TEST(test_flow_with_pressure_limit);
    RUN_TEST(test_reset_high_residual_pressure);
    RUN_TEST(test_reset_high_residual_then_pressure_drops);
    RUN_TEST(test_reset_uses_new_lower_target);
    RUN_TEST(test_reset_high_residual_flow_limited);
    RUN_TEST(test_reset_high_residual_pressure_flow_limited);
    RUN_TEST(test_reset_flow_without_pressure_limit);
    RUN_TEST(test_reset_high_residual_clears_derivative);
    RUN_TEST(test_tare_reset_high_residual);
    RUN_TEST(test_reset_target_above_sensor_preserves_ramp);
    RUN_TEST(test_reset_high_residual_disabled_legacy);
    RUN_TEST(test_default_disabled_bit_exact);
    RUN_TEST(test_explicit_disabled_bit_exact);
    return UNITY_END();
}
