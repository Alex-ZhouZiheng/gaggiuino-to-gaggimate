// Host stand-in for FreeRTOS, scoped to what Heater.h/.cpp reference.
#pragma once
#include <cstdint>
using TickType_t = uint32_t;
using xTaskHandle = void *;
#define configMINIMAL_STACK_SIZE 128
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) (ms)
