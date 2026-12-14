// Host stand-in for lib/Stm32EspCompat/src/GaggiuinoSafety.h: same names, no PRIMASK, and the boiler pin is a fake
// GPIOA register so a test can see what Heater writes to PA15.
#pragma once
#include <cstdint>

struct FakeGpio {
    uint32_t BSRR = 0;
};
inline FakeGpio fakeGpioA;
#define GPIOA (&fakeGpioA)

namespace coffee {
struct Guard {};
enum Fault : unsigned { Boot = 1, Timeout = 2, Thermal = 4, Options = 8, Stalled = 16, Update = 32 };
enum Actuator { Pump, Boiler, Valve };
enum Task { ControllerTask, HeaterTask, ThermalTask, PumpTask, AdcTask };
constexpr unsigned boilerBit = 15;
inline volatile unsigned faults = 0;
inline volatile uint32_t generation[3]{};
inline unsigned boilerOffCount = 0;
inline void boilerOff() {
    ++boilerOffCount;
    GPIOA->BSRR = 1u << (boilerBit + 16);
}
inline void heartbeat(Task) {}
} // namespace coffee
