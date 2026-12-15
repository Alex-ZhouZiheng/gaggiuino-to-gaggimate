#ifndef PRESSURESENSOR_H
#define PRESSURESENSOR_H

#include "ADSAdc.h"
#include "PressureTiming.h"
#include "TwoStateKalmanFilter/TwoStateKalmanFilter.h"
#include <Arduino.h>

#ifdef ARDUINO_ARCH_STM32
#include <GaggiuinoSafety.h>
constexpr float DEFAULT_SENSOR_BAR = 12.0f;
#else
constexpr float DEFAULT_SENSOR_BAR = 16.0f;
#endif

// The telemetry filter consumes one pressure average per control interval.
constexpr float PRESSURE_KF_MEASUREMENT_NOISE = 0.01f; // R, (0.1 bar)^2 incl. pump ripple
constexpr float PRESSURE_KF_ACCEL_NOISE = 0.5f;        // Q scale; raise to track faster, lower to smooth more
constexpr float PRESSURE_KF_RATE_LEAK = 0.95f;         // damps overshoot and low-frequency wave amplification
constexpr int SENSOR_READ_INTERVAL_MS = 100;

class PressureSensor {
  public:
    PressureSensor(ADSAdc *adc, PressureControlRate controlRate, float pressure_scale = DEFAULT_SENSOR_BAR,
                   float voltage_floor = 0.5, float voltage_ceil = 4.5, uint8_t channel = 0);
    ~PressureSensor() = default;

    void setup();
    void onReading(int reading);
    bool consumeAverage();
    float getAveragedPressure() const { return _averagedPressure; }
    float getSampleTime() const { return _sampleTime; }
    float getPressure() const { return _pressure; };
    float getRawPressure() const { return _raw_pressure; };
#ifdef ARDUINO_ARCH_STM32
    float scale() const { return _pressure_scale; }
    bool valid() const { return coffee::pressureFresh(); }
    // Last native ADC count, for the development build's bench log (ADC_STEP volts per count).
    int lastCounts() const { return _lastCounts; }
    // Age of the pressure the last consumeAverage() handed out, in microseconds at that call: the mean age of the
    // readings in the averaged window, and the age of the newest reading. Readings are stamped when the I2C read
    // returns; the ADS1015 converted them up to one conversion period (625 us at 1600 SPS) earlier. -1 until a
    // valid reading has arrived.
    int64_t averageAgeUs() const { return _averageAtUs ? _consumedAtUs - _averageAtUs : -1; }
    int64_t newestAgeUs() const { return _newestAtConsumeUs ? _consumedAtUs - _newestAtConsumeUs : -1; }
#endif
    void setScale(float pressure_scale);

  private:
    float _pressure = 0.0f;
    float _averagedPressure = 0.0f;
    float _sampleTime;
    int64_t _lastWindowUs = 0;
    float _sum = 0.0f;
    uint32_t _count = 0;
    portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
    float _raw_pressure = 0.0f;
    float _pressure_adc_range;
    float _pressure_scale;
    float _pressure_step;
    int16_t _adc_floor;
    ADSAdc *_adc = nullptr;
    uint8_t _channel;
    TwoStateKalmanFilter _filter;
#ifdef ARDUINO_ARCH_STM32
    volatile int _lastCounts = 0;
    int64_t _stampSum = 0; // sum of the open window's reading timestamps, guarded by _mux
    int64_t _newestUs = 0; // newest valid reading, guarded by _mux
    int64_t _consumedAtUs = 0, _averageAtUs = 0, _newestAtConsumeUs = 0; // consumer side only
#endif
};

#endif // PRESSURESENSOR_H
