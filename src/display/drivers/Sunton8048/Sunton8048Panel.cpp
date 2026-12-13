#include "Sunton8048Panel.h"

#include "SuntonScanout.h"
#include <Wire.h>
#include <esp_log.h>

static constexpr const char *LOG_TAG = "Sunton8048";

static constexpr uint8_t BL_PWM_CHANNEL = 0;
static constexpr uint32_t BL_PWM_FREQ = 20000;
static constexpr uint8_t BL_PWM_RESOLUTION = 8;
static constexpr uint8_t BRIGHTNESS_MAX = 16;

Sunton8048Panel::~Sunton8048Panel() {
    if (_started) {
        sunton_stop();
        _started = false;
    }
    delete _touchDrv;
    _touchDrv = nullptr;
}

bool Sunton8048Panel::begin() {
    if (_started)
        return true;

    // Keep the backlight dark until the first frame is pushed by LVGL.
    ledcSetup(BL_PWM_CHANNEL, BL_PWM_FREQ, BL_PWM_RESOLUTION);
    ledcAttachPin(sunton8048::PIN_BACKLIGHT, BL_PWM_CHANNEL);
    ledcWrite(BL_PWM_CHANNEL, 0);

    if (!initPanel())
        return false;

    // A missing touch controller should not leave the screen black; the UI and
    // the web interface are still usable, so only log it.
    if (!initTouch())
        ESP_LOGE(LOG_TAG, "GT911 not found on SDA=%d SCL=%d", sunton8048::PIN_TOUCH_SDA, sunton8048::PIN_TOUCH_SCL);

    return true;
}

bool Sunton8048Panel::initPanel() {
    const auto panel_config = sunton8048::rgbConfig();
    esp_err_t err = sunton_start(&panel_config);
    if (err != ESP_OK) {
        ESP_LOGE(LOG_TAG, "sunton_start failed: %s", esp_err_to_name(err));
        _started = false;
        return false;
    }
    _started = true;
    ESP_LOGI(LOG_TAG, "RGB panel %ux%u @ %u Hz", sunton8048::WIDTH, sunton8048::HEIGHT, (unsigned)SUNTON8048_PCLK_HZ);
    return true;
}

bool Sunton8048Panel::initTouch() {
    // With INT not routed, the GT911 latches whichever address its INT pad
    // floats to during reset, so try both. 0x14 answered on the real board.
    const uint8_t addresses[] = {GT911_SLAVE_ADDRESS_H, GT911_SLAVE_ADDRESS_L};
    for (uint8_t address : addresses) {
        auto *touch = new TouchDrvGT911();
        touch->setPins(sunton8048::PIN_TOUCH_RST, sunton8048::PIN_TOUCH_INT);
        if (touch->begin(Wire, address, sunton8048::PIN_TOUCH_SDA, sunton8048::PIN_TOUCH_SCL)) {
            _touchDrv = touch;
            int16_t resX = 0, resY = 0;
            if (touch->getResolution(&resX, &resY) && resX > 0 && resY > 0) {
                _touchResX = resX;
                _touchResY = resY;
            }
            ESP_LOGI(LOG_TAG, "GT911 found at 0x%02x, reports %dx%d, scaling to %ux%u", address, _touchResX, _touchResY,
                     sunton8048::WIDTH, sunton8048::HEIGHT);
            return true;
        }
        delete touch;
    }
    return false;
}

void Sunton8048Panel::setBrightness(uint8_t level) {
    if (level > BRIGHTNESS_MAX)
        level = BRIGHTNESS_MAX;
    _brightness = level;
    ledcWrite(BL_PWM_CHANNEL, static_cast<uint32_t>(level) * 255 / BRIGHTNESS_MAX);
}

uint8_t Sunton8048Panel::getPoint(int16_t *x_array, int16_t *y_array, uint8_t get_point) {
    if (_touchDrv == nullptr)
        return 0;
    const uint8_t touched = _touchDrv->getPoint(x_array, y_array, get_point);
    for (uint8_t i = 0; i < touched && i < get_point; i++) {
        const int16_t rawX = x_array[i];
        const int16_t rawY = y_array[i];
        int32_t x = static_cast<int32_t>(rawX) * sunton8048::WIDTH / _touchResX;
        int32_t y = static_cast<int32_t>(rawY) * sunton8048::HEIGHT / _touchResY;
        x_array[i] = static_cast<int16_t>(constrain(x, 0, sunton8048::WIDTH - 1));
        y_array[i] = static_cast<int16_t>(constrain(y, 0, sunton8048::HEIGHT - 1));
#if SUNTON8048_TOUCH_DEBUG
        if (i == 0) {
            static uint32_t lastLog = 0;
            const uint32_t now = millis();
            if (now - lastLog >= 200) {
                lastLog = now;
                ESP_LOGI(LOG_TAG, "touch raw=(%d,%d) -> panel=(%d,%d)", rawX, rawY, x_array[0], y_array[0]);
            }
        }
#endif
    }
    return touched;
}

void Sunton8048Panel::pushColors(uint16_t x, uint16_t y, uint16_t x_end, uint16_t y_end, uint16_t *data) {
    assert(_started);
    sunton_present(data);
}
