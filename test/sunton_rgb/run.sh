#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -f "$d/esp_lcd_panel_rgb.h" "$d/frames"; rmdir "$d"' EXIT
echo 'typedef struct {} esp_lcd_rgb_panel_config_t;' > "$d/esp_lcd_panel_rgb.h"
g++ -std=gnu++17 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -DGAGGIMATE_SIM -DARDUINO=10812 -DSUNTON_8048S043C -DLV_CONF_INCLUDE_SIMPLE \
    -DLV_CONF_PATH="$PWD/src/display/lv_conf.h" -DLV_CONF_SUPPRESS_DEFINE_CHECK \
    -I"$d" -Isrc -Isim/platform -Isim/platform/arduino -I.pio/libdeps/display-sim-8048/lvgl \
    test/sunton_rgb/frames.cpp src/display/drivers/common/LV_Helper.cpp \
    .pio/build/display-sim-8048/lib*/liblvgl.a -o "$d/frames"
timeout 20 "$d/frames"
