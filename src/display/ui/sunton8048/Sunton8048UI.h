#pragma once

#include <atomic>
#include <display/core/PluginManager.h>
#include <display/core/ProfileManager.h>
#include <display/core/constants.h>
#include <display/drivers/Driver.h>
#include <display/models/profile.h>
#include <display/ui/sunton8048/ArcGauge.h>
#include <display/ui/sunton8048/Charts8048.h>
#include <display/ui/sunton8048/Theme8048.h>
#include <mutex>
#include <vector>

class Controller;

enum class Screen8048 {
    Standby,
    Brew,
    Status,
    Profiles,
    Steam,
    Water,
    Grind,
    Info,
    Welcome,
};

class Sunton8048UI {
  public:
    Sunton8048UI(Controller *controller, Driver *driver, PluginManager *pluginManager);

    void init();
    void loop();
    void loopProfiles();

    void changeScreen(Screen8048 screen);
    void onWelcomeContinue();
    Screen8048 getCurrentScreen() const { return currentScreen; }

    void setBrightness(int brightness) {
        if (panelDriver) {
            panelDriver->setBrightness(brightness);
        }
    }

    void setBrewConfirmVisible(bool visible) {
        brewConfirmVisible = visible;
        rerender = true;
    }
    bool isBrewConfirmVisible() const { return brewConfirmVisible; }

    void markDirty() { rerender = true; }
    void markProfileDirty() {
        profileDirty = true;
        rerender = true;
    }
    void markProfileClean() {
        profileDirty = false;
        rerender = true;
    }
    void applyTheme();

    bool isTaskHealthy() const {
        return is_task_healthy(eTaskGetState(taskHandle)) && is_task_healthy(eTaskGetState(profileTaskHandle));
    }

#ifdef GAGGIMATE_SIM
    void openDemoTempModal();
    void openDemoDeleteProfileModal();
    void setDemoOtaState(bool avail, const char *latest, bool updatingNow = false, uint8_t phase = 0, int progress = 0);
#endif

  private:
    enum class TempModalTarget { None, Brew, Steam, Water };
    enum class ActionModalKind { None, DeleteProfile, InstallOta };

    static constexpr int RERENDER_INTERVAL_IDLE = 1000;
    static constexpr int RERENDER_INTERVAL_ACTIVE = 100;

    void setupPanel();
    void buildAllScreens();
    void buildStandbyScreen();
    void buildWelcomeScreen();
    void buildWorkspaceShell();
    void buildBrewPage(lv_obj_t *parent);
    void buildStatusPage(lv_obj_t *parent);
    void buildProfilesPage(lv_obj_t *parent);
    void buildSteamPage(lv_obj_t *parent);
    void buildWaterPage(lv_obj_t *parent);
    void buildGrindPage(lv_obj_t *parent);
    void buildInfoPage(lv_obj_t *parent);
    void buildConfirmModal(lv_obj_t *parent);
    void buildActionModal(lv_obj_t *parent);
    void buildTempModal(lv_obj_t *parent);

    void applyThemeToWidgets();
    void handleScreenChange();
    static Screen8048 screenForMode(int mode);

    void updateTopbarAndRail();
    void updateStandbyScreen();
    void updateWelcomeScreen();
    void updateBrewPage();
    void updateStatusPage();
    void updateShotChart();
    void updateProfilesPage();
    void updateSteamPage();
    void updateWaterPage();
    void updateGrindPage();
    void updateInfoPage();
    void updateConfirmModal();
    void updateActionModal();
    void updateTempModal();
    void updateAccessQrCode(lv_obj_t *qrcode, lv_obj_t *captionLabel);

    void rebuildProfileList();
    void refreshProfileDetail();
    bool isChartShot();
    bool canDeleteProfile(const String &id) const;
    void reloadProfiles() { profileLoaded = 0; }
    void onWakeup();
    void onSelectNav(Screen8048 target);
    void onSetThemeMode(int mode);
    void onSetOtaChannel(const char *channel);
    void onOtaCheckClicked();
    void onOtaUpdateClicked();
    void onOtaUpdateConfirmed();
    void onTareAll();
    void onProfileLoadClicked();
    void onProfileDeleteClicked();
    void onProfileDeleteConfirmed();
    void onActionModalConfirmed();
    void closeActionModal();
    float getTempForTarget(TempModalTarget target) const;
    void setTempForTarget(TempModalTarget target, int temp);
    void openTempModal(TempModalTarget target);
    void setTempModalValue(int temp);
    void applyTempModal();
    void closeTempModal();
    void adjustTempBy(TempModalTarget target, int delta);
    void adjustBrewTargetBy(int steps);

    // Shared dependencies
    Driver *panelDriver = nullptr;
    Controller *controller = nullptr;
    PluginManager *pluginManager = nullptr;
    ProfileManager *profileManager = nullptr;

    // State
    ui8048::Palette pal = ui8048::PALETTE_DARK;
    int currentThemeMode = -1;
    Screen8048 currentScreen = Screen8048::Standby;
    Screen8048 targetScreen = Screen8048::Standby;
    bool initialized = false;
    bool welcomeActive = false;
    bool apActive = false;
    bool wifiConnected = false;
    bool waitingForController = false;
    bool updateAvailable = false;
    bool otaUpdating = false;
    bool otaChecking = false;
    bool otaCheckedOnce = false;
    bool otaDisplayAvailable = false;
    bool otaControllerAvailable = false;
    bool otaLastFailed = false;
    uint8_t otaPhase = 0;
    int otaProgress = 0;
    String otaLatestVersion;
    bool pressureAvailable = true;
    bool dualBoiler = false;
    bool grindAvailable = false;
    bool profileDirty = false;
    bool brewConfirmVisible = false;
    bool touchFlushHeld = false;
    bool rerender = true;

    int mode = MODE_STANDBY;
    float currentTemp = 0.0f;
    float targetTemp = 93.0f;
    float currentSteamTemp = 0.0f;
    float targetSteamTemp = 145.0f;
    float pressure = 0.0f;
    double activeWeight = 0.0;
    unsigned long lastRender = 0;
    unsigned long standbyEnterTime = 0;

    // Shot chart tracking
    unsigned long lastShotSample = 0;
    unsigned long shotChartStarted = 0;
    bool plotWeight = false;
    void toggleWeightPlot();
    ui8048::PillButton weightPlotBtn;
    std::atomic<float> scaleFlow{0.0f};
    std::atomic<unsigned long> scaleFlowAt{0};
    unsigned long weightSampleAt = 0;
    float previousWeight = 0.0f;
    float filteredFlow = 0.0f;
    size_t shotPhaseIndex = 0;

    // Favorited profiles cache (profileTask -> UI task)
    std::atomic<int> profileLoaded{0};
    std::mutex profilesMutex;
    std::vector<String> favoritedProfileIds;
    std::vector<Profile> favoritedProfiles;
    int profilesGeneration = 0;
    int renderedProfilesGen = -1;
    int previewProfileIdx = 0;
    String brewChartProfileId;
    int brewChartProfileGen = -1;
    float brewChartDuration = -1.0f;
    float lastBrewVolumetricTarget = 36.0f;
    String qrLastInfoContent;
    String qrLastWelcomeContent;
    bool lastBrewScaleVisible = true;
    bool lastBrewLegendVisible = true;
    String shotPhaseName; // current shot phase for the topbar; empty off the shot page

    // Modal state
    ActionModalKind actionModalKind = ActionModalKind::None;
    String pendingDeleteProfileId;
    String pendingDeleteProfileLabel;
    bool pendingDeleteIsActive = false;

    TempModalTarget tempModalTarget = TempModalTarget::None;
    int tempModalValue = 93;
    int tempModalMin = 0;
    int tempModalMax = 110;

    // ---------- LVGL Widget Handles ----------
    lv_obj_t *standbyScreen = nullptr;
    lv_obj_t *welcomeScreen = nullptr;
    lv_obj_t *workspaceScreen = nullptr;

    // Track all 1px dividers for instant Dark/Light re-theming
    std::vector<lv_obj_t *> dividers;

    // Standby widgets
    lv_obj_t *standbyBrand = nullptr;
    lv_obj_t *standbyLinkIcon = nullptr;
    lv_obj_t *standbyWifiIcon = nullptr;
    lv_obj_t *standbyUpdateIcon = nullptr;
    lv_obj_t *standbyClock = nullptr;
    lv_obj_t *standbySub = nullptr;
    lv_obj_t *standbyError = nullptr;
    lv_obj_t *standbyOtaBar = nullptr;
    lv_obj_t *standbyOtaDetail = nullptr;
    lv_obj_t *standbyHint = nullptr;

    // Welcome widgets
    lv_obj_t *welcomeBrand = nullptr;
    lv_obj_t *welcomeTitle = nullptr;
    lv_obj_t *welcomeDesc = nullptr;
    lv_obj_t *welcomeNetKey = nullptr;
    lv_obj_t *welcomeNetVal = nullptr;
    lv_obj_t *welcomeUrlKey = nullptr;
    lv_obj_t *welcomeUrlVal = nullptr;
    ui8048::PillButton welcomeContinueBtn;
    lv_obj_t *welcomeQrBox = nullptr;
    lv_obj_t *welcomeQr = nullptr;
    lv_obj_t *welcomeQrCaption = nullptr;

    // Shell: Left Navigation Rail (68px) + Topbar (42px)
    struct NavItem {
        Screen8048 screen;
        lv_obj_t *btn = nullptr;
        lv_obj_t *icon = nullptr;
        lv_obj_t *label = nullptr;
    };
    NavItem navItems[7];
    lv_obj_t *topbarBrand = nullptr;
    lv_obj_t *topbarProfileLabel = nullptr;
    lv_obj_t *topbarPhaseDot = nullptr;
    lv_obj_t *topbarPhaseLabel = nullptr;
    lv_obj_t *topbarWarnPill = nullptr;
    lv_obj_t *topbarWarnIcon = nullptr;
    lv_obj_t *topbarWarnText = nullptr;
    lv_obj_t *topbarTelemetry = nullptr;
    lv_obj_t *topbarThemeBtn = nullptr;
    lv_obj_t *topbarThemeIcon = nullptr;
    lv_obj_t *topbarLinkIcon = nullptr;
    lv_obj_t *topbarWifiIcon = nullptr;
    lv_obj_t *topbarUpdateBtn = nullptr;
    lv_obj_t *topbarUpdateIcon = nullptr;
    lv_obj_t *topbarClock = nullptr;

    // Content pages inside workspace
    lv_obj_t *brewPage = nullptr;
    lv_obj_t *statusPage = nullptr;
    lv_obj_t *profilesPage = nullptr;
    lv_obj_t *steamPage = nullptr;
    lv_obj_t *waterPage = nullptr;
    lv_obj_t *grindPage = nullptr;
    lv_obj_t *infoPage = nullptr;

    // Brew page widgets
    ui8048::ArcGauge brewBoilerGauge;
    ui8048::ArcGauge brewPressureGauge;
    bool brewPressureAlert = false;
    lv_obj_t *brewProfileHeader = nullptr;
    lv_obj_t *brewProfileName = nullptr;
    ui8048::PillButton brewProfilesBtn;
    lv_obj_t *brewInVal = nullptr;
    lv_obj_t *brewInKey = nullptr;
    lv_obj_t *brewArrow = nullptr;
    lv_obj_t *brewOutVal = nullptr;
    lv_obj_t *brewOutKey = nullptr;
    lv_obj_t *brewRatioVal = nullptr;
    lv_obj_t *brewLegendRow = nullptr;
    lv_obj_t *brewLegendPressLine = nullptr;
    lv_obj_t *brewLegendPressText = nullptr;
    lv_obj_t *brewLegendFlowLine = nullptr;
    lv_obj_t *brewLegendFlowText = nullptr;
    ui8048::ProfileChart8048 brewProfileChart;
    lv_obj_t *brewScaleDivider = nullptr;
    lv_obj_t *brewScaleRow = nullptr;
    lv_obj_t *brewScaleKey = nullptr;
    lv_obj_t *brewScaleVal = nullptr;
    lv_obj_t *brewScaleMode = nullptr;
    ui8048::PillButton brewSetDoseBtn;
    ui8048::PillButton brewTareBtn;
    lv_obj_t *brewTempTitle = nullptr;
    lv_obj_t *brewModeWeightTab = nullptr;
    lv_obj_t *brewModeTimeTab = nullptr;
    lv_obj_t *brewDirtyRow = nullptr;
    ui8048::PillButton brewSaveBtn;
    ui8048::PillButton brewSaveNewBtn;
    ui8048::PillButton brewResetBtn;
    lv_obj_t *brewTempBox = nullptr;
    lv_obj_t *brewTempDec = nullptr;
    lv_obj_t *brewTempInc = nullptr;
    lv_obj_t *brewTempBtn = nullptr;
    lv_obj_t *brewTempVal = nullptr;
    lv_obj_t *brewTargetBox = nullptr;
    lv_obj_t *brewTargetDec = nullptr;
    lv_obj_t *brewTargetInc = nullptr;
    lv_obj_t *brewTargetVal = nullptr;
    ui8048::PillButton brewFlushBtn;
    ui8048::PillButton brewStartBtn;

    // Status page widgets (Chart view + Progress view)
    lv_obj_t *statusChartContainer = nullptr;
    lv_obj_t *statusTimeKey = nullptr;
    lv_obj_t *statusTimerLabel = nullptr;
    lv_obj_t *statusWeightKey = nullptr;
    lv_obj_t *statusYieldLabel = nullptr;
    lv_obj_t *statusYieldTargetLabel = nullptr;
    lv_obj_t *statusProgressTrack = nullptr;
    lv_obj_t *statusProgressFill = nullptr;
    lv_obj_t *statusStatPressKey = nullptr;
    lv_obj_t *statusStatPressVal = nullptr;
    lv_obj_t *statusStatPressUnit = nullptr;
    lv_obj_t *statusStatPressBar = nullptr;
    lv_obj_t *statusStatFlowKey = nullptr;
    lv_obj_t *statusStatFlowVal = nullptr;
    lv_obj_t *statusStatFlowUnit = nullptr;
    lv_obj_t *statusStatFlowBar = nullptr;
    ui8048::ShotChart8048 statusShotChart;
    // Legend under the shot chart: pressure, boiler, target temp, water flow, cup flow, weight, target pressure
    static constexpr int STATUS_LEGEND_COUNT = 7;
    lv_obj_t *statusLegendItems[STATUS_LEGEND_COUNT] = {};
    lv_obj_t *statusLegendTexts[STATUS_LEGEND_COUNT] = {};
    std::vector<lv_obj_t *> statusLegendMarks[STATUS_LEGEND_COUNT];
    ui8048::PillButton statusActionBtn;

    lv_obj_t *statusProgContainer = nullptr;
    lv_obj_t *statusProgPhase = nullptr;
    lv_obj_t *statusProgProfile = nullptr;
    lv_obj_t *statusProgBar = nullptr;
    lv_obj_t *statusProgTimeKey = nullptr;
    lv_obj_t *statusProgTimeVal = nullptr;
    lv_obj_t *statusProgYieldKey = nullptr;
    lv_obj_t *statusProgYieldVal = nullptr;
    lv_obj_t *statusProgPressKey = nullptr;
    lv_obj_t *statusProgPressVal = nullptr;
    lv_obj_t *statusProgFlowVal = nullptr;
    ui8048::PillButton statusProgActionBtn;

    // Profiles page widgets
    lv_obj_t *profilesList = nullptr;
    std::vector<lv_obj_t *> profileRows;
    lv_obj_t *profileDetailName = nullptr;
    lv_obj_t *profileDetailMeta = nullptr;
    ui8048::ProfileChart8048 profileDetailChart;
    ui8048::PillButton profileDeleteBtn;
    ui8048::PillButton profileLoadBtn;

    // Steam page widgets
    ui8048::ArcGauge steamGauge;
    lv_obj_t *steamStatusLabel = nullptr;
    lv_obj_t *steamTargetKey = nullptr;
    lv_obj_t *steamTargetBtn = nullptr;
    lv_obj_t *steamTargetVal = nullptr;
    lv_obj_t *steamDecBtn = nullptr;
    lv_obj_t *steamIncBtn = nullptr;
    ui8048::PillButton steamToggleBtn;

    // Water page widgets
    ui8048::ArcGauge waterGauge;
    lv_obj_t *waterStatusLabel = nullptr;
    lv_obj_t *waterTargetKey = nullptr;
    lv_obj_t *waterTargetBtn = nullptr;
    lv_obj_t *waterTargetVal = nullptr;
    lv_obj_t *waterDecBtn = nullptr;
    lv_obj_t *waterIncBtn = nullptr;
    ui8048::PillButton waterActionBtn;

    // Grind page widgets
    lv_obj_t *grindTitle = nullptr;
    lv_obj_t *grindModeWeightTab = nullptr;
    lv_obj_t *grindModeTimeTab = nullptr;
    lv_obj_t *grindHeroVal = nullptr;
    lv_obj_t *grindScaleVal = nullptr;
    lv_obj_t *grindAdjustKey = nullptr;
    lv_obj_t *grindDecBtn = nullptr;
    lv_obj_t *grindIncBtn = nullptr;
    ui8048::PillButton grindActionBtn;
    ui8048::PillButton grindTareBtn;

    // Info page widgets
    lv_obj_t *infoWifiKey = nullptr;
    lv_obj_t *infoWifiVal = nullptr;
    lv_obj_t *infoUrlKey = nullptr;
    lv_obj_t *infoUrlVal = nullptr;
    lv_obj_t *infoDisplayKey = nullptr;
    lv_obj_t *infoDisplayVal = nullptr;
    lv_obj_t *infoControllerKey = nullptr;
    lv_obj_t *infoControllerVal = nullptr;
    lv_obj_t *infoThemeKey = nullptr;
    lv_obj_t *infoThemeDarkTab = nullptr;
    lv_obj_t *infoThemeLightTab = nullptr;
    lv_obj_t *infoChannelKey = nullptr;
    lv_obj_t *infoChannelReleaseTab = nullptr;
    lv_obj_t *infoChannelNightlyTab = nullptr;
    lv_obj_t *infoUpdateKey = nullptr;
    lv_obj_t *infoUpdateVal = nullptr;
    ui8048::PillButton infoCheckUpdateBtn;
    ui8048::PillButton infoStartUpdateBtn;
    lv_obj_t *infoQrBox = nullptr;
    lv_obj_t *infoQr = nullptr;
    lv_obj_t *infoQrCaption = nullptr;

    // Brew confirm modal widgets
    lv_obj_t *confirmBackdrop = nullptr;
    lv_obj_t *confirmDialog = nullptr;
    lv_obj_t *confirmIcon = nullptr;
    lv_obj_t *confirmTitle = nullptr;
    lv_obj_t *confirmMessage = nullptr;
    ui8048::PillButton confirmCancelBtn;
    ui8048::PillButton confirmProceedBtn;

    // Reusable action confirm modal widgets (Delete Profile / Install OTA)
    lv_obj_t *actionBackdrop = nullptr;
    lv_obj_t *actionDialog = nullptr;
    lv_obj_t *actionIcon = nullptr;
    lv_obj_t *actionTitle = nullptr;
    lv_obj_t *actionMessage = nullptr;
    ui8048::PillButton actionCancelBtn;
    ui8048::PillButton actionConfirmBtn;

    // Quick temperature adjustment modal widgets
    lv_obj_t *tempBackdrop = nullptr;
    lv_obj_t *tempDialog = nullptr;
    lv_obj_t *tempTitle = nullptr;
    lv_obj_t *tempCurrentLbl = nullptr;
    lv_obj_t *tempValueLbl = nullptr;
    lv_obj_t *tempSlider = nullptr;
    lv_obj_t *tempMinLbl = nullptr;
    lv_obj_t *tempMaxLbl = nullptr;
    ui8048::PillButton tempDec10Btn;
    ui8048::PillButton tempDec1Btn;
    ui8048::PillButton tempInc1Btn;
    ui8048::PillButton tempInc10Btn;
    ui8048::PillButton tempCancelBtn;
    ui8048::PillButton tempApplyBtn;

    // FreeRTOS tasks
    xTaskHandle taskHandle = nullptr;
    xTaskHandle profileTaskHandle = nullptr;
    static void loopTask(void *arg);
    static void profileLoopTask(void *arg);
};
