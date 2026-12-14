#ifndef GAGGIUINOTOOLS_H
#define GAGGIUINOTOOLS_H

// Gaggiuino (STM32 controller on the UART link) maintenance over Wi-Fi, so the controller never needs a USB cable:
//   GET  /api/controller-log?from=N  controller log lines forwarded over the link (development controller build),
//                                    interleaved with the screen's own log lines, which start with "[screen] ".
//                                    Returns the text from byte N on; X-Log-Next is the N for the next call.
//   POST /api/controller-ota         raw controller firmware.bin as the request body; streamed to the controller
//   GET  /api/controller-ota         {"state","sent","total","error"}
//   POST /api/display-ota            raw display firmware.bin as the request body; written to the other app slot,
//                                    then the display restarts into it
// Built only with GM_GAGGIUINO_TOOLS (env:display-sunton8048-gaggiuino).

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <FS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

class Controller;
class PluginManager;

class GaggiuinoTools {
  public:
    void setup(Controller *controller, PluginManager *pluginManager, AsyncWebServer &server);
    void loop(); // runs a queued controller update; blocks until it ends

  private:
    static constexpr size_t LOG_CAPACITY = 64 * 1024;
    static constexpr size_t LOG_MAX_RESPONSE = 16 * 1024;
    static constexpr size_t MAX_IMAGE = 1024 * 1024; // one U585 flash bank
    static constexpr const char *IMAGE_PATH = "/controller-ota.bin";

    Controller *controller = nullptr;
    PluginManager *pluginManager = nullptr;

    // Ring buffer of log text; `logTotal` counts every byte ever appended.
    char *logBuf = nullptr;
    uint64_t logTotal = 0;
    SemaphoreHandle_t logLock = nullptr;
    void appendLog(const char *line, size_t length);
    void handleLog(AsyncWebServerRequest *request);
    static void screenLogTask(void *arg);

    enum class OtaState { Idle, Receiving, Queued, Sending, Done, Failed };
    volatile OtaState otaState = OtaState::Idle;
    volatile uint32_t otaSent = 0, otaTotal = 0;
    String otaError;
    AsyncWebServerRequest *uploadRequest = nullptr;
    File uploadFile;
    uint8_t uploadMd5[16]{};
    void handleOtaBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total);
    void handleOta(AsyncWebServerRequest *request);
    void failUpload(const String &why);
    static const char *stateName(OtaState state);

    AsyncWebServerRequest *displayRequest = nullptr;
    String displayError;
    volatile bool displayRestartPending = false;
    unsigned long displayRestartAt = 0;
    void handleDisplayOtaBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total);
    void handleDisplayOta(AsyncWebServerRequest *request);
};

#endif // GAGGIUINOTOOLS_H
