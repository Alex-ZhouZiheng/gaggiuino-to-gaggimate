// Unit tests: on the Gaggiuino controller a setpoint command must not cancel a running autotune (upstream behaviour),
// while stop() and a latched fault still end it; and steam heats at full power until close to its target. Builds the real Heater.cpp with ARDUINO_ARCH_STM32 against host stubs.
// pio test -e native -f test_heater_autotune_setpoint

#include <unity.h>

#include <cstdint>
#include <functional>

#define ARDUINO_ARCH_STM32 1

static uint32_t fakeMillis = 0;
static uint32_t millis() { return fakeMillis; }
static uint32_t micros() { return fakeMillis * 1000u; }
static void pinMode(uint8_t, uint8_t) {}
#define OUTPUT 1
#define PI 3.14159265358979323846f
#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGV(...) ((void)0)

#include "GaggiuinoSafety.h"

// Skip the MAX31855 driver (needs the SPI library) and the dual-boiler coordinator (needs RtosMutex).
#define MAX31855THERMOCOUPLE_H
#define HEATERCOORDINATOR_H
class Heater;
class HeaterCoordinator {
  public:
    void request(Heater *, bool) {}
};

#include "peripherals/TemperatureSensor.h"
float TemperatureSensor::read() { return 0; }
bool TemperatureSensor::isErrorState() { return false; }
void TemperatureSensor::setup() {}

class FakeSensor : public TemperatureSensor {
  public:
    float temperature = 90.0f;
    bool error = false;
    float read() override { return temperature; }
    bool isErrorState() override { return error; }
    void setup() override {}
};

// Pull every header Heater.h includes in first, so only Heater's own members are opened up for inspection.
#include "Autotune/Autotune.h"
#include <SimplePID/SimplePID.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <memory>
#define private public
#include "peripherals/Heater.h"
#undef private

#include "Autotune/Autotune.cpp"
#include "SimplePID/SimplePID.cpp"
#include "peripherals/Heater.cpp"

namespace {
FakeSensor sensor;
Heater *heater = nullptr;

uint32_t boilerGeneration() { return coffee::generation[coffee::Boiler]; }

void startAutotune() {
    heater->autotune(120, 6, 1360);
    TEST_ASSERT_TRUE(heater->isAutotuning());
}
} // namespace

void setUp() {
    coffee::faults = 0;
    coffee::generation[coffee::Boiler] = 0;
    coffee::boilerOffCount = 0;
    sensor = FakeSensor{};
    heater = new Heater(&sensor, 0, [] {}, [](float, float, float, float) {});
}

void tearDown() {
    delete heater;
    heater = nullptr;
}

// The bug: the display sends standby's 0 °C right after the autotune command, which cancelled the test silently.
void test_standby_setpoint_after_autotune_keeps_it_running() {
    startAutotune();
    const uint32_t generation = boilerGeneration();
    const unsigned offs = coffee::boilerOffCount;

    heater->setSetpoint(0.0f);

    TEST_ASSERT_TRUE(heater->isAutotuning());
    TEST_ASSERT_EQUAL_UINT32(generation, boilerGeneration());
    TEST_ASSERT_EQUAL_UINT32(generation, heater->commandGeneration);
    TEST_ASSERT_EQUAL_UINT(offs, coffee::boilerOffCount);
}

// As upstream, the setpoint sent during the test is the one the PID resumes with.
void test_setpoint_during_autotune_is_recorded() {
    startAutotune();
    heater->setSetpoint(93.0f);
    TEST_ASSERT_TRUE(heater->isAutotuning());
    TEST_ASSERT_EQUAL_FLOAT(93.0f, heater->requestedSetpoint);

    heater->setSetpoint(0.0f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, heater->requestedSetpoint);
}

// An out-of-range setpoint during the test is still recorded as 0, never as the bad value.
void test_invalid_setpoint_during_autotune_records_zero() {
    startAutotune();
    heater->setSetpoint(500.0f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, heater->requestedSetpoint);
    heater->setSetpoint(-1.0f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, heater->requestedSetpoint);
}

// Safe-off (stopOutputs -> Heater::stop) still ends the test and cuts the boiler.
void test_stop_still_cancels_autotune() {
    startAutotune();
    const uint32_t generation = boilerGeneration();
    const unsigned offs = coffee::boilerOffCount;

    heater->stop();

    TEST_ASSERT_FALSE(heater->isAutotuning());
    TEST_ASSERT_NOT_EQUAL(generation, boilerGeneration());
    TEST_ASSERT_GREATER_THAN_UINT(offs, coffee::boilerOffCount);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, heater->requestedSetpoint);
}

// With a fault latched, a setpoint command takes the normal path and cancels the test.
void test_setpoint_with_fault_latched_cancels_autotune() {
    startAutotune();
    const uint32_t generation = boilerGeneration();
    coffee::faults = coffee::Thermal;

    heater->setSetpoint(0.0f);

    TEST_ASSERT_FALSE(heater->isAutotuning());
    TEST_ASSERT_NOT_EQUAL(generation, boilerGeneration());
}

// If something else (safe-off of another path) already moved the boiler generation, the command is not swallowed.
void test_setpoint_after_generation_moved_cancels_autotune() {
    startAutotune();
    ++coffee::generation[coffee::Boiler];

    heater->setSetpoint(0.0f);

    TEST_ASSERT_FALSE(heater->isAutotuning());
    TEST_ASSERT_EQUAL_UINT32(boilerGeneration(), heater->commandGeneration);
}

// Outside an autotune nothing changes: every 0 °C command still invalidates the boiler and cuts it.
void test_zero_setpoint_without_autotune_still_cuts_boiler() {
    heater->setSetpoint(93.0f);
    const uint32_t generation = boilerGeneration();
    const unsigned offs = coffee::boilerOffCount;

    heater->setSetpoint(0.0f);

    TEST_ASSERT_NOT_EQUAL(generation, boilerGeneration());
    TEST_ASSERT_GREATER_THAN_UINT(offs, coffee::boilerOffCount);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, heater->requestedSetpoint);
}

// One PID period with the gains autotuned on the machine, far too soft to saturate near the steam target.
float outputAt(float setpoint, float temperature) {
    heater->simplePid->setCtrlOutputLimits(0.0f, TUNER_OUTPUT_SPAN);
    heater->setTunings(25.925f, 0.432f, 88.929f);
    heater->setSetpoint(setpoint);
    sensor.temperature = temperature;
    for (int i = 0; i < 3; ++i) { // the first period carries the derivative kick of a fresh PID
        fakeMillis += 1000;
        heater->loop();
    }
    return heater->output;
}

bool boilerPinOn() {
    fakeGpioA.BSRR = 0;
    fakeMillis += 10;
    heater->loop();
    return fakeGpioA.BSRR == 1u << coffee::boilerBit;
}

void test_steam_below_band_is_full_power() {
    TEST_ASSERT_EQUAL_FLOAT(TUNER_OUTPUT_SPAN, outputAt(154.0f, 148.9f));
    TEST_ASSERT_TRUE(boilerPinOn());
}

void test_steam_inside_band_is_pid() {
    const float out = outputAt(154.0f, 149.1f);
    TEST_ASSERT_GREATER_THAN_FLOAT(0.0f, out);
    TEST_ASSERT_LESS_THAN_FLOAT(300.0f, out);
}

// Drawing steam pulls the boiler below the band again: full power returns, and ends once it is back inside.
void test_steam_draw_returns_to_full_power() {
    outputAt(154.0f, 153.0f);
    TEST_ASSERT_LESS_THAN_FLOAT(300.0f, heater->output);
    TEST_ASSERT_EQUAL_FLOAT(TUNER_OUTPUT_SPAN, outputAt(154.0f, 145.0f));
    TEST_ASSERT_LESS_THAN_FLOAT(TUNER_OUTPUT_SPAN, outputAt(154.0f, 152.0f));
}

void test_steam_above_target_is_off() { TEST_ASSERT_EQUAL_FLOAT(0.0f, outputAt(154.0f, 156.0f)); }

void test_brew_setpoint_is_unchanged() {
    const float out = outputAt(101.0f, 95.0f);
    TEST_ASSERT_GREATER_THAN_FLOAT(0.0f, out);
    TEST_ASSERT_LESS_THAN_FLOAT(300.0f, out);
}

void test_steam_full_power_respects_cutoffs() {
    outputAt(154.0f, 120.0f);
    TEST_ASSERT_TRUE(boilerPinOn());

    coffee::faults = coffee::Thermal;
    TEST_ASSERT_FALSE(boilerPinOn());
    coffee::faults = 0;

    outputAt(154.0f, 120.0f);
    sensor.error = true;
    TEST_ASSERT_FALSE(boilerPinOn());
    sensor.error = false;

    outputAt(154.0f, 120.0f);
    ++coffee::generation[coffee::Boiler];
    TEST_ASSERT_FALSE(boilerPinOn());

    outputAt(154.0f, 120.0f);
    heater->stop();
    TEST_ASSERT_FALSE(boilerPinOn());
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_steam_below_band_is_full_power);
    RUN_TEST(test_steam_inside_band_is_pid);
    RUN_TEST(test_steam_draw_returns_to_full_power);
    RUN_TEST(test_steam_above_target_is_off);
    RUN_TEST(test_brew_setpoint_is_unchanged);
    RUN_TEST(test_steam_full_power_respects_cutoffs);
    RUN_TEST(test_standby_setpoint_after_autotune_keeps_it_running);
    RUN_TEST(test_setpoint_during_autotune_is_recorded);
    RUN_TEST(test_invalid_setpoint_during_autotune_records_zero);
    RUN_TEST(test_stop_still_cancels_autotune);
    RUN_TEST(test_setpoint_with_fault_latched_cancels_autotune);
    RUN_TEST(test_setpoint_after_generation_moved_cancels_autotune);
    RUN_TEST(test_zero_setpoint_without_autotune_still_cuts_boiler);
    return UNITY_END();
}
