#include "DimmedPump.h"
#ifdef ARDUINO_ARCH_STM32
#include "GaggiuinoPumpPolicy.h"
#endif

#include <ExtensionIOXL9555.hpp>
#include <GaggiMateController.h>

DimmedPump::DimmedPump(uint8_t ssr_pin, uint8_t sense_pin, PressureSensor *pressure_sensor, PressureControlRate controlRate)
    : _ssr_pin(ssr_pin), _sense_pin(sense_pin),
#ifndef ARDUINO_ARCH_STM32
      _psm(_sense_pin, _ssr_pin, 100, FALLING, 1, 4),
#endif
      _pressureSensor(pressure_sensor), _controlRate(controlRate),
      _pressureController(pressureControlPeriodS(controlRate), &_ctrlPressure, &_ctrlFlow, &_currentPressure, &_controllerPower,
#ifdef ARDUINO_ARCH_STM32
                          &modelValve) {
#else
                          &_valveStatus) {
#endif
#ifdef ARDUINO_ARCH_STM32
    _pressureController.setSetpointSlewRate(PressureController::kDefaultMaxPressureRate);
#else
    _psm.set(0);
#endif
}

void DimmedPump::setup() {
#ifdef ARDUINO_ARCH_STM32
    _psm.begin();
#else
    _cps = _psm.cps();
    ESP_LOGI("DimmedPump", "Detected ZC frequency: %dHz", _cps);
    if (_cps > 70) {
        _cps = _cps / 2;
        _psm.setDivider(2);
        ESP_LOGI("DimmedPump", "Detected 2 signals per wave, dividing down to %dHz", _cps);
    }
#endif
    xTaskCreate(loopTask, "DimmedPump::loop", configMINIMAL_STACK_SIZE * 4, this, 1, &taskHandle);
}

void DimmedPump::loop() {
    const int64_t now = esp_timer_get_time();
    const float elapsed = _lastUpdateUs ? (now - _lastUpdateUs) / 1000000.0f : pressureControlPeriodS(_controlRate);
    _lastUpdateUs = now;
    const bool fresh = _pressureSensor->consumeAverage();
    if (fresh)
        _currentPressure = _pressureSensor->getAveragedPressure();
#ifdef ARDUINO_ARCH_STM32
    Demand demand;
    bool reset, resetVolume, configure, twoPoint;
    float pendingCoeff[4];
    {
        coffee::Guard lock;
        _psm.poll();
        demand = command;
        reset = resetController;
        resetVolume = tareRequested;
        configure = coeffPending;
        twoPoint = twoPointCoeff;
        std::copy(coeff, coeff + 4, pendingCoeff);
        if (coffee::faults || command.token != coffee::generation[coffee::Pump] ||
            (command.mode != ControlMode::POWER && !_pressureSensor->valid())) {
            commandPump(ControlMode::POWER, 0, 0, 0);
            return;
        }
        resetController = tareRequested = coeffPending = false;
        modelValve = _valveStatus;
    }
    _ctrlPressure = demand.pressure;
    _ctrlFlow = demand.flow;
    if (resetVolume) {
        _pressureController.tare();
        _pumpedWater = 0;
    }
    if (reset || resetVolume) {
        _pressureController.reset();
        _controllerPower = 0;
    }
    if (configure) {
        if (twoPoint)
            _pressureController.setPumpFlowCoeff(pendingCoeff[0], pendingCoeff[1]);
        else
            _pressureController.setPumpFlowPolyCoeffs(pendingCoeff[0], pendingCoeff[1], pendingCoeff[2], pendingCoeff[3]);
    }
    if (demand.mode == ControlMode::POWER)
        _controllerPower = demand.power;
    _pressureController.update(static_cast<PressureController::ControlMode>(demand.mode), fresh, _pressureSensor->getSampleTime(),
                               elapsed);
    coffee::Guard lock;
    if (coffee::faults || demand.token != coffee::generation[coffee::Pump])
        return;
    if (demand.mode != ControlMode::POWER && !_pressureSensor->valid()) {
        commandPump(ControlMode::POWER, 0, 0, 0);
        return;
    }
    float power = demand.mode == ControlMode::POWER ? demand.power : _controllerPower;
    if (!std::isfinite(power) || power < 0 || power > 100) {
        commandPump(ControlMode::POWER, 0, 0, 0);
        return;
    }
    _psm.set(static_cast<unsigned>(power));
    _power = power;
    _currentFlow = _pressureController.getPumpFlowRate();
    _pumpedWater += _currentFlow * elapsed;
    reportedVolume = _pressureController.getCoffeeOutputEstimate();
    reportedPuckFlow = _pressureController.getCoffeeFlowRate();
    reportedResistance = _pressureController.getPuckResistance();
#else
    updatePower(fresh, _pressureSensor->getSampleTime(), elapsed);
    _currentFlow = _pressureController.getPumpFlowRate();
#endif
}

#ifdef ARDUINO_ARCH_STM32
void DimmedPump::commandPump(ControlMode mode, float power, float pressure, float flow) {
    coffee::Guard lock;
    // UNVERIFIED: measure the installed pump curve. The display plots target flow up to 12 mL/s.
    constexpr float maxFlow = 12.0f;
    bool valid = std::isfinite(power) && power >= 0 && power <= 100 && std::isfinite(pressure) && pressure >= 0 &&
                 pressure <= MAX_PRESSURE && pressure <= _pressureSensor->scale() && std::isfinite(flow) && flow >= 0 &&
                 flow <= maxFlow;
    bool wanted = mode == ControlMode::POWER ? power > 0 : (mode == ControlMode::FLOW ? flow > 0 : pressure > 0);
    bool invalidated = command.token != coffee::generation[coffee::Pump];
    uint32_t token = ++coffee::generation[coffee::Pump];
    if (!valid || !wanted || (mode != ControlMode::POWER && !_pressureSensor->valid()) || !_psm.authorize()) {
        _psm.stop();
        command = {};
        command.token = token;
        _power = _currentFlow = 0;
        resetController = true;
        return;
    }
    // Intentional narrowing of the original safety plan's "clear on setpoint change" rule:
    // a valid same-mode refresh keeps the last committed duty and the in-progress PSM cycle.
    // Safety intent still holds because every command advances the pump generation (so an older
    // calculation cannot commit), while mode changes, revoked demands, explicit stops, and
    // low-pressure cutoffs still clear pulse state synchronously.
    const bool changedMode = command.mode != mode;
    const bool pressureOff = pumpPressureOff(mode == ControlMode::PRESSURE, mode == ControlMode::FLOW, pressure,
                                             PressureController::kPressureOffThreshold);
    const PumpRefreshAction action = pumpRefreshAction(changedMode, invalidated, pressureOff);
    if (action.clearOutput) {
        _psm.set(0);
        _power = 0;
    }
    if (action.resetController)
        resetController = true;
    command = {mode, power, pressure, flow, token};
    if (mode == ControlMode::POWER) {
        _power = power;
        _psm.set(static_cast<unsigned>(power));
    }
}
#endif

void DimmedPump::setPower(float setpoint) {
#ifdef ARDUINO_ARCH_STM32
    commandPump(ControlMode::POWER, setpoint, 0, 0);
#else
    ESP_LOGV(LOG_TAG, "Setting power to %2f", setpoint);
    _ctrlPressure = setpoint > 0 ? 20.0f : 0.0f;
    _mode = ControlMode::POWER;
    _power = std::clamp(setpoint, 0.0f, 100.0f);
    _controllerPower = _power; // Feed manual control back into pressure controller
    _ctrlFlow = 0.0f;
    _ctrlPressure = 0.0f;
    if (_power == 0.0f) {
        _currentFlow = 0.0f;
    }
    _psm.set(static_cast<int>(_binaryMode ? (_power > 0 ? 100.0f : 0.0f) : _power));
#endif
}

float DimmedPump::getCoffeeVolume() {
#ifdef ARDUINO_ARCH_STM32
    return reportedVolume;
#else
    return _pressureController.getCoffeeOutputEstimate();
#endif
}

float DimmedPump::getPumpFlow() { return _currentFlow; }

float DimmedPump::getPuckFlow() {
#ifdef ARDUINO_ARCH_STM32
    return reportedPuckFlow;
#else
    return _pressureController.getCoffeeFlowRate();
#endif
}

float DimmedPump::getPuckResistance() {
#ifdef ARDUINO_ARCH_STM32
    return reportedResistance;
#else
    return _pressureController.getPuckResistance();
#endif
}

void DimmedPump::tare() {
#ifdef ARDUINO_ARCH_STM32
    coffee::Guard lock;
    tareRequested = true;
#else
    _pumpedWater = 0.0f;
    _pressureController.tare();
    _pressureController.reset();
#endif
}

void DimmedPump::loopTask(void *arg) {
    auto *pump = static_cast<DimmedPump *>(arg);
    TickType_t lastWake = xTaskGetTickCount();
    uint8_t intervalIndex = 0;
#if defined(ARDUINO_ARCH_STM32) && GM_PSM_DIAG
    TickType_t lastReport = lastWake;
#endif
    while (true) {
        pump->loop();
#ifdef ARDUINO_ARCH_STM32
        coffee::heartbeat(coffee::PumpTask);
#if GM_PSM_DIAG
        if (xTaskGetTickCount() - lastReport >= pdMS_TO_TICKS(1000)) {
            lastReport = xTaskGetTickCount();
            pump->_psm.report();
        }
#endif
#endif
        xTaskDelayUntil(&lastWake, pdMS_TO_TICKS(pressureControlIntervalMs(pump->_controlRate, intervalIndex)));
        intervalIndex = (intervalIndex + 1) % 3;
    }
}

#ifndef ARDUINO_ARCH_STM32
void DimmedPump::updatePower(bool freshPressure, float sampleTime, float elapsed) {
    _pumpedWater += _currentFlow * elapsed;
    _pressureController.update(static_cast<PressureController::ControlMode>(_mode), freshPressure, sampleTime, elapsed);
    if (_mode != ControlMode::POWER) {
        // The floor is not fed back: below vane speed it moves no water, so the flow model keeps the raw output.
        const bool floor = (_ctrlPressure > 0.0f || _ctrlFlow > 0.0f) && _controllerPower < _minPower;
        _power = floor ? _minPower : _controllerPower;
    }
    if (_binaryMode) {
        int binaryPower = (_controllerPower > 0 || _ctrlPressure > 0 || _ctrlFlow > 0) ? 100 : 0;
        _psm.set(binaryPower);
    } else {
        _psm.set(static_cast<int>(_power));
    }
}

#endif

void DimmedPump::setFlowTarget(float targetFlow, float pressureLimit) {
#ifdef ARDUINO_ARCH_STM32
    commandPump(ControlMode::FLOW, 0, pressureLimit, targetFlow);
#else
    _mode = ControlMode::FLOW;
    _ctrlFlow = targetFlow;
    _ctrlPressure = pressureLimit;
    _pressureController.setPressureLimit(pressureLimit);
#endif
}

void DimmedPump::setPressureTarget(float targetPressure, float flowLimit) {
#ifdef ARDUINO_ARCH_STM32
    commandPump(ControlMode::PRESSURE, 0, targetPressure, flowLimit);
#else
    _mode = ControlMode::PRESSURE;
    _ctrlFlow = flowLimit;
    _ctrlPressure = targetPressure;
    _pressureController.setFlowLimit(flowLimit);
#endif
}

void DimmedPump::setValveState(bool open) { _valveStatus = open; }

void DimmedPump::setBinaryMode(bool binaryMode) { _binaryMode = binaryMode; }

void DimmedPump::setMinPower(float minPower) { _minPower = std::isfinite(minPower) ? std::clamp(minPower, 0.0f, 100.0f) : 0.0f; }

void DimmedPump::setPumpFlowCoeff(float oneBarFlow, float nineBarFlow) {
#ifdef ARDUINO_ARCH_STM32
    if (!std::isfinite(oneBarFlow) || !std::isfinite(nineBarFlow))
        return;
    coffee::Guard lock;
    coeff[0] = oneBarFlow;
    coeff[1] = nineBarFlow;
    coeffPending = twoPointCoeff = true;
#else
    _pressureController.setPumpFlowCoeff(oneBarFlow, nineBarFlow);
#endif
}

void DimmedPump::setPumpFlowPolyCoeffs(float a, float b, float c, float d) {
#ifdef ARDUINO_ARCH_STM32
    if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c) || !std::isfinite(d))
        return;
    coffee::Guard lock;
    coeff[0] = a;
    coeff[1] = b;
    coeff[2] = c;
    coeff[3] = d;
    coeffPending = true;
    twoPointCoeff = false;
#else
    _pressureController.setPumpFlowPolyCoeffs(a, b, c, d);
#endif
}

void DimmedPump::setPumpSlipPolyCoeffs(float a, float b, float c, float d) {
    _pressureController.setPumpSlipPolyCoeffs(a, b, c, d);
}

void DimmedPump::setGains(float commutationGain, float convergenceGain, float integralGain) {
    _pressureController.setGains(commutationGain, convergenceGain, integralGain);
}
