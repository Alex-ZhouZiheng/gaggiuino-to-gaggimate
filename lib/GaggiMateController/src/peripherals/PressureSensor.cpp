#include "PressureSensor.h"
#include "Wire.h"

PressureSensor::PressureSensor(ADSAdc *adc, PressureControlRate controlRate, float pressure_scale, float voltage_floor,
                               float voltage_ceil, uint8_t channel)
    : _sampleTime(pressureControlPeriodS(controlRate)), _pressure_scale(pressure_scale), _adc(adc), _channel(channel),
      _filter(_sampleTime, PRESSURE_KF_MEASUREMENT_NOISE, PRESSURE_KF_ACCEL_NOISE, PRESSURE_KF_RATE_LEAK) {
    _adc_floor = static_cast<int16_t>(voltage_floor / ADC_STEP);
#ifdef ARDUINO_ARCH_STM32
    _pressure_adc_range = DEFAULT_SENSOR_BAR * 111.11f;
#else
    _pressure_adc_range = (voltage_ceil - voltage_floor) / ADC_STEP;
#endif
    _pressure_step = pressure_scale / _pressure_adc_range;
}

void PressureSensor::setup() {
    _adc->registerCallback([this](uint8_t channel, int reading) {
        if (channel == _channel) {
            onReading(reading);
        }
    });
}

void PressureSensor::onReading(int reading) {
#ifdef ARDUINO_ARCH_STM32
    const int64_t stamp = esp_timer_get_time();
    portENTER_CRITICAL(&_mux);
    _lastCounts = reading;
    // A healthy 0.5..4.5 V transducer reads a little below 0.5 V at 0 bar, so readings between the fault limits
    // and the span ends are clamped to 0 bar / full scale. Only readings outside what the sensor can produce
    // are faults.
    // Low side: an open or grounded signal reads near 0 V, which looks like 0 bar and would let a pressure
    // loop drive the pump flat out, so it must fault.
    // High side: the transducer is fed from 5 V. Above the span it is over-range, not broken: on the bench
    // (2026-12-10) a puck at 100 % pump pushed it past 4.75 V at about 12.3 bar and the old
    // 4.75 V limit cut the pump mid-shot. A signal stuck high reads as full scale, which makes every
    // pressure or flow loop back the pump off, so only a level above the 5 V supply is treated as a fault.
    // UNVERIFIED: measure the installed transducer's 0 bar voltage and span; adjust the fault limits if needed.
    constexpr int faultBelow = static_cast<int>(0.25f / ADC_STEP); // 83 counts
    constexpr int faultAbove = static_cast<int>(5.25f / ADC_STEP); // 1750 counts
    if (reading < faultBelow || reading > faultAbove) {
        coffee::pressureSample(false);
        _sum = 0;
        _count = 0;
        _stampSum = 0;
        portEXIT_CRITICAL(&_mux);
        return;
    }
    coffee::pressureSample(true);
    _stampSum += stamp;
    _newestUs = stamp;
#endif
    reading = reading - _adc_floor;
    const float pressure = static_cast<float>(reading) * _pressure_step;
#ifndef ARDUINO_ARCH_STM32
    portENTER_CRITICAL(&_mux);
#endif
    _raw_pressure = std::clamp(pressure, 0.0f, _pressure_scale);
    _sum += _raw_pressure;
    ++_count;
    portEXIT_CRITICAL(&_mux);
}

bool PressureSensor::consumeAverage() {
    portENTER_CRITICAL(&_mux);
    const float sum = _sum;
    const uint32_t count = _count;
    _sum = 0;
    _count = 0;
#ifdef ARDUINO_ARCH_STM32
    const int64_t stampSum = _stampSum;
    const int64_t newest = _newestUs;
    _stampSum = 0;
#endif
    portEXIT_CRITICAL(&_mux);
#ifdef ARDUINO_ARCH_STM32
    // Stamped on every call, so a stale window shows up as a growing age instead of the last fresh one.
    _consumedAtUs = esp_timer_get_time();
    _newestAtConsumeUs = newest;
    if (count)
        _averageAtUs = stampSum / static_cast<int64_t>(count);
#endif
    if (!count)
        return false;
    const int64_t now = esp_timer_get_time();
    if (_lastWindowUs)
        _sampleTime = (now - _lastWindowUs) / 1000000.0f;
    _lastWindowUs = now;
    _averagedPressure = sum / count;
    const float dt = std::clamp(_sampleTime, 0.0005f, 0.1f);
    _filter.setSampleTime(dt);
    // Preserve the supplied patch's time-scaled rate leakage.
    _filter.setRateLeak(powf(PRESSURE_KF_RATE_LEAK, dt / 0.030f));
    _pressure = std::clamp(_filter.updateEstimate(_averagedPressure), 0.0f, _pressure_scale);
    return true;
}

void PressureSensor::setScale(float pressure_scale) {
#ifdef ARDUINO_ARCH_STM32
    // Existing displays send 16 on connection, including when the user has never calibrated.
    if (!std::isfinite(pressure_scale) || pressure_scale <= 0 || pressure_scale > 20 || pressure_scale == 16)
        return;
    portENTER_CRITICAL(&_mux);
    if (_pressure_scale != pressure_scale) {
        coffee::pressureSample(false);
        _sum = 0;
        _count = 0;
        _stampSum = 0;
    }
#endif
    _pressure_scale = pressure_scale;
    _pressure_step = pressure_scale / _pressure_adc_range;
#ifdef ARDUINO_ARCH_STM32
    portEXIT_CRITICAL(&_mux);
#endif
}
