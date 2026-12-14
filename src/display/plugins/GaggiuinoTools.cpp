#if defined(GM_GAGGIUINO_TOOLS) && GM_GAGGIUINO_TOOLS
#include "GaggiuinoTools.h"

#include <LittleFS.h>
#include <MD5Builder.h>
#include <Update.h>
#include <display/core/Controller.h>
#include <display/core/PluginManager.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>

namespace {
constexpr const char *LOG_TAG = "GaggiuinoTools";
MD5Builder uploadHash; // one upload at a time

// The screen's own log, captured for /api/controller-log so it can be read without a USB cable (the screen is powered
// from J1 in the machine). Arduino logging (ESP_LOGx/log_x in this firmware, the OTA code included) goes through the
// ROM printf, which also feeds a second output channel; UART0 keeps getting everything. IDF component logs are not
// captured. The ROM printf can run with the cache off or from an ISR, so the hook only copies into a small
// internal-RAM ring; a task moves whole lines into the log buffer.
constexpr uint32_t SCREEN_RING = 4096;
DRAM_ATTR char screenRing[SCREEN_RING];
DRAM_ATTR uint32_t screenHead = 0; // bytes ever written; the reader keeps its own count
DRAM_ATTR portMUX_TYPE screenMux = portMUX_INITIALIZER_UNLOCKED;

void IRAM_ATTR screenPutc(char c) {
    portENTER_CRITICAL_SAFE(&screenMux);
    screenRing[screenHead % SCREEN_RING] = c;
    screenHead++;
    portEXIT_CRITICAL_SAFE(&screenMux);
}

} // namespace

void GaggiuinoTools::setup(Controller *ctrl, PluginManager *pm, AsyncWebServer &server) {
    controller = ctrl;
    pluginManager = pm;
    logBuf = static_cast<char *>(heap_caps_malloc(LOG_CAPACITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    logLock = xSemaphoreCreateMutex();
    if (logBuf != nullptr && logLock != nullptr) {
        controller->getClientController()->onControllerLog([this](const char *line, size_t length) { appendLog(line, length); });
        if (xTaskCreatePinnedToCore(screenLogTask, "ScreenLog", 3072, this, 1, nullptr, 0) == pdPASS) {
            esp_rom_install_channel_putc(2, screenPutc);
        }
    } else {
        ESP_LOGE(LOG_TAG, "No memory for the controller log buffer");
    }

    server.on("/api/controller-log", HTTP_GET, [this](AsyncWebServerRequest *request) { handleLog(request); });
    server.on(
        "/api/controller-ota", HTTP_ANY, [this](AsyncWebServerRequest *request) { handleOta(request); }, nullptr,
        [this](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
            handleOtaBody(request, data, len, index, total);
        });
    server.on(
        "/api/display-ota", HTTP_POST, [this](AsyncWebServerRequest *request) { handleDisplayOta(request); }, nullptr,
        [this](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
            handleDisplayOtaBody(request, data, len, index, total);
        });
}

// ------------------------------------------------------------------------------------------ display update

void GaggiuinoTools::handleDisplayOtaBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                          size_t total) {
    if (index == 0) {
        // A new upload replaces one whose client went away mid-body.
        if (Update.isRunning())
            Update.abort();
        displayRequest = request;
        displayError = "";
        if (!Update.begin(total, U_FLASH)) {
            displayError = Update.errorString();
            return;
        }
        ESP_LOGI(LOG_TAG, "Display image upload: %u bytes", static_cast<unsigned>(total));
    }
    if (request != displayRequest || !displayError.isEmpty())
        return;
    if (Update.write(data, len) != len) {
        displayError = Update.errorString();
        Update.abort();
        return;
    }
    if (index + len == total && !Update.end(true))
        displayError = Update.errorString();
}

void GaggiuinoTools::handleDisplayOta(AsyncWebServerRequest *request) {
    if (request != displayRequest) {
        request->send(409, "text/plain", "Another display update is running");
        return;
    }
    displayRequest = nullptr;
    if (!displayError.isEmpty() || !Update.isFinished()) {
        if (Update.isRunning())
            Update.abort();
        request->send(400, "text/plain", displayError.isEmpty() ? String("Upload incomplete") : displayError);
        return;
    }
    request->send(200, "text/plain", "Display image verified; restarting");
    displayRestartAt = millis();
    displayRestartPending = true;
}

// ------------------------------------------------------------------------------------------------------- log

void GaggiuinoTools::appendLog(const char *line, size_t length) {
    if (xSemaphoreTake(logLock, pdMS_TO_TICKS(20)) != pdTRUE)
        return;
    for (size_t i = 0; i <= length; i++) {
        logBuf[logTotal % LOG_CAPACITY] = i < length ? line[i] : '\n';
        ++logTotal;
    }
    xSemaphoreGive(logLock);
}

void GaggiuinoTools::handleLog(AsyncWebServerRequest *request) {
    if (logBuf == nullptr) {
        request->send(503, "text/plain", "No log buffer");
        return;
    }
    uint64_t from = request->hasArg("from") ? strtoull(request->arg("from").c_str(), nullptr, 10) : 0;
    String body;
    uint64_t next;
    xSemaphoreTake(logLock, portMAX_DELAY);
    const uint64_t oldest = logTotal > LOG_CAPACITY ? logTotal - LOG_CAPACITY : 0;
    const bool lost = from < oldest;
    if (from < oldest || from > logTotal)
        from = oldest;
    const uint64_t end = std::min<uint64_t>(logTotal, from + LOG_MAX_RESPONSE);
    body.reserve(static_cast<unsigned>(end - from) + 32);
    for (uint64_t i = from; i < end; i++)
        body += logBuf[i % LOG_CAPACITY];
    next = end;
    xSemaphoreGive(logLock);
    AsyncWebServerResponse *response = request->beginResponse(200, "text/plain", body);
    response->addHeader("X-Log-Next", String(static_cast<unsigned long long>(next)));
    response->addHeader("X-Log-Lost", lost ? "1" : "0");
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}

// Moves complete screen log lines into the shared log, tagged so they stand apart from the controller's.
void GaggiuinoTools::screenLogTask(void *arg) {
    auto *self = static_cast<GaggiuinoTools *>(arg);
    static constexpr const char *PREFIX = "[screen] ";
    char line[240];
    size_t len = 0;
    uint32_t tail = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        portENTER_CRITICAL(&screenMux);
        const uint32_t head = screenHead;
        portEXIT_CRITICAL(&screenMux);
        if (head - tail > SCREEN_RING) { // the writer lapped us: drop what was overwritten
            tail = head - SCREEN_RING;
            len = 0;
        }
        while (tail != head) {
            const char c = screenRing[tail % SCREEN_RING];
            tail++;
            if (len == 0) {
                memcpy(line, PREFIX, strlen(PREFIX));
                len = strlen(PREFIX);
            }
            if (c == '\n' || len == sizeof(line)) {
                while (len > strlen(PREFIX) && (line[len - 1] == '\r'))
                    len--;
                if (len > strlen(PREFIX))
                    self->appendLog(line, len);
                len = 0;
                if (c == '\n')
                    continue;
                memcpy(line, PREFIX, strlen(PREFIX));
                len = strlen(PREFIX);
            }
            line[len++] = c;
        }
    }
}

// ------------------------------------------------------------------------------------------------- update

const char *GaggiuinoTools::stateName(OtaState state) {
    switch (state) {
    case OtaState::Idle: return "idle";
    case OtaState::Receiving: return "receiving";
    case OtaState::Queued: return "queued";
    case OtaState::Sending: return "sending";
    case OtaState::Done: return "done";
    case OtaState::Failed: return "failed";
    }
    return "?";
}

void GaggiuinoTools::failUpload(const String &why) {
    otaError = why;
    otaState = OtaState::Failed;
    if (uploadFile)
        uploadFile.close();
    LittleFS.remove(IMAGE_PATH);
}

void GaggiuinoTools::handleOtaBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    if (request->method() != HTTP_POST)
        return;
    if (index == 0) {
        if (otaState == OtaState::Queued || otaState == OtaState::Sending) {
            uploadRequest = nullptr; // keep the running transfer; handleOta() answers 409
            return;
        }
        if (uploadFile) // a new upload replaces one whose client went away mid-body
            uploadFile.close();
        uploadRequest = request;
        otaError = "";
        otaSent = 0;
        otaTotal = total;
        if (total == 0 || total > MAX_IMAGE) {
            failUpload("Image size must be 1 byte to 1 MiB");
            return;
        }
        uploadFile = LittleFS.open(IMAGE_PATH, FILE_WRITE);
        if (!uploadFile) {
            failUpload("Could not open " + String(IMAGE_PATH));
            return;
        }
        uploadHash.begin();
        otaState = OtaState::Receiving;
    }
    if (request != uploadRequest || otaState != OtaState::Receiving)
        return;
    if (uploadFile.write(data, len) != len) {
        failUpload("Could not write the image to flash");
        return;
    }
    uploadHash.add(data, len);
    if (index + len == total) {
        uploadFile.close();
        uploadHash.calculate();
        uploadHash.getBytes(uploadMd5);
        ESP_LOGI(LOG_TAG, "Controller image received: %u bytes, md5 %s", static_cast<unsigned>(total),
                 uploadHash.toString().c_str());
        otaState = OtaState::Queued;
    }
}

void GaggiuinoTools::handleOta(AsyncWebServerRequest *request) {
    if (request->method() == HTTP_POST) {
        if (request != uploadRequest) {
            request->send(409, "text/plain", "An update is already running");
            return;
        }
        uploadRequest = nullptr;
        if (otaState == OtaState::Failed) {
            request->send(400, "text/plain", otaError);
            return;
        }
        if (otaState != OtaState::Queued) {
            failUpload("Upload incomplete");
            request->send(400, "text/plain", otaError);
            return;
        }
        request->send(202, "application/json", "{\"state\":\"queued\"}");
        return;
    }
    String json = "{\"state\":\"";
    json += stateName(otaState);
    json += "\",\"sent\":" + String(otaSent) + ",\"total\":" + String(otaTotal) + ",\"error\":\"" + otaError + "\"}";
    request->send(200, "application/json", json);
}

void GaggiuinoTools::loop() {
    if (displayRestartPending && millis() - displayRestartAt > 1500) // let the response go out first
        ESP.restart();
    if (otaState != OtaState::Queued)
        return;
    otaState = OtaState::Sending;
    OtaSender *sender = controller->getClientController()->getOtaSender();
    File image = LittleFS.open(IMAGE_PATH, FILE_READ);
    if (sender == nullptr || !sender->isLinkUp() || !image) {
        failUpload(!image ? "Image file missing" : "Controller not connected");
        return;
    }
    pluginManager->trigger("ota:update:start", "component", String("controller"));
    const uint32_t size = image.size();
    const bool ok = sender->run(
        size, uploadMd5,
        [&image](uint32_t offset, uint8_t *buf, size_t len) -> size_t {
            if (image.position() != offset && !image.seek(offset))
                return 0;
            return image.read(buf, len);
        },
        [this](uint32_t sent, uint32_t total) {
            otaSent = sent;
            otaTotal = total;
        });
    image.close();
    pluginManager->trigger("ota:update:end");
    if (ok) {
        otaState = OtaState::Done;
        LittleFS.remove(IMAGE_PATH);
        ESP_LOGI(LOG_TAG, "Controller accepted the update and is restarting");
    } else {
        failUpload("Transfer or verification failed; see the display log");
    }
}

#endif // GM_GAGGIUINO_TOOLS
