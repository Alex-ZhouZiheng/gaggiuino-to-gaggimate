#include "Heater.h"
#include "HeaterCoordinator.h"
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#ifdef ARDUINO_ARCH_STM32
#include <GaggiuinoSafety.h>
#endif

Heater::Heater(TemperatureSensor *sensor, uint8_t heaterPin, const heater_error_callback_t &error_callback,
               const pid_result_callback_t &pid_callback, const heater_autotune_fail_callback_t &autotune_fail_callback)
    : sensor(sensor), heaterPin(heaterPin), taskHandle(nullptr), error_callback(error_callback), pid_callback(pid_callback),
      autotune_fail_callback(autotune_fail_callback) {

    simplePid = std::make_unique<SimplePID>(&output, &temperature, &setpoint);
    autotuner = std::make_unique<Autotune>();
}

void Heater::setup() {
    pinMode(heaterPin, OUTPUT);
    setupPid();
    xTaskCreate(loopTask, "Heater::loop", configMINIMAL_STACK_SIZE * 4, this, 1, &taskHandle);
}

void Heater::setupPid() {
    simplePid->setSamplingFrequency(TUNER_OUTPUT_SPAN / 1000.0f);
    simplePid->setCtrlOutputLimits(0.0f, TUNER_OUTPUT_SPAN);
    simplePid->activateSetPointFilter(false);
    simplePid->activateFeedForward(false);
    simplePid->reset();
}

void Heater::setupAutotune(int testTimeSec, int windowSize, int heaterWattage) {
    // SIMC rebuild: first BLE arg = test-duration seconds (see Autotune.h),
    // not legacy phase-margin aggressiveness. Slope threshold + confirmation
    // count owned by Autotune.h defaults (0.1 °C/s, 5 confirms) — quantisation
    // resilience. Wattage stashed for loopAutotune → combinedKff = 1000 / W.
    autotuner->setWindowsize(windowSize > 0 ? windowSize : 6);
    autotuner->setTimeOut(static_cast<float>(testTimeSec > 0 ? testTimeSec : 120));
    autotuneHeaterWattage = heaterWattage > 0 ? heaterWattage : 0;
    autotuner->reset();
}

void Heater::loop() {
#ifdef ARDUINO_ARCH_STM32
    bool reset, tune, newGains;
    float gains[3];
    int seconds, window, watts;
    {
        coffee::Guard lock;
        reset = iterationGeneration != commandGeneration;
        iterationGeneration = commandGeneration;
        setpoint = requestedSetpoint;
        tune = tunePending;
        seconds = tuneSeconds;
        window = tuneWindow;
        watts = tuneWatts;
        tunePending = false;
        newGains = gainsPending;
        gainsPending = false;
        std::copy(requestedGains, requestedGains + 3, gains);
        if (coffee::faults || commandGeneration != coffee::generation[coffee::Boiler]) {
            setpoint = output = 0;
            autotuning = tune = false;
        }
    }
    if (newGains)
        simplePid->setControllerPIDGains(gains[0], gains[1], gains[2], 0);
    if (reset || newGains) {
        simplePid->reset();
        output = 0;
        windowStartTime = millis();
    }
    if (tune)
        setupAutotune(seconds, window, watts);
#endif
    if (!sensor->isErrorState() && autotuning) {
        loopAutotune();
        return;
    }

    if (sensor->isErrorState() || setpoint <= 0.0f) {
        simplePid->setMode(SimplePID::Control::manual);
        requestOutput(false);
        temperature = sensor->read();
        return;
    }
    simplePid->setMode(SimplePID::Control::automatic);

    loopPid();
}

void Heater::setSetpoint(float setpoint) {
#ifdef ARDUINO_ARCH_STM32
    coffee::Guard lock;
    if (coffee::faults || !std::isfinite(setpoint) || setpoint < 0 || setpoint > MAX_SAFE_TEMP || sensor->isErrorState())
        setpoint = 0;
    // As upstream: a running autotune owns the boiler, and a setpoint command only records the target the PID resumes
    // with afterwards. The display sends standby's 0 °C right after the autotune command, which used to cancel the test
    // without a reply. stop() clears autotuning first, so safe-off and the fault paths still end the test here.
    if (autotuning && !coffee::faults && commandGeneration == coffee::generation[coffee::Boiler]) {
        requestedSetpoint = setpoint;
        return;
    }
    if (requestedSetpoint != setpoint || !setpoint || commandGeneration != coffee::generation[coffee::Boiler]) {
        commandGeneration = ++coffee::generation[coffee::Boiler];
        requestedSetpoint = setpoint;
        autotuning = tunePending = false;
        coffee::boilerOff();
    }
#else
    if (this->setpoint != setpoint) {
        this->setpoint = setpoint;
        ESP_LOGV(LOG_TAG, "Set setpoint %f°C", setpoint);
    }
#endif
}

void Heater::setTunings(float Kp, float Ki, float Kd) {
#ifdef ARDUINO_ARCH_STM32
    if (!std::isfinite(Kp) || !std::isfinite(Ki) || !std::isfinite(Kd) || Kp < 0 || Ki < 0 || Kd < 0)
        return;
    coffee::Guard lock;
    if (requestedGains[0] != Kp || requestedGains[1] != Ki || requestedGains[2] != Kd) {
        requestedGains[0] = Kp;
        requestedGains[1] = Ki;
        requestedGains[2] = Kd;
        gainsPending = true;
    }
#else
    if (simplePid->getKp() != Kp || simplePid->getKi() != Ki || simplePid->getKd() != Kd) {
        simplePid->setControllerPIDGains(Kp, Ki, Kd, 0.0f);
        simplePid->reset();
        ESP_LOGV(LOG_TAG, "Set tunings to Kp: %f, Ki: %f, Kd: %f", Kp, Ki, Kd);
    }
#endif
}

void Heater::stop() {
    autotuning = false;
    setSetpoint(0.0f);
    requestOutput(false); // cut the relay now instead of on the heater task's next tick
}

void Heater::setThermalFeedforward(float *pumpFlowPtr, float incomingWaterTemp, int *valveStatusPtr) {
    pumpFlowRate = pumpFlowPtr;
    valveStatus = valveStatusPtr;
    this->incomingWaterTemp = incomingWaterTemp;

    ESP_LOGI(LOG_TAG, "Thermal feedforward setup - incoming water temp: %.1f°C, valve tracking: %s", incomingWaterTemp,
             valveStatusPtr ? "enabled" : "disabled");
    ESP_LOGI(LOG_TAG, "Feedforward will be %s based on Kff value (currently %.3f)", combinedKff > 0.0f ? "ENABLED" : "DISABLED",
             combinedKff);
}

void Heater::setFeedforwardScale(float combinedKff) {
#ifdef ARDUINO_ARCH_STM32
    if (!std::isfinite(combinedKff) || combinedKff < 0)
        return;
#endif
    this->combinedKff = combinedKff;
    ESP_LOGI(LOG_TAG, "Combined feedforward gain (Kff) set to: %.3f output units per watt", combinedKff);
}

void Heater::autotune(int testTimeSec, int windowSize, int heaterWattage) {
#ifdef ARDUINO_ARCH_STM32
    coffee::Guard lock;
    if (coffee::faults || sensor->isErrorState() || sensor->safetyTemperature() >= MAX_AUTOTUNE_TEMP || testTimeSec < 30 ||
        testTimeSec > 300 || windowSize < 4 || windowSize > 20 ||
        (heaterWattage && (heaterWattage < 300 || heaterWattage > 1500)))
        return;
    commandGeneration = ++coffee::generation[coffee::Boiler];
    requestedSetpoint = 0;
    tuneSeconds = testTimeSec;
    tuneWindow = windowSize;
    tuneWatts = heaterWattage;
    tunePending = true;
    coffee::boilerOff();
#else
    setupAutotune(testTimeSec, windowSize, heaterWattage);
#endif
    autotuning = true;
}

void Heater::loopPid() {
    softPwm(TUNER_OUTPUT_SPAN);
    temperature = sensor->read();

    // Calculate and set disturbance feedforward BEFORE PID update
    // Only apply thermal feedforward when Kf>0, valve is open, and water is flowing
#ifdef ARDUINO_ARCH_STM32
    float currentFlowRate, gain;
    bool valveOpen;
    {
        coffee::Guard lock;
        currentFlowRate = pumpFlowRate ? *pumpFlowRate : 0;
        valveOpen = valveStatus && *valveStatus;
        gain = combinedKff;
    }
    if (gain > 0 && currentFlowRate > 0.01f && valveOpen) {
        float disturbanceGain = calculateDisturbanceFeedforwardGain(currentFlowRate, gain);
#else
    if (combinedKff > 0.0f && pumpFlowRate && *pumpFlowRate > 0.01f && valveStatus && *valveStatus != 0) {
        float currentFlowRate = *pumpFlowRate; // Use raw flow rate for fast response
        float disturbanceGain = calculateDisturbanceFeedforwardGain();
#endif

        // Apply smoothed temperature-based safety scaling
        float tempError = temperature - setpoint;
        float rawSafetyFactor = calculateSafetyScaling(tempError);

        // Smooth safety factor transitions to reduce oscillations
        const float safetyAlpha = 0.85f; // Faster response for quicker feedforward
        float safetyFactor = safetyAlpha * rawSafetyFactor + (1.0f - safetyAlpha) * lastSafetyFactor;
        lastSafetyFactor = safetyFactor;

        disturbanceGain *= safetyFactor;

        // Set the disturbance feedforward in SimplePID
        simplePid->setDisturbanceFeedforward(currentFlowRate, disturbanceGain);

    } else {
        simplePid->setDisturbanceFeedforward(0.0f, 0.0f);
    }

    // Now run PID with proper feedforward integrated
    bool pidUpdated = simplePid->update();

    if (pidUpdated) {
#ifdef ARDUINO_ARCH_STM32
        // The PID keeps running underneath, so its integral and derivative are current when it takes over inside the band.
        if (setpoint >= STEAM_MIN_SETPOINT && temperature < setpoint - STEAM_FULL_POWER_BAND)
            output = TUNER_OUTPUT_SPAN;
#endif
        plot(output, 1.0f, 1);
    }
}

void Heater::loopAutotune() {
    simplePid->setMode(SimplePID::Control::manual);
    autotuner->reset();
    long microseconds;
    long loopInterval = (static_cast<long>(TUNER_OUTPUT_SPAN) - 1L) * 1000L;
    while (autotuning && !autotuner->isFinished()) {
        microseconds = micros();
        // Re-check sensor every iteration. Heater::loop entry gate sampled
        // once — mid-test fault would leave relay stuck at full power for
        // rest of window. Max31855Thermocouple::read() returns 0 on fault;
        // neither overtemp guard nor autotuner state machine detects it.
        if (sensor->isErrorState()) {
            output = 0.0f;
            autotuning = false;
            softPwm(TUNER_OUTPUT_SPAN);
            ESP_LOGE(LOG_TAG, "Autotune aborted: sensor fault mid-test");
            if (error_callback) {
                error_callback();
            }
            return;
        }
        temperature = sensor->read();
        output = 0.0f;
        if (autotuner->maxPowerOn) {
            output = TUNER_OUTPUT_SPAN;
        }
        ESP_LOGI(LOG_TAG, "Autotuner Cycle: Temperature=%.2f", temperature);
        autotuner->update(temperature, millis() / 1000.0f);
        while (autotuning && micros() - microseconds < loopInterval) {
#ifdef ARDUINO_ARCH_STM32
            if (iterationGeneration != coffee::generation[coffee::Boiler] || coffee::faults)
                return;
            if (sensor->isErrorState() || sensor->safetyTemperature() >= MAX_AUTOTUNE_TEMP) {
                writeOutput(false);
                autotuning = false;
                error_callback();
                return;
            }
#endif
            softPwm(TUNER_OUTPUT_SPAN);
#ifdef ARDUINO_ARCH_STM32
            coffee::heartbeat(coffee::HeaterTask);
#endif
            vTaskDelay(1 / portTICK_PERIOD_MS);
        }
        if (temperature > MAX_AUTOTUNE_TEMP) {
            output = 0.0f;
            autotuning = false;
            softPwm(TUNER_OUTPUT_SPAN);
            // Overtemp abort. Preserve NVS gains — skip pid_callback. Surface
            // as runaway so display drops machine into standby.
            ESP_LOGE(LOG_TAG, "Autotune aborted: temperature %.1f°C exceeds %.1f°C", temperature, MAX_AUTOTUNE_TEMP);
            if (error_callback) {
                error_callback();
            }
            return;
        }
    }
    output = 0.0f;
    softPwm(TUNER_OUTPUT_SPAN);
    if (!autotuning.exchange(false)) {
        ESP_LOGW(LOG_TAG, "Autotune aborted by safety stop");
        return;
    }

    if (autotuner->isTimedOut()) {
        // Reaction/inflection never detected in window. Keep NVS PID — never
        // call pid_callback with zeros (#672 crash). Use dedicated
        // autotune-fail callback (→ ERROR_CODE_AUTOTUNE_TIMEOUT) so display
        // doesn't mistake it for runaway + force pump/valve off.
        // getTimeOut() = configured window. getSystemDelay() only set on
        // success path — reads 0 here.
        ESP_LOGW(LOG_TAG, "Autotune timed out (no inflection within %.1f s) — gains preserved", autotuner->getTimeOut());
        if (autotune_fail_callback) {
            autotune_fail_callback();
        }
        return;
    }

    // Disturbance feedforward (output units per watt of heat loss). With
    // TUNER_OUTPUT_SPAN=1000 and a known heater wattage, "1 watt of
    // compensation maps to (1000 / wattage) PWM duty units". 0 when wattage
    // wasn't supplied — preserves prior no-disturbance-FF behaviour.
    // Variable name avoids shadowing the Heater member combinedKff (Sonar
    // cpp:S1117).
    const float kffFromWattage = autotuneHeaterWattage > 0 ? TUNER_OUTPUT_SPAN / static_cast<float>(autotuneHeaterWattage) : 0.0f;

    pid_callback(autotuner->getKp() * 1000.0f, autotuner->getKi() * 1000.0f, autotuner->getKd() * 1000.0f, kffFromWattage);

    setTunings(autotuner->getKp() * 1000.0f, autotuner->getKi() * 1000.0f, autotuner->getKd() * 1000.0f);
    setFeedforwardScale(kffFromWattage);

    ESP_LOGI(LOG_TAG, "Autotuning finished: Kp=%.4f, Ki=%.4f, Kd=%.4f, Kff=%.4f", autotuner->getKp() * 1000.0f,
             autotuner->getKi() * 1000.0f, autotuner->getKd() * 1000.0f, kffFromWattage);
    // Setpoint-FF (SIMC's 1/k') logged for diagnostics — currently unrouted
    // (SimplePID gainFF stays 0); useful for sanity-checking the identifier
    // without affecting the runtime FF path that uses kffFromWattage above.
    ESP_LOGI(LOG_TAG, "SIMC params: L=%.2fs k'=%.4f°C/s tau2=%.2fs fc=%.4fHz wattage=%dW setpoint_FF=%.2f",
             autotuner->getSystemDelay(), autotuner->getSystemGain(), autotuner->getSystemTau2(), autotuner->getCrossoverFreq(),
             autotuneHeaterWattage, autotuner->getKff() * 1000.0f);
}

#ifdef ARDUINO_ARCH_STM32
float Heater::getDutyCycle() const {
    coffee::Guard lock;
    if (coffee::faults || commandGeneration != coffee::generation[coffee::Boiler] || iterationGeneration != commandGeneration ||
        (!autotuning && requestedSetpoint <= 0) || sensor->isErrorState() || !std::isfinite(output) ||
        output < 0 || output > TUNER_OUTPUT_SPAN) return 0;
    return output / TUNER_OUTPUT_SPAN * 100.0f;
}
#endif

float Heater::softPwm(uint32_t windowSize) {
    // software PWM timer
    unsigned long msNow = millis();
    if (msNow - windowStartTime >= windowSize) {
        windowStartTime = msNow;
    }
    float optimumOutput = output;

#ifdef ARDUINO_ARCH_STM32
    if (!std::isfinite(optimumOutput) || optimumOutput < 0 || optimumOutput > windowSize)
        optimumOutput = 0;
#endif
    requestOutput(static_cast<unsigned long>(optimumOutput) > (msNow - windowStartTime));
    return optimumOutput;
}

void Heater::requestOutput(bool on) {
    if (coordinator != nullptr)
        coordinator->request(this, on);
    else
        writeOutput(on);
}

void Heater::writeOutput(bool on) {
#ifdef ARDUINO_ARCH_STM32
    coffee::Guard lock;
    if (iterationGeneration != coffee::generation[coffee::Boiler]) return;
    on = on && !coffee::faults &&
         (requestedSetpoint > 0 || autotuning) && !sensor->isErrorState();
    GPIOA->BSRR = 1u << (coffee::boilerBit + (on ? 0 : 16));
#else
    digitalWrite(heaterPin, on ? HIGH : LOW);
#endif
}

void Heater::plot(float optimumOutput, float outputScale, uint8_t everyNth) {
    if (plotCount >= everyNth) {
        plotCount = 1;
        ESP_LOGI(LOG_TAG, "PID Plot: output=%.2f, input=%.2f, setpoint=%.2f", optimumOutput * outputScale, temperature, setpoint);
    } else
        plotCount++;
}

#ifdef ARDUINO_ARCH_STM32
float Heater::calculateDisturbanceFeedforwardGain(float currentFlowRate, float gain) {
#else
float Heater::calculateDisturbanceFeedforwardGain() {
    if (combinedKff <= 0.0f || !pumpFlowRate || *pumpFlowRate <= 0.01f) {
        return 0.0f;
    }

    float currentFlowRate = *pumpFlowRate; // Use raw flow rate for fast response

#endif
    // Calculate temperature difference (target - incoming water temperature)
    float tempDelta = setpoint - incomingWaterTemp;
    if (tempDelta <= 0.0f)
        return 0.0f;

    // Calculate thermal power needed per ml/s of flow (Watts per ml/s)
    float powerPerFlowRate = WATER_DENSITY * WATER_SPECIFIC_HEAT * tempDelta + (heatLossWatts / currentFlowRate);
    powerPerFlowRate /= heaterEfficiency;

    // Apply combined Kff directly (output units per watt)
#ifdef ARDUINO_ARCH_STM32
    float gainPerFlowRate = powerPerFlowRate * gain;
#else
    float gainPerFlowRate = powerPerFlowRate * combinedKff;
#endif

    return gainPerFlowRate;
}

float Heater::calculateSafetyScaling(float tempError) {
    // tempError = temperature - setpoint
    // Use smoother, less aggressive safety scaling to reduce oscillations
    if (tempError > 1.0f) {
        return 0.0f; // No FF if more than 1.0°C above setpoint
    } else if (tempError >= 0.0f) {
        // Gradual reduction: 100% at 0°C error, 70% at +1.0°C error
        return 0.7f + 0.3f * (1.0f - tempError / 1.0f);
    } else if (tempError > -1.0f) {
        // Scale from 70% to 100% as temperature drops below setpoint
        return 0.7f + 0.3f * std::abs(tempError) / 1.0f;
    } else {
        return 1.0f; // Full FF when more than 1.0°C below setpoint
    }
}

void Heater::loopTask(void *arg) {
    TickType_t lastWake = xTaskGetTickCount();
    auto *heater = static_cast<Heater *>(arg);
    while (true) {
        heater->loop();
#ifdef ARDUINO_ARCH_STM32
        coffee::heartbeat(coffee::HeaterTask);
#endif
        xTaskDelayUntil(&lastWake, pdMS_TO_TICKS(10));
    }
}
