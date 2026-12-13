#pragma once

#include <esp_lcd_panel_rgb.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef SUNTON_RGB_BENCH
void sunton_bench_unlimit(void);
void sunton_bench_report(void);
#endif

esp_err_t sunton_start(const esp_lcd_rgb_panel_config_t *config);
void *sunton_buffer(unsigned index);
void sunton_present(const void *frame);
void sunton_stop(void);

#ifdef __cplusplus
}
#endif
