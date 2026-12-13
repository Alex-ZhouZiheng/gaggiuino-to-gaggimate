// Force-included (-include) into every translation unit of the STM32 controller build, framework and C files
// included, so it only declares things and pulls in nothing but <stdint.h>/<stdarg.h>.
#ifndef GM_ESP_COMPAT_H
#define GM_ESP_COMPAT_H
#ifndef __ASSEMBLER__

#include <stdarg.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void gm_fatal_reset(void);
#ifdef NDEBUG
#define Error_Handler() gm_fatal_reset()
#define _Error_Handler(msg, val) gm_fatal_reset()
#endif
void gm_log_printf(char level, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#ifdef __cplusplus
}
#endif

// 0 none, 1 error, 2 warn, 3 info, 4 debug, 5 verbose (same scale as CORE_DEBUG_LEVEL on the ESP32)
#ifndef GM_LOG_LEVEL
#define GM_LOG_LEVEL 3
#endif
#ifndef GM_CONTROL_LOG
#define GM_CONTROL_LOG 0
#endif
#ifndef GM_CONTROL_TIMING
#define GM_CONTROL_TIMING 0
#endif

#if GM_LOG_LEVEL > 0 && defined(__cplusplus)
#include "GaggiuinoLog.h"
#define GM_EMIT_LOG coffee::log::write
#else
#define GM_EMIT_LOG gm_log_printf
#endif

#define GM_LOG_AT(lvl, ch, tag, fmt, ...)                                                                                        \
    do {                                                                                                                         \
        if (GM_LOG_LEVEL >= (lvl))                                                                                               \
            GM_EMIT_LOG(ch, tag, fmt, ##__VA_ARGS__);                                                                          \
    } while (0)
#define ESP_LOGE(tag, fmt, ...) GM_LOG_AT(1, 'E', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) GM_LOG_AT(2, 'W', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) GM_LOG_AT(3, 'I', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) GM_LOG_AT(4, 'D', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) GM_LOG_AT(5, 'V', tag, fmt, ##__VA_ARGS__)

#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif

#ifdef __cplusplus
class EspClass {
  public:
    [[noreturn]] void restart();
    uint32_t getFreeHeap();
};
extern EspClass ESP;

// LEDC PWM (dual-boiler lights only) mapped onto analogWrite.
bool ledcSetup(uint8_t channel, uint32_t frequency, uint8_t resolutionBits);
void ledcAttachPin(uint8_t pin, uint8_t channel);
void ledcWrite(uint8_t channel, uint32_t duty);
#endif

// On the ESP32 <Arduino.h> drags in FreeRTOS and Wire1 is a core object; the controller sources rely on both. Mirror
// that for C++ units that can see the libraries (the framework's own sources cannot, and do not need them).
#if defined(__cplusplus) && defined(ARDUINO_ARCH_STM32) && __has_include(<STM32FreeRTOS.h>)
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#if __has_include(<Wire.h>)
#include "EspWire.h"
#endif
#endif

#endif // __ASSEMBLER__
#endif // GM_ESP_COMPAT_H
