#include "GaggiuinoSafety.h"
#include "EspWire.h"
#include "GaggiuinoOta.h"
#include "Update.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <Arduino.h>
#include <malloc.h>
#include <new>
#if GM_LOG_LEVEL > 0
#include "GaggiuinoBenchDiag.h"
#if GM_CONTROL_LOG
#include "GaggiuinoControlLog.h"
#endif
#include "usbd_cdc.h"
#include "usbd_cdc_if.h"
#include <cstring>
extern "C" USBD_HandleTypeDef hUSBD_Device_CDC;
extern "C" __IO bool dtrState;
#endif
#include <stdio.h>

// Do not route newlib diagnostics onto the display UART or USB.
extern "C" int _write(int, char *, int size) { return size; }

EspClass ESP;
UpdateClass Update;
EspTwoWire Wire1;

// ---------------------------------------------------------------------------------------------------------------- ESP

void EspClass::restart() {
    if (coffee::ota::launchPending())
        coffee::ota::launch(); // a verified update waits for the option-byte reload that swaps the banks
    gm_fatal_reset();
    __builtin_unreachable();
}

uint32_t EspClass::getFreeHeap() {
    const struct mallinfo mi = mallinfo();
    return static_cast<uint32_t>(mi.fordblks);
}

// --------------------------------------------------------------------------------------------------------------- ledc

namespace {
constexpr uint8_t LEDC_CHANNELS = 8;
struct LedcChannel {
    uint32_t pin = 0xFFFFFFFF;
    uint32_t frequency = 5000;
    uint8_t bits = 8;
};
LedcChannel ledc[LEDC_CHANNELS];
} // namespace

bool ledcSetup(uint8_t channel, uint32_t frequency, uint8_t resolutionBits) {
    if (channel >= LEDC_CHANNELS)
        return false;
    ledc[channel].frequency = frequency;
    ledc[channel].bits = resolutionBits;
    return true;
}

void ledcAttachPin(uint8_t pin, uint8_t channel) {
    if (channel < LEDC_CHANNELS)
        ledc[channel].pin = pin;
}

void ledcWrite(uint8_t channel, uint32_t duty) {
    if (channel >= LEDC_CHANNELS || ledc[channel].pin == 0xFFFFFFFF)
        return;
    analogWriteFrequency(ledc[channel].frequency);
    analogWriteResolution(ledc[channel].bits);
    analogWrite(ledc[channel].pin, duty);
}

// ------------------------------------------------------------------------------------------------------- fault paths

extern "C" BaseType_t __real_xTaskCreate(TaskFunction_t, const char *, configSTACK_DEPTH_TYPE, void *, UBaseType_t,
                                         TaskHandle_t *);
extern "C" BaseType_t __wrap_xTaskCreate(TaskFunction_t fn, const char *name, configSTACK_DEPTH_TYPE depth, void *arg,
                                         UBaseType_t priority, TaskHandle_t *handle) {
    if (__real_xTaskCreate(fn, name, depth, arg, priority, handle) != pdPASS)
        gm_fatal_reset();
    return pdPASS;
}

// Printing is unsafe with a corrupted stack or an empty heap; reset and let the display report the lost link.
extern "C" void vApplicationStackOverflowHook(TaskHandle_t, char *) { gm_fatal_reset(); }

extern "C" void vApplicationMallocFailedHook(void) { gm_fatal_reset(); }

// ------------------------------------------------------------------------------------------------------------ logging

namespace {
bool schedulerRunning() { return xTaskGetSchedulerState() == taskSCHEDULER_RUNNING; }
#if GM_LOG_LEVEL > 0
QueueHandle_t logs;
volatile unsigned droppedLogs;
coffee::log::RemoteSink volatile remoteSink;
void drain(void *) {
    coffee::log::Record record;
    for (;;) {
#if GM_CONTROL_LOG
        const TickType_t waitTicks = pdMS_TO_TICKS(10);
#else
        const TickType_t waitTicks = portMAX_DELAY;
#endif
        if (xQueueReceive(logs, &record, waitTicks) == pdTRUE) {
            volatile auto &diag = coffee::bench::diag();
            ++diag.dequeued;
            char line[160];
            int prefix = snprintf(line, sizeof(line), "%c (%lu) %s: ", record.level, record.time, record.tag);
            if (prefix < 0 || size_t(prefix) >= sizeof(line)-1) continue;
            record.render(line+prefix, sizeof(line)-prefix, record);
            size_t len = strlen(line);
            std::memcpy(const_cast<char *>(diag.lastLine), line, len + 1);
            if (const auto sink = remoteSink)
                sink(line, len);
            // The USB IRQ can reset the queue and free class data on disconnect.
            // Make a single bounded enqueue while it cannot invalidate either.
            {
                coffee::Guard lock;
                if (!CDC_connected())
                    ++diag.notConnected;
                else {
                    // Whole lines only: a line that does not fit is dropped, never cut. At most sizeof(line) bytes
                    // are copied here, so the time with interrupts masked stays bounded.
                    size_t room = CDC_TransmitQueue_WriteSize(&TransmitQueue);
                    if (len + 1 < sizeof(line) && len + 1 <= room) {
                        line[len] = '\n';
                        CDC_TransmitQueue_Enqueue(&TransmitQueue, reinterpret_cast<uint8_t *>(line), len + 1);
                        room -= len + 1;
                        if (droppedLogs) {
                            char note[48];
                            int n = snprintf(note, sizeof(note), "W (%lu) log: %u lines dropped\n",
                                             static_cast<unsigned long>(millis()), droppedLogs);
                            if (n > 0 && size_t(n) < sizeof(note) && size_t(n) <= room) {
                                CDC_TransmitQueue_Enqueue(&TransmitQueue, reinterpret_cast<uint8_t *>(note), n);
                                droppedLogs = 0;
                            }
                        }
                        CDC_continue_transmit();
                        ++diag.sent;
                    } else {
                        ++droppedLogs;
                        ++diag.noRoom;
                    }
                }
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
#if GM_CONTROL_LOG
        else {
            const bool otaPaused = Update.isRunning() || coffee::ota::launchPending();
            coffee::control_log::stepExport(millis(), remoteSink, coffee::bench::diag().boots, otaPaused);
        }
#else
        else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
#endif
    }
}
#endif
} // namespace

void coffee::startLogging() {
#if GM_LOG_LEVEL > 0
    volatile auto &diag = coffee::bench::diag();
    if (diag.magic != coffee::bench::Magic) {
        std::memset(const_cast<coffee::bench::Diag *>(&diag), 0, sizeof(coffee::bench::Diag));
        diag.magic = coffee::bench::Magic;
    }
    ++diag.boots;
    diag.produced = diag.enqueueFailed = diag.dequeued = diag.notConnected = diag.noRoom = diag.sent = 0;
    logs = xQueueCreate(8, sizeof(coffee::log::Record));
    if (!logs)
        gm_fatal_reset();
    Serial.begin(115200);
    xTaskCreate(drain, "USB log", 1024, nullptr, 0, nullptr);
#endif
}
#if GM_LOG_LEVEL > 0
bool coffee::log::available() { return !__get_IPSR() && !__get_PRIMASK() && logs && schedulerRunning(); }
void coffee::log::enqueue(Record &record) {
    record.time = millis();
    ++coffee::bench::diag().produced;
    if (xQueueSend(logs, &record, 0) != pdTRUE) {
        coffee::Guard lock;
        ++droppedLogs;
        ++coffee::bench::diag().enqueueFailed;
    }
}
void coffee::log::setRemoteSink(RemoteSink sink) { remoteSink = sink; }
void coffee::log::snapshotUsb() {
    volatile auto &diag = coffee::bench::diag();
    diag.devState = hUSBD_Device_CDC.dev_state;
    diag.dtr = dtrState;
    auto *cdc = static_cast<USBD_CDC_HandleTypeDef *>(hUSBD_Device_CDC.pClassData);
    diag.txState = cdc != nullptr ? cdc->TxState : 0xFFFFFFFFu;
    diag.connected = CDC_connected();
}
#endif
// All in-tree log producers are C++. C diagnostics can still enqueue their literal formats.
extern "C" void gm_log_printf(char level, const char *tag, const char *fmt, ...) {
#if GM_LOG_LEVEL > 0
    coffee::log::write(level, tag, "%s", fmt);
#endif
}

// -------------------------------------------------------------------------------------------------------------- delay

// Linked with -Wl,--wrap=delay: the core's delay() spins on the tick counter, which would starve every
// lower-priority task. Once the scheduler runs, block the calling task instead.

extern "C" void __wrap_delay(uint32_t ms) {
    if (schedulerRunning() && __get_IPSR() == 0) {
        vTaskDelay(ms == 0 ? 0 : pdMS_TO_TICKS(ms) + 1); // +1: at least `ms`, as on the ESP32 port's rounding
        return;
    }
    const uint32_t start = millis();
    while (millis() - start < ms) {
    }
}

// ----------------------------------------------------------------------------------------------------------- esp_timer

struct gm_esp_timer {
    esp_timer_cb_t callback;
    void *arg;
    const char *name;
    TickType_t due;
    TickType_t period; // 0 = one-shot
    bool armed;
    bool running;
    gm_esp_timer *next;
};

namespace {
gm_esp_timer *timers = nullptr;
TaskHandle_t timerTask = nullptr;
SemaphoreHandle_t timerMutex = nullptr;
constexpr uint32_t TIMER_TASK_STACK_BYTES = 4096;
constexpr UBaseType_t TIMER_TASK_PRIORITY = 3; // above the 1-2 used by the controller tasks, like esp_timer's task

TickType_t usToTicks(uint64_t us) {
    const uint64_t ticks = (us * configTICK_RATE_HZ + 999999ULL) / 1000000ULL;
    return ticks == 0 ? 1 : static_cast<TickType_t>(ticks);
}

void timerTaskFn(void *) {
    for (;;) {
        TickType_t wait = portMAX_DELAY;
        gm_esp_timer *fire = nullptr;
        xSemaphoreTake(timerMutex, portMAX_DELAY);
        const TickType_t now = xTaskGetTickCount();
        for (gm_esp_timer *t = timers; t != nullptr; t = t->next) {
            if (!t->armed)
                continue;
            const TickType_t remaining = static_cast<TickType_t>(t->due - now);
            if (static_cast<int32_t>(remaining) <= 0) {
                fire = t;
                break;
            }
            if (remaining < wait)
                wait = remaining;
        }
        esp_timer_cb_t cb = nullptr;
        void *arg = nullptr;
        if (fire != nullptr) {
            fire->running = true;
            cb = fire->callback;
            arg = fire->arg;
            if (fire->period != 0)
                fire->due += fire->period;
            else
                fire->armed = false;
        }
        xSemaphoreGive(timerMutex);
        if (cb != nullptr) {
            cb(arg); // callbacks may re-arm timers, so the lock is not held here
            xSemaphoreTake(timerMutex, portMAX_DELAY);
            fire->running = false;
            xSemaphoreGive(timerMutex);
            continue;
        }
        ulTaskNotifyTake(pdTRUE, wait);
    }
}

bool ensureTimerTask() {
    if (timerTask != nullptr)
        return true;
    taskENTER_CRITICAL();
    if (timerMutex == nullptr)
        timerMutex = xSemaphoreCreateMutex();
    taskEXIT_CRITICAL();
    if (timerMutex == nullptr)
        return false;
    xSemaphoreTake(timerMutex, portMAX_DELAY);
    if (timerTask == nullptr && xTaskCreate(timerTaskFn, "esp_timer", gm_stack_words(TIMER_TASK_STACK_BYTES), nullptr,
                                            TIMER_TASK_PRIORITY, &timerTask) != pdPASS)
        timerTask = nullptr;
    xSemaphoreGive(timerMutex);
    return timerTask != nullptr;
}

gm_esp_timer **findTimer(esp_timer_handle_t handle) {
    gm_esp_timer **p = &timers;
    while (*p && *p != handle)
        p = &(*p)->next;
    return p;
}

esp_err_t arm(esp_timer_handle_t timer, uint64_t us, bool periodic) {
    if (timer == nullptr || timerMutex == nullptr)
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(timerMutex, portMAX_DELAY);
    if (!*findTimer(timer)) {
        xSemaphoreGive(timerMutex);
        return ESP_ERR_INVALID_ARG;
    }
    if (timer->armed) {
        xSemaphoreGive(timerMutex);
        return ESP_ERR_INVALID_STATE; // same contract as esp_timer: stop first
    }
    const TickType_t ticks = usToTicks(us);
    timer->due = xTaskGetTickCount() + ticks;
    timer->period = periodic ? ticks : 0;
    timer->armed = true;
    xSemaphoreGive(timerMutex);
    xTaskNotifyGive(timerTask);
    return ESP_OK;
}
} // namespace

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out) {
    if (args == nullptr || args->callback == nullptr || out == nullptr)
        return ESP_ERR_INVALID_ARG;
    if (args->dispatch_method != ESP_TIMER_TASK)
        return ESP_ERR_INVALID_ARG;
    if (!ensureTimerTask())
        return ESP_ERR_NO_MEM;
    auto *t = new (std::nothrow) gm_esp_timer{args->callback, args->arg, args->name, 0, 0, false, false, nullptr};
    if (!t)
        return ESP_ERR_NO_MEM;
    xSemaphoreTake(timerMutex, portMAX_DELAY);
    t->next = timers;
    timers = t;
    xSemaphoreGive(timerMutex);
    *out = t;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us) { return arm(timer, timeout_us, false); }

esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us) { return arm(timer, period_us, true); }

esp_err_t esp_timer_stop(esp_timer_handle_t timer) {
    if (timer == nullptr || timerMutex == nullptr)
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(timerMutex, portMAX_DELAY);
    if (!*findTimer(timer)) {
        xSemaphoreGive(timerMutex);
        return ESP_ERR_INVALID_ARG;
    }
    const bool wasArmed = timer->armed;
    timer->armed = false;
    xSemaphoreGive(timerMutex);
    xTaskNotifyGive(timerTask);
    return wasArmed ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t esp_timer_delete(esp_timer_handle_t timer) {
    if (timer == nullptr || timerMutex == nullptr)
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(timerMutex, portMAX_DELAY);
    auto **p = findTimer(timer);
    if (!*p || timer->armed || timer->running) {
        auto error = *p ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        xSemaphoreGive(timerMutex);
        return error;
    }
    *p = timer->next;
    xSemaphoreGive(timerMutex);
    xTaskNotifyGive(timerTask);
    delete timer;
    return ESP_OK;
}

int64_t esp_timer_get_time(void) {
    // micros() wraps after ~71 minutes; extend it to 64 bits. Callers are tasks, so a critical section is enough.
    static uint32_t last = 0;
    static uint64_t high = 0;
    taskENTER_CRITICAL();
    const uint32_t now = micros();
    if (now < last)
        high += 1ULL << 32;
    last = now;
    const int64_t result = static_cast<int64_t>(high | now);
    taskEXIT_CRITICAL();
    return result;
}
