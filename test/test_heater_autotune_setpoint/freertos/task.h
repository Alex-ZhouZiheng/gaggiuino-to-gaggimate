#pragma once
#include "FreeRTOS.h"
inline int xTaskCreate(void (*)(void *), const char *, uint32_t, void *, int, xTaskHandle *) { return 1; }
inline TickType_t xTaskGetTickCount() { return 0; }
inline void xTaskDelayUntil(TickType_t *, TickType_t) {}
inline void vTaskDelay(TickType_t) {}
