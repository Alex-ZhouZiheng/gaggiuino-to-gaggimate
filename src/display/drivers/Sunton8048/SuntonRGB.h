#pragma once

#include <esp_lcd_panel_rgb.h>

// Preserve the tested panel timing.
#ifndef SUNTON8048_PCLK_HZ
#define SUNTON8048_PCLK_HZ (14 * 1000 * 1000)
#endif

namespace sunton8048 {
constexpr uint16_t WIDTH = 800;
constexpr uint16_t HEIGHT = 480;

constexpr int PIN_DE = 40;
constexpr int PIN_VSYNC = 41;
constexpr int PIN_HSYNC = 39;
constexpr int PIN_PCLK = 42;
// esp_lcd RGB565 bus order: DATA0..4 = B0..B4, DATA5..10 = G0..G5, DATA11..15 = R0..R4
constexpr int PIN_DATA[16] = {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14};

constexpr int PIN_BACKLIGHT = 2;

inline esp_lcd_rgb_panel_config_t rgbConfig() {
    esp_lcd_rgb_panel_config_t cfg{};
    cfg.clk_src = LCD_CLK_SRC_PLL160M;
    cfg.timings.pclk_hz = SUNTON8048_PCLK_HZ;
    cfg.timings.h_res = WIDTH;
    cfg.timings.v_res = HEIGHT;
    cfg.timings.hsync_pulse_width = cfg.timings.vsync_pulse_width = 4;
    cfg.timings.hsync_back_porch = cfg.timings.vsync_back_porch = 8;
    cfg.timings.hsync_front_porch = cfg.timings.vsync_front_porch = 8;
    cfg.timings.flags.pclk_active_neg = 1;
    cfg.data_width = 16;
    cfg.psram_trans_align = 64;
    cfg.hsync_gpio_num = PIN_HSYNC;
    cfg.vsync_gpio_num = PIN_VSYNC;
    cfg.de_gpio_num = PIN_DE;
    cfg.pclk_gpio_num = PIN_PCLK;
    for (unsigned i = 0; i < 16; ++i)
        cfg.data_gpio_nums[i] = PIN_DATA[i];
    cfg.disp_gpio_num = -1;
    cfg.flags.fb_in_psram = 1;
    return cfg;
}
} // namespace sunton8048
