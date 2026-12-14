#include "Sunton8048UI.h"

#include <WiFi.h>
#include <Preferences.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <display/core/Controller.h>
#include <display/core/process/BrewProcess.h>
#include <display/core/process/Process.h>
#include <display/plugins/BLEScalePlugin.h>
#include <display/plugins/SmartDosePlugin.h>
#include <version.h>

#include "esp_sntp.h"

namespace {
constexpr uint32_t STARTUP_FADE_MS = 600;

bool pointerPressed() {
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER && indev->proc.state == LV_INDEV_STATE_PRESSED)
            return true;
    }
    return false;
}

void formatDurationMs(unsigned long ms, char *buf, size_t len) {
    const unsigned long totalSec = ms / 1000UL;
    snprintf(buf, len, "%lu:%02lu", totalSec / 60UL, totalSec % 60UL);
}
} // namespace

Sunton8048UI::Sunton8048UI(Controller *controller, Driver *driver, PluginManager *pluginManager)
    : panelDriver(driver), controller(controller), pluginManager(pluginManager) {
    setupPanel();
    xTaskCreatePinnedToCore(loopTask, "UI8048::loop", configMINIMAL_STACK_SIZE * 6, this, 1, &taskHandle, 1);
}

void Sunton8048UI::toggleWeightPlot() {
    plotWeight = !plotWeight;
    weightPlotBtn.variant = plotWeight ? ui8048::PillVariant::Accent : ui8048::PillVariant::Outline;
    ui8048::applyPillStyle(weightPlotBtn, pal);
    ui8048::setTextIfChanged(weightPlotBtn.label, plotWeight ? "Plot g: On" : "Plot g: Off");
    Preferences prefs;
    if (prefs.begin("ui8048", false)) {
        prefs.putBool("plotWeight", plotWeight);
        prefs.end();
    }
}

void Sunton8048UI::setupPanel() {
    Preferences prefs;
    if (prefs.begin("ui8048", true)) {
        plotWeight = prefs.getBool("plotWeight", false);
        prefs.end();
    }
    pal = ui8048::paletteForTheme(controller->getSettings().getThemeMode());
    currentThemeMode = controller->getSettings().getThemeMode();

    buildAllScreens();

    welcomeActive = !controller->getSettings().isSetupDone();
    currentScreen = targetScreen = welcomeActive ? Screen8048::Welcome : Screen8048::Standby;
    lv_obj_t *startScr = welcomeActive ? welcomeScreen : standbyScreen;

    lv_obj_t *black = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(black, lv_color_hex(pal.bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(black, LV_OPA_COVER, LV_PART_MAIN);
    lv_scr_load(black);
    lv_scr_load_anim(startScr, LV_SCR_LOAD_ANIM_FADE_ON, STARTUP_FADE_MS, 0, true);
    lv_task_handler();

    delay(80);
    setBrightness(controller->getSettings().getMainBrightness());
}

void Sunton8048UI::init() {
    profileManager = controller->getProfileManager();
    auto triggerRender = [this](Event const &) { rerender = true; };

    pluginManager->on("boiler:currentTemperature:change", [this](Event const &event) {
        const float t = event.getFloat("value");
        if (fabsf(t - currentTemp) >= 0.1f) {
            currentTemp = t;
            rerender = true;
        }
    });
    pluginManager->on("boiler:pressure:change", [this](Event const &event) {
        const float p = event.getFloat("value");
        if (fabsf(p - pressure) >= 0.05f) {
            pressure = p;
            rerender = true;
        }
    });
    pluginManager->on("boiler:targetTemperature:change", [this](Event const &event) {
        const float t = event.getFloat("value");
        if (fabsf(t - targetTemp) >= 0.1f) {
            targetTemp = t;
            rerender = true;
        }
    });
    pluginManager->on("boiler:targetSteamTemperature:change", [this](Event const &event) {
        const float t = event.getFloat("value");
        if (fabsf(t - targetSteamTemp) >= 0.1f) {
            targetSteamTemp = t;
            rerender = true;
        }
    });
    pluginManager->on("controller:targetVolume:change", triggerRender);
    pluginManager->on("controller:targetDuration:change", triggerRender);
    pluginManager->on("controller:grindDuration:change", triggerRender);
    pluginManager->on("controller:grindVolume:change", triggerRender);
    pluginManager->on("controller:grind:end", triggerRender);
    pluginManager->on("controller:grind:start", triggerRender);
    pluginManager->on("controller:process:end", triggerRender);
    pluginManager->on("controller:process:start", triggerRender);
    pluginManager->on("boiler:steamHeater:activate", triggerRender);
    pluginManager->on("boiler:steamHeater:deactivate", triggerRender);
    pluginManager->on("controller:mode:change", [this](Event const &event) {
        mode = event.getInt("value");
        if (mode >= MODE_STANDBY && mode <= MODE_GRIND)
            changeScreen(screenForMode(mode));
    });
    pluginManager->on("settings:changed", [this](Event const &) {
        if (welcomeActive && controller->getSettings().isSetupDone())
            onWelcomeContinue();
        rerender = true;
    });
    pluginManager->on("controller:brew:start", [this](Event const &) {
        setBrewConfirmVisible(false);
        changeScreen(Screen8048::Status);
    });
    pluginManager->on("controller:brew:clear", [this](Event const &) {
        if (currentScreen == Screen8048::Status)
            changeScreen(Screen8048::Brew);
    });
    pluginManager->on("controller:brew:confirm", [this](Event const &) {
        if (currentScreen != Screen8048::Brew)
            changeScreen(Screen8048::Brew);
        setBrewConfirmVisible(true);
    });
    pluginManager->on("controller:brew:confirm:cancel", [this](Event const &) { setBrewConfirmVisible(false); });
    pluginManager->on("controller:bluetooth:waiting", [this](Event const &) {
        waitingForController = true;
        rerender = true;
    });
    pluginManager->on("controller:bluetooth:connect", [this](Event const &) {
        waitingForController = false;
        if (currentScreen == Screen8048::Standby && !controller->getSystemInfo().protocolMismatch && !initialized) {
            if (controller->getSettings().getStartupMode() == MODE_BREW) {
                changeScreen(Screen8048::Brew);
            } else {
                standbyEnterTime = ::millis();
            }
        }
        initialized = true;
        pressureAvailable = controller->getSystemInfo().capabilities.pressure;
        rerender = true;
    });
    pluginManager->on("controller:bluetooth:disconnect", [this](Event const &) {
        waitingForController = true;
        rerender = true;
    });
    pluginManager->on("controller:wifi:connect", [this](Event const &event) {
        apActive = event.getInt("AP") != 0;
        rerender = true;
    });
    pluginManager->on("ota:update:start", [this](Event const &) {
        otaUpdating = true;
        otaChecking = false;
        otaLastFailed = false;
        otaPhase = 0;
        otaProgress = 0;
        actionModalKind = ActionModalKind::None;
        tempModalTarget = TempModalTarget::None;
        rerender = true;
        changeScreen(Screen8048::Standby);
    });
    pluginManager->on("ota:update:phase", [this](Event const &event) {
        otaPhase = static_cast<uint8_t>(event.getInt("phase"));
        if (otaPhase == 5) {
            otaLastFailed = true;
        }
        rerender = true;
    });
    pluginManager->on("ota:update:progress", [this](Event const &event) {
        otaProgress = event.getInt("progress");
        rerender = true;
    });
    pluginManager->on("ota:update:end", [this](Event const &) {
        otaUpdating = false;
        rerender = true;
        changeScreen(Screen8048::Standby);
    });
    pluginManager->on("ota:update:status", [this](Event const &event) {
        updateAvailable = event.getInt("value") != 0;
        rerender = true;
    });
    pluginManager->on("ota:update:info", [this](Event const &event) {
        otaChecking = false;
        otaCheckedOnce = true;
        otaLatestVersion = event.getString("latest");
        otaDisplayAvailable = event.getInt("display") != 0;
        otaControllerAvailable = event.getInt("controller") != 0;
        updateAvailable = otaDisplayAvailable || otaControllerAvailable;
        rerender = true;
    });
    pluginManager->on("controller:error", [this](Event const &) {
        rerender = true;
        changeScreen(Screen8048::Standby);
    });
    pluginManager->on("controller:protocol:mismatch", [this](Event const &) {
        rerender = true;
        changeScreen(Screen8048::Standby);
    });
    pluginManager->on("controller:autotune:start", [this](Event const &) { changeScreen(Screen8048::Standby); });
    pluginManager->on("controller:autotune:result", [this](Event const &) { changeScreen(Screen8048::Standby); });

    pluginManager->on("profiles:profile:select", [this](Event const &) {
        reloadProfiles();
        rerender = true;
    });
    pluginManager->on("profiles:profile:favorite", [this](Event const &) { reloadProfiles(); });
    pluginManager->on("profiles:profile:unfavorite", [this](Event const &) { reloadProfiles(); });
    pluginManager->on("profiles:profile:save", [this](Event const &) { reloadProfiles(); });
    pluginManager->on("controller:volumetric-measurement:active:change", [this](Event const &event) {
        const double w = event.getFloat("value");
        if (round(w * 10.0) != round(activeWeight * 10.0)) {
            activeWeight = w;
            rerender = true;
        }
    });

    pluginManager->on("controller:volumetric-measurement:scale-flow:change", [this](Event const &event) {
        scaleFlow = event.getFloat("value");
        scaleFlowAt = millis();
    });

    xTaskCreatePinnedToCore(profileLoopTask, "UI8048::prof", configMINIMAL_STACK_SIZE * 6, this, 1, &profileTaskHandle, 0);
}

Screen8048 Sunton8048UI::screenForMode(int m) {
    switch (m) {
    case MODE_BREW:
        return Screen8048::Brew;
    case MODE_STEAM:
        return Screen8048::Steam;
    case MODE_WATER:
        return Screen8048::Water;
    case MODE_GRIND:
        return Screen8048::Grind;
    default:
        return Screen8048::Standby;
    }
}

void Sunton8048UI::changeScreen(Screen8048 screen) {
    if (welcomeActive && screen != Screen8048::Welcome)
        return;
    targetScreen = screen;
    rerender = true;
}

void Sunton8048UI::onWelcomeContinue() {
    welcomeActive = false;
    changeScreen(screenForMode(controller->getMode()));
}

void Sunton8048UI::onWakeup() {
    if (controller->isUpdating() || otaUpdating || !controller->getClientController()->isConnected() ||
        controller->getSystemInfo().protocolMismatch || !controller->isReady()) {
        return;
    }
    changeScreen(Screen8048::Brew);
    controller->deactivate();
    controller->setMode(MODE_BREW);
}

void Sunton8048UI::onSelectNav(Screen8048 target) {
    if (target == Screen8048::Standby) {
        controller->activateStandby();
        changeScreen(Screen8048::Standby);
        return;
    }
    if (target == Screen8048::Brew) {
        controller->deactivate();
        controller->setMode(MODE_BREW);
        changeScreen(Screen8048::Brew);
    } else if (target == Screen8048::Profiles) {
        previewProfileIdx = 0;
        changeScreen(Screen8048::Profiles);
    } else if (target == Screen8048::Steam) {
        if (!controller->getSystemInfo().capabilities.dualBoiler)
            controller->setMode(MODE_STEAM);
        controller->deactivate();
        changeScreen(Screen8048::Steam);
    } else if (target == Screen8048::Water) {
        controller->setMode(MODE_WATER);
        controller->deactivate();
        changeScreen(Screen8048::Water);
    } else if (target == Screen8048::Grind) {
        controller->setMode(MODE_GRIND);
        controller->deactivate();
        changeScreen(Screen8048::Grind);
    } else if (target == Screen8048::Info) {
        changeScreen(Screen8048::Info);
    }
}

void Sunton8048UI::onSetThemeMode(int mode) {
    const int clamped = mode == 1 ? 1 : 0;
    controller->getSettings().setThemeMode(clamped);
    applyTheme();
    rerender = true;
}

void Sunton8048UI::onSetOtaChannel(const char *channel) {
    if (channel == nullptr || otaUpdating)
        return;
    const String normalized = strcmp(channel, "latest") == 0 ? String("latest") : String("nightly");
    if (controller->getSettings().getOTAChannel() == normalized)
        return;
    otaChecking = true;
    otaLastFailed = false;
    rerender = true;
    pluginManager->trigger("ota:update:check", "channel", normalized);
}

void Sunton8048UI::onOtaCheckClicked() {
    if (!wifiConnected || otaUpdating || otaChecking)
        return;
    otaChecking = true;
    otaLastFailed = false;
    rerender = true;
    pluginManager->trigger("ota:update:check");
}

void Sunton8048UI::onOtaUpdateClicked() {
    if (!wifiConnected || !updateAvailable || otaUpdating || controller->isActive())
        return;
    actionModalKind = ActionModalKind::InstallOta;
    rerender = true;
}

void Sunton8048UI::onOtaUpdateConfirmed() {
    closeActionModal();
    if (!wifiConnected || otaUpdating || controller->isActive())
        return;
    otaLastFailed = false;
    controller->onOTAUpdate();
    pluginManager->trigger("ota:update:request", "component", String(""));
    rerender = true;
}

void Sunton8048UI::onTareAll() {
    SmartDose.onTare(true);
    SmartDose.onTare(false);
    controller->getClientController()->tare();
    controller->getClientController()->tareHardwareScale();
#ifndef GAGGIMATE_SIM
    BLEScales.tare();
#endif
    rerender = true;
}

bool Sunton8048UI::canDeleteProfile(const String &id) const {
    if (id.isEmpty() || profileManager == nullptr || ProfileManager::isSystemProfile(id))
        return false;
    int nonSystemCount = 0;
    for (const auto &cand : favoritedProfileIds) {
        if (!ProfileManager::isSystemProfile(cand) && ++nonSystemCount > 1)
            return true;
    }
    nonSystemCount = 0;
    for (const auto &cand : profileManager->listProfiles()) {
        if (!ProfileManager::isSystemProfile(cand) && ++nonSystemCount > 1)
            return true;
    }
    return false;
}

void Sunton8048UI::onProfileLoadClicked() {
    String id;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        if (previewProfileIdx >= 0 && previewProfileIdx < static_cast<int>(favoritedProfileIds.size()))
            id = favoritedProfileIds[previewProfileIdx];
    }
    if (!id.isEmpty() && profileManager != nullptr) {
        profileManager->selectProfile(id);
        profileDirty = false;
    }
    controller->deactivate();
    controller->setMode(MODE_BREW);
    changeScreen(Screen8048::Brew);
}

void Sunton8048UI::onProfileDeleteClicked() {
    if (profileManager == nullptr)
        return;
    String id;
    String label;
    bool canDel = false;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        if (previewProfileIdx >= 0 && previewProfileIdx < static_cast<int>(favoritedProfileIds.size())) {
            id = favoritedProfileIds[previewProfileIdx];
            label = favoritedProfiles[previewProfileIdx].label;
            canDel = canDeleteProfile(id);
        }
    }
    if (!canDel)
        return;
    pendingDeleteProfileId = id;
    pendingDeleteProfileLabel = label;
    pendingDeleteIsActive = (id == profileManager->getSelectedProfile().id);
    actionModalKind = ActionModalKind::DeleteProfile;
    rerender = true;
}

void Sunton8048UI::onProfileDeleteConfirmed() {
    const String id = pendingDeleteProfileId;
    closeActionModal();
    if (id.isEmpty() || profileManager == nullptr || ProfileManager::isSystemProfile(id))
        return;

    if (id == profileManager->getSelectedProfile().id) {
        String fallbackId;
        {
            std::lock_guard<std::mutex> guard(profilesMutex);
            for (const auto &cand : favoritedProfileIds) {
                if (cand != id && !ProfileManager::isSystemProfile(cand)) {
                    fallbackId = cand;
                    break;
                }
            }
        }
        if (fallbackId.isEmpty()) {
            for (const auto &cand : profileManager->listProfiles()) {
                if (cand != id && !ProfileManager::isSystemProfile(cand)) {
                    fallbackId = cand;
                    break;
                }
            }
        }
        if (fallbackId.isEmpty())
            return;
        profileManager->selectProfile(fallbackId);
        profileDirty = false;
    }

    if (profileManager->deleteProfile(id)) {
        renderedProfilesGen = -1;
        reloadProfiles();
    }
    rerender = true;
}

void Sunton8048UI::onActionModalConfirmed() {
    if (actionModalKind == ActionModalKind::DeleteProfile) {
        onProfileDeleteConfirmed();
    } else if (actionModalKind == ActionModalKind::InstallOta) {
        onOtaUpdateConfirmed();
    }
}

void Sunton8048UI::closeActionModal() {
    actionModalKind = ActionModalKind::None;
    pendingDeleteProfileId = "";
    pendingDeleteProfileLabel = "";
    pendingDeleteIsActive = false;
    rerender = true;
}

float Sunton8048UI::getTempForTarget(TempModalTarget target) const {
    if (target == TempModalTarget::Steam) {
        return static_cast<float>(controller->getSettings().getTargetSteamTemp());
    }
    if (target == TempModalTarget::Water) {
        return static_cast<float>(controller->getSettings().getTargetWaterTemp());
    }
    if (profileManager != nullptr) {
        return profileManager->getSelectedProfile().temperature;
    }
    return controller->getTargetTemp();
}

void Sunton8048UI::setTempForTarget(TempModalTarget target, int temp) {
    if (target == TempModalTarget::None)
        return;
    const int clamped = LV_CLAMP(MIN_TEMP, temp, MAX_TEMP);
    if (target == TempModalTarget::Steam) {
        controller->getSettings().setTargetSteamTemp(clamped);
        pluginManager->trigger("boiler:targetSteamTemperature:change", "value", static_cast<float>(clamped));
        if (!dualBoiler && controller->getMode() == MODE_STEAM) {
            pluginManager->trigger("boiler:targetTemperature:change", "value", static_cast<float>(clamped));
        }
        controller->updateLastAction();
    } else if (target == TempModalTarget::Water) {
        controller->getSettings().setTargetWaterTemp(clamped);
        if (!dualBoiler && controller->getMode() == MODE_WATER) {
            pluginManager->trigger("boiler:targetTemperature:change", "value", static_cast<float>(clamped));
        }
        controller->updateLastAction();
    } else if (target == TempModalTarget::Brew) {
        if (profileManager != nullptr) {
            profileManager->getSelectedProfile().temperature = static_cast<float>(clamped);
        }
        if (controller->getMode() != MODE_BREW && controller->getMode() != MODE_GRIND) {
            controller->setMode(MODE_BREW);
        } else {
            controller->setTargetTemp(static_cast<float>(clamped));
        }
        markProfileDirty();
    }
    rerender = true;
}

void Sunton8048UI::openTempModal(TempModalTarget target) {
    tempModalTarget = target;
    if (target == TempModalTarget::Steam) {
        tempModalMin = 100;
        tempModalMax = MAX_TEMP;
    } else if (target == TempModalTarget::Water) {
        tempModalMin = MIN_TEMP;
        tempModalMax = 100;
    } else {
        tempModalMin = MIN_TEMP;
        tempModalMax = 110;
    }
    const float cur = getTempForTarget(target);
    tempModalValue = LV_CLAMP(tempModalMin, static_cast<int>(lroundf(cur)), tempModalMax);
    if (tempSlider) {
        lv_slider_set_range(tempSlider, tempModalMin, tempModalMax);
        lv_slider_set_value(tempSlider, tempModalValue, LV_ANIM_OFF);
    }
    rerender = true;
}

void Sunton8048UI::setTempModalValue(int temp) {
    tempModalValue = LV_CLAMP(tempModalMin, temp, tempModalMax);
    if (tempSlider && lv_slider_get_value(tempSlider) != tempModalValue) {
        lv_slider_set_value(tempSlider, tempModalValue, LV_ANIM_OFF);
    }
    char vbuf[16];
    snprintf(vbuf, sizeof(vbuf), "%d°C", tempModalValue);
    ui8048::setTextIfChanged(tempValueLbl, vbuf);
}

void Sunton8048UI::applyTempModal() {
    const TempModalTarget tgt = tempModalTarget;
    const int val = tempModalValue;
    tempModalTarget = TempModalTarget::None;
    setTempForTarget(tgt, val);
}

void Sunton8048UI::closeTempModal() {
    tempModalTarget = TempModalTarget::None;
    rerender = true;
}

void Sunton8048UI::adjustTempBy(TempModalTarget target, int delta) {
    if (delta == 0 || target == TempModalTarget::None)
        return;
    const int cur = static_cast<int>(lroundf(getTempForTarget(target)));
    setTempForTarget(target, cur + delta);
}

void Sunton8048UI::adjustBrewTargetBy(int steps) {
    if (steps == 0 || profileManager == nullptr)
        return;
    Profile &prof = profileManager->getSelectedProfile();
    if (prof.isVolumetric()) {
        const float curVol = prof.getTotalVolume();
        if (curVol <= 0.001f)
            return;
        const float nextVol = LV_CLAMP(1.0f, curVol + static_cast<float>(steps), static_cast<float>(BREW_MAX_VOLUMETRIC));
        const float delta = nextVol - curVol;
        if (fabsf(delta) < 0.05f)
            return;
        prof.adjustVolumetricTarget(delta);
        pluginManager->trigger("controller:targetVolume:change", "value", prof.getTotalVolume());
    } else {
        prof.adjustDuration(static_cast<float>(steps));
        pluginManager->trigger("controller:targetDuration:change", "value", prof.getTotalDuration());
    }
    markProfileDirty();
}

#ifdef GAGGIMATE_SIM
void Sunton8048UI::openDemoTempModal() { openTempModal(TempModalTarget::Brew); }

void Sunton8048UI::openDemoDeleteProfileModal() {
    pendingDeleteProfileId = "demo";
    pendingDeleteProfileLabel = "Light Roast Blooming";
    pendingDeleteIsActive = false;
    actionModalKind = ActionModalKind::DeleteProfile;
    rerender = true;
}

void Sunton8048UI::setDemoOtaState(bool avail, const char *latest, bool updatingNow, uint8_t phase, int progress) {
    updateAvailable = avail;
    otaDisplayAvailable = avail;
    otaControllerAvailable = false;
    otaCheckedOnce = true;
    otaChecking = false;
    otaLatestVersion = latest ? String(latest) : String("");
    otaUpdating = updatingNow;
    otaPhase = phase;
    otaProgress = progress;
    rerender = true;
}
#endif

void Sunton8048UI::applyTheme() {
    const int newMode = controller->getSettings().getThemeMode();
    if (newMode != currentThemeMode) {
        currentThemeMode = newMode;
        pal = ui8048::paletteForTheme(newMode);
        applyThemeToWidgets();
    }
}

void Sunton8048UI::handleScreenChange() {
    if (lv_disp_get_default()->scr_to_load != nullptr)
        return;
    if (currentScreen == targetScreen)
        return;

    if (currentScreen == Screen8048::Brew)
        brewConfirmVisible = false;
    actionModalKind = ActionModalKind::None;
    tempModalTarget = TempModalTarget::None;
    if (targetScreen == Screen8048::Standby) {
        standbyEnterTime = ::millis();
    } else if (currentScreen == Screen8048::Standby) {
        setBrightness(controller->getSettings().getMainBrightness());
    }

    currentScreen = targetScreen;

    if (currentScreen == Screen8048::Standby) {
        if (lv_scr_act() != standbyScreen)
            lv_scr_load(standbyScreen);
    } else if (currentScreen == Screen8048::Welcome) {
        if (lv_scr_act() != welcomeScreen)
            lv_scr_load(welcomeScreen);
    } else {
        if (lv_scr_act() != workspaceScreen)
            lv_scr_load(workspaceScreen);

        auto showOnly = [this](lv_obj_t *active) {
            lv_obj_t *pages[] = {brewPage, statusPage, profilesPage, steamPage, waterPage, grindPage, infoPage};
            for (lv_obj_t *p : pages) {
                if (!p)
                    continue;
                if (p == active)
                    lv_obj_clear_flag(p, LV_OBJ_FLAG_HIDDEN);
                else
                    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
            }
        };
        switch (currentScreen) {
        case Screen8048::Brew:
            showOnly(brewPage);
            break;
        case Screen8048::Status:
            showOnly(statusPage);
            break;
        case Screen8048::Profiles:
            showOnly(profilesPage);
            break;
        case Screen8048::Steam:
            showOnly(steamPage);
            break;
        case Screen8048::Water:
            showOnly(waterPage);
            break;
        case Screen8048::Grind:
            showOnly(grindPage);
            break;
        case Screen8048::Info:
            showOnly(infoPage);
            break;
        default:
            break;
        }
    }
    rerender = true;
}

void Sunton8048UI::loop() {
    const unsigned long now = ::millis();
    const unsigned long diff = now - lastRender;

    if (touchFlushHeld) {
        if (!controller->isActive()) {
            touchFlushHeld = false;
        } else if (!pointerPressed()) {
            touchFlushHeld = false;
            controller->onFlushRelease();
        }
    }

    if ((controller->isActive() && diff >= RERENDER_INTERVAL_ACTIVE) || diff >= RERENDER_INTERVAL_IDLE) {
        rerender = true;
    }

    if (rerender) {
        rerender = false;
        lastRender = now;

        applyTheme();
        if (controller->isErrorState())
            changeScreen(Screen8048::Standby);

        const auto &settings = controller->getSettings();
        mode = controller->getMode();
        currentTemp = controller->getCurrentTemp();
        targetTemp = controller->getTargetTemp();
        currentSteamTemp = controller->getCurrentSteamTemp();
        targetSteamTemp = controller->getTargetSteamTemp();
        pressure = controller->getCurrentPressure();
        pressureAvailable = controller->getSystemInfo().capabilities.pressure;
        dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
        wifiConnected = !apActive && WiFi.status() == WL_CONNECTED;
        grindAvailable = settings.isSmartGrindActive() || (!dualBoiler && settings.getAltRelayFunction() == ALT_RELAY_GRIND);

        handleScreenChange();
        updateShotChart();

        if (currentScreen == Screen8048::Standby) {
            updateStandbyScreen();
            if (standbyEnterTime > 0 && now - standbyEnterTime >= settings.getStandbyBrightnessTimeout()) {
                setBrightness(settings.getStandbyBrightness());
            }
        } else if (currentScreen == Screen8048::Welcome) {
            updateWelcomeScreen();
        } else {
            updateTopbarAndRail();
            switch (currentScreen) {
            case Screen8048::Brew:
                updateBrewPage();
                break;
            case Screen8048::Status:
                updateStatusPage();
                break;
            case Screen8048::Profiles:
                updateProfilesPage();
                break;
            case Screen8048::Steam:
                updateSteamPage();
                break;
            case Screen8048::Water:
                updateWaterPage();
                break;
            case Screen8048::Grind:
                updateGrindPage();
                break;
            case Screen8048::Info:
                updateInfoPage();
                break;
            default:
                break;
            }
            updateConfirmModal();
            updateActionModal();
            updateTempModal();
        }
    }

    lv_task_handler();
}

void Sunton8048UI::loopProfiles() {
    if (profileLoaded || profileManager == nullptr)
        return;

    const auto favoritedIds = profileManager->getFavoritedProfiles();
    std::vector<String> ids;
    ids.reserve(favoritedIds.size() + 1);
    ids.emplace_back(controller->getSettings().getSelectedProfile());
    for (const auto &id : favoritedIds) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end())
            ids.emplace_back(id);
    }

    std::vector<Profile> profiles;
    std::vector<String> validIds;
    profiles.reserve(ids.size());
    validIds.reserve(ids.size());
    for (const auto &id : ids) {
        Profile profile{};
        if (!profileManager->loadProfile(id, profile))
            continue;
        profiles.emplace_back(std::move(profile));
        validIds.emplace_back(id);
    }
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        favoritedProfileIds = std::move(validIds);
        favoritedProfiles = std::move(profiles);
        const int count = static_cast<int>(favoritedProfileIds.size());
        previewProfileIdx = count == 0 ? 0 : std::min(previewProfileIdx, count - 1);
        profilesGeneration++;
    }
    profileLoaded = 1;
    rerender = true;
}

bool Sunton8048UI::isChartShot() {
    if (!initialized || profileManager == nullptr)
        return false;
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    if (process == nullptr)
        process = controller->getLastProcess();
    if (process != nullptr && process->getType() == MODE_BREW)
        return !static_cast<BrewProcess *>(process)->profile.utility;
    return !profileManager->getSelectedProfile().utility;
}

void Sunton8048UI::updateShotChart() {
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    if (process == nullptr || process->getType() != MODE_BREW || !process->isActive()) {
        if (statusShotChart.isLive())
            statusShotChart.finishAndZoomOut();
        return;
    }
    auto *bp = static_cast<BrewProcess *>(process);
    if (bp->processStarted != shotChartStarted) {
        shotChartStarted = bp->processStarted;
        statusShotChart.setLive(true);
        statusShotChart.reset(12.0f);
        shotPhaseIndex = bp->phaseIndex;
        lastShotSample = 0;
        weightSampleAt = 0;
        scaleFlowAt = 0;
    }
    if (bp->phaseIndex != shotPhaseIndex) {
        shotPhaseIndex = bp->phaseIndex;
        statusShotChart.markPhase(bp->currentPhase.name.c_str());
    }
    const unsigned long now = ::millis();
    if (lastShotSample != 0 && now - lastShotSample < ui8048::SHOT_SAMPLE_INTERVAL_MS)
        return;
    const bool behind = lastShotSample == 0 || now - lastShotSample >= 2 * ui8048::SHOT_SAMPLE_INTERVAL_MS;
    lastShotSample = behind ? now : lastShotSample + ui8048::SHOT_SAMPLE_INTERVAL_MS;
    const auto source = controller->getEffectiveScaleSource();
    float weight = NAN;
    float outFlow = NAN;
    const float grams = static_cast<float>(bp->currentVolume);
    if (controller->isScaleSourceHealthy(source) && std::isfinite(grams)) {
        weight = std::max(0.0f, grams);
        const unsigned long dt = now - weightSampleAt;
        const float delta = weight - previousWeight;
        if (weightSampleAt && dt > 0 && dt < 1000 && fabsf(delta) <= 5.0f) {
            filteredFlow += 0.25f * (delta * 1000.0f / dt - filteredFlow);
            outFlow = std::max(0.0f, filteredFlow);
        } else {
            filteredFlow = 0.0f;
        }
        previousWeight = weight;
        weightSampleAt = now;
        const unsigned long reportedAt = scaleFlowAt.load();
        const float reported = scaleFlow.load();
        if (source == VolumetricMeasurementSource::BLUETOOTH && reportedAt && now - reportedAt < 1000 &&
            std::isfinite(reported))
            outFlow = std::max(0.0f, reported);
    } else {
        weightSampleAt = 0;
        scaleFlowAt = 0;
    }
    statusShotChart.pushSample(controller->getCurrentPressure(), controller->getTargetPressure(),
                               controller->getCurrentPumpFlow(), controller->getCurrentTemp(),
                               controller->getTargetTemp(), outFlow, plotWeight ? weight : NAN);
}

void Sunton8048UI::updateAccessQrCode(lv_obj_t *qrcode, lv_obj_t *captionLabel) {
    if (qrcode == nullptr)
        return;
    String content;
    String caption;
    if (apActive) {
        const String pw = controller->getSettings().getWifiApPassword();
        String escaped;
        escaped.reserve(pw.length() + 4);
        for (size_t i = 0; i < pw.length(); i++) {
            const char c = pw.charAt(i);
            if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"')
                escaped += '\\';
            escaped += c;
        }
        content = escaped.isEmpty() ? String("WIFI:S:GaggiMate;;;;") : String("WIFI:S:GaggiMate;T:WPA;P:") + escaped + ";;";
        caption = "GaggiMate";
    } else if (wifiConnected) {
        content = "http://" + WiFi.localIP().toString() + "/";
        caption = content;
    }
    if (content.isEmpty())
        return;

    String &last = (qrcode == infoQr) ? qrLastInfoContent : qrLastWelcomeContent;
    if (content != last) {
        last = content;
        lv_qrcode_update(qrcode, content.c_str(), content.length());
    }
    if (captionLabel)
        ui8048::setTextIfChanged(captionLabel, caption.c_str());
}

void Sunton8048UI::loopTask(void *arg) {
    auto *ui = static_cast<Sunton8048UI *>(arg);
    while (true) {
        ui->loop();
        vTaskDelay(25 / portTICK_PERIOD_MS);
    }
}

void Sunton8048UI::profileLoopTask(void *arg) {
    auto *ui = static_cast<Sunton8048UI *>(arg);
    while (true) {
        ui->loopProfiles();
        vTaskDelay(25 / portTICK_PERIOD_MS);
    }
}
