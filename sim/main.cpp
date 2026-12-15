// Desktop simulator entry point. Runs the real display Controller on a single
// cooperative loop on the main thread (LVGL/SDL must stay on the main thread on
// macOS), driving the firmware's loop methods directly since the FreeRTOS tasks
// are no-ops in the simulator.
#include "ESPAsyncWebServer.h"
#include "SdlDriver.h"
#include <Arduino.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <display/core/Controller.h>
#include <display/plugins/ShotHistoryPlugin.h>
#include <vector>

// The generated UI event handlers reference this global (see main.h on device).
Controller controller;

int main(int argc, char **argv) {
    // Optional: `--screenshot <path> [delayMs]` renders for a bit, saves a BMP, exits.
    const char *shotPath = nullptr;
    unsigned long shotDelayMs = 4000;
    // `--touch x,y,at,hold` (repeatable): press panel pixel x,y at `at` ms after start for `hold` ms. Headless tests.
    struct Touch {
        int x, y;
        unsigned long at, hold;
    };
    std::vector<Touch> touches;
    bool apMode = false; // `--ap`: no Wi-Fi credentials, so setupWifi() falls back to the access point
#ifdef GM_UI_LANDSCAPE_8048
    const char *initScreen = nullptr;
    const char *initModal = nullptr;
    int initTheme = -1;
    bool demoScale = false;
    bool demoStartBrew = false;
    bool demoOtaAvail = false;
    bool demoOtaProg = false;
#endif
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ap") == 0)
            apMode = true;
        if (strcmp(argv[i], "--touch") == 0 && i + 1 < argc) {
            Touch t{};
            if (sscanf(argv[++i], "%d,%d,%lu,%lu", &t.x, &t.y, &t.at, &t.hold) == 4)
                touches.push_back(t);
        }
        if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            shotPath = argv[++i];
            if (i + 1 < argc)
                shotDelayMs = strtoul(argv[i + 1], nullptr, 10);
        }
#ifdef GM_UI_LANDSCAPE_8048
        if (strcmp(argv[i], "--screen") == 0 && i + 1 < argc)
            initScreen = argv[++i];
        if (strcmp(argv[i], "--modal") == 0 && i + 1 < argc)
            initModal = argv[++i];
        if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc)
            initTheme = atoi(argv[++i]);
        if (strcmp(argv[i], "--scale") == 0)
            demoScale = true;
        if (strcmp(argv[i], "--brew") == 0)
            demoStartBrew = true;
        if (strcmp(argv[i], "--ota-avail") == 0)
            demoOtaAvail = true;
        if (strcmp(argv[i], "--ota-prog") == 0)
            demoOtaProg = true;
#endif
    }

    controller.setup(); // builds the UI, installs the SDL driver, marks screen ready

    // The sim has a real network (the WebUI is reachable), so present as Wi-Fi
    // connected: seeding credentials sends setupWifi() down the STA path, and the
    // WiFi shim's begin() reports WL_CONNECTED. This makes the standby screen show
    // the clock and Wi-Fi icon (and avoids captive-portal AP mode). Seed only once.
    Settings &settings = controller.getSettings();
    if (apMode) {
        settings.setWifiSsid(""); // also drops credentials saved by an earlier run; the next normal run re-seeds
        settings.setWifiPassword("");
    } else {
        if (settings.getWifiSsid().isEmpty())
            settings.setWifiSsid("GaggiMate-Sim");
        if (settings.getWifiPassword().isEmpty())
            settings.setWifiPassword("simulator");
    }

    SdlDriver *drv = SdlDriver::getInstance();
    DisplayUI *ui = controller.getUI();
    const unsigned long start = millis();
    bool shotTaken = false;
#ifdef GM_UI_LANDSCAPE_8048
    bool screenApplied = false;
    bool brewTriggered = false;
    if (initTheme >= 0)
        settings.setThemeMode(initTheme);
    if (initScreen != nullptr)
        settings.setSetupDone(true);
    if (demoScale)
        g_simScaleTarget = 18.0f;
#endif

    while (!drv->shouldQuit()) {
        controller.loop();      // connection lifecycle, comms pump, plugins
        controller.loopLogic(); // process + control logic (normally a FreeRTOS task)

        // Shot history sampling normally runs in its own FreeRTOS task (a no-op in
        // the sim), so drive record() here at its native cadence.
        {
            static unsigned long lastShotSample = 0;
            if (millis() - lastShotSample >= SHOT_LOG_SAMPLE_INTERVAL_MS) {
                lastShotSample = millis();
                ShotHistory.record();
            }
        }

        for (const Touch &t : touches) {
            const unsigned long now = millis() - start;
            if (now >= t.at && now < t.at + t.hold + 200) // the extra 200 ms lets LVGL read the release
                drv->setPointer(t.x, t.y, now < t.at + t.hold);
        }

        if (ui) {
            ui->loop();
            ui->loopProfiles();
        }
#ifdef GM_UI_LANDSCAPE_8048
        if (ui && !screenApplied && millis() - start >= 800) {
            screenApplied = true;
            if (initScreen != nullptr) {
                if (strcmp(initScreen, "welcome") != 0)
                    ui->onWelcomeContinue();
                if (strcmp(initScreen, "brew") == 0) {
                    controller.setMode(MODE_BREW);
                    ui->changeScreen(Screen8048::Brew);
                } else if (strcmp(initScreen, "status") == 0) {
                    controller.setMode(MODE_BREW);
                    ui->changeScreen(Screen8048::Status);
                } else if (strcmp(initScreen, "profiles") == 0) {
                    ui->changeScreen(Screen8048::Profiles);
                } else if (strcmp(initScreen, "steam") == 0) {
                    controller.setMode(MODE_STEAM);
                    ui->changeScreen(Screen8048::Steam);
                } else if (strcmp(initScreen, "water") == 0) {
                    controller.setMode(MODE_WATER);
                    ui->changeScreen(Screen8048::Water);
                } else if (strcmp(initScreen, "grind") == 0) {
                    settings.setSmartGrindActive(true);
                    controller.setMode(MODE_GRIND);
                    ui->changeScreen(Screen8048::Grind);
                } else if (strcmp(initScreen, "info") == 0) {
                    ui->changeScreen(Screen8048::Info);
                } else if (strcmp(initScreen, "standby") == 0) {
                    controller.setMode(MODE_STANDBY);
                    ui->changeScreen(Screen8048::Standby);
                } else if (strcmp(initScreen, "welcome") == 0) {
                    ui->changeScreen(Screen8048::Welcome);
                }
            }
        }
        if (ui && demoStartBrew && !brewTriggered && millis() - start >= 1200) {
            brewTriggered = true;
            controller.setMode(MODE_BREW);
            controller.activate(true);
        }
        static bool modalApplied = false;
        if (ui && !modalApplied && millis() - start >= 1200) {
            modalApplied = true;
            if (demoOtaAvail)
                ui->setDemoOtaState(true, "1.10.2-gaggiuino.1", false, 0, 0);
            if (demoOtaProg)
                ui->setDemoOtaState(true, "1.10.2-gaggiuino.1", true, 1, 64);
            if (initModal != nullptr) {
                if (strcmp(initModal, "temp") == 0)
                    ui->openDemoTempModal();
                else if (strcmp(initModal, "delete") == 0)
                    ui->openDemoDeleteProfileModal();
            }
        }
#endif
        gm_web_pump(); // service the embedded WebUI HTTP/WS server

        // Delete-all runs on its own task on the device (a no-op in the sim), so run it here
        if (ShotHistory.isDeleteAllInProgress()) {
            ShotHistory.runDeleteAll();
        }

        // Settings persistence normally runs in a deferred save task (a no-op in the
        // sim), so flush dirty settings to NVS periodically. save(true) is a cheap
        // no-op when nothing changed.
        {
            static unsigned long lastSave = 0;
            if (millis() - lastSave >= 2000) {
                lastSave = millis();
                controller.getSettings().save(true);
            }
        }

        // Simulated Bluetooth scale: feed the weight chosen with keys 0/3/4/5/6 into the controller like a
        // real scale would, settling over a few readings.
        {
            static unsigned long lastScale = 0;
            static float scaleWeight = 0.0f;
            if (g_simScaleTarget >= 0.0f && millis() - lastScale >= 100) {
                lastScale = millis();
                const float net = g_simScaleTarget - g_simScaleOffset; // what the scale displays after its last tare
                scaleWeight += (net - scaleWeight) * 0.35f;
                if (fabsf(net - scaleWeight) < 0.05f)
                    scaleWeight = net;
                controller.onVolumetricMeasurement(scaleWeight, VolumetricMeasurementSource::BLUETOOTH);
            }
        }

        drv->pumpAndRender();

        if (shotPath && !shotTaken && millis() - start >= shotDelayMs) {
            drv->screenshot(shotPath);
            shotTaken = true;
            break;
        }
        delay(5);
    }
    return 0;
}
