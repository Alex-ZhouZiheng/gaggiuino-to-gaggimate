// SPDX-FileCopyrightText: 2021-2022 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
//
// Sunton-only adaptation of ESP-IDF v4.4.7 esp_lcd_rgb_panel.c.
// The bundled driver disables auto-next-frame but masks its restart IRQ
// during flash operations. Keep the entire one-shot restart in IRAM.
#ifdef SUNTON_8048S043C
#include "SuntonScanout.h"
#include "driver/gpio.h"
#include "driver/periph_ctrl.h"
#include "esp_flash.h"
#include "esp32-hal-log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_intr_alloc.h"
#include "esp_private/gdma.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/dma_types.h"
#include "hal/gdma_ll.h"
#include "hal/gpio_hal.h"
#include "hal/lcd_hal.h"
#include "hal/lcd_ll.h"
#include "soc/lcd_periph.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(4, 4, 7) || CONFIG_PM_ENABLE
#error "Revalidate the Sunton LCD/GDMA and flash interfaces for this SDK"
#endif

extern int Cache_WriteBack_Addr(uint32_t addr, uint32_t size);

static struct {
    void *frame[2];
    size_t bytes;
    gdma_channel_handle_t dma;
    intr_handle_t irq;
    bool connected;
    bool enabled;
} panel;

// Never dereference a framebuffer on the CPU in the interrupt.
static DRAM_ATTR portMUX_TYPE restart_lock = portMUX_INITIALIZER_UNLOCKED;
static DRAM_ATTR struct {
    dma_descriptor_t *chain[2];
    int channel;
    unsigned requested;
    unsigned scanning;
    uint32_t previous_us;
    volatile uint32_t max_gap_us;
    volatile unsigned frames;
    volatile unsigned incomplete;
    volatile unsigned fifo_errors;
    volatile unsigned recoveries;
} scan;

static void IRAM_ATTR restart_frame(void) {
    lcd_cam_dev_t *lcd = LCD_LL_GET_HW(0);
    gdma_dev_t *dma = GDMA_LL_GET_HW(0);
    int ch = scan.channel;
    unsigned next = __atomic_load_n(&scan.requested, __ATOMIC_ACQUIRE);
    gdma_ll_tx_reset_channel(dma, ch);
    lcd_ll_stop(lcd);
    lcd_ll_fifo_reset(lcd);
    gdma_ll_tx_clear_interrupt_status(dma, ch, GDMA_LL_TX_EVENT_MASK);
    gdma_ll_tx_set_desc_addr(dma, ch, (uint32_t)scan.chain[next]);
    gdma_ll_tx_start(dma, ch);
    esp_rom_delay_us(1);
    lcd_ll_start(lcd);
    __atomic_store_n(&scan.scanning, next, __ATOMIC_RELEASE);
}

#ifdef SUNTON_RGB_BENCH
extern void sunton_bench_eof(void);
#endif

static void IRAM_ATTR frame_end(void *arg) {
    lcd_cam_dev_t *lcd = LCD_LL_GET_HW(0);
    portENTER_CRITICAL_ISR(&restart_lock);
    if (lcd_ll_get_interrupt_status(lcd) & LCD_LL_EVENT_VSYNC_END) {
        lcd_ll_clear_interrupt_status(lcd, LCD_LL_EVENT_VSYNC_END);
        uint32_t status = GDMA_LL_GET_HW(0)->channel[scan.channel].out.int_raw.val;
        if (!(status & GDMA_LL_EVENT_TX_TOTAL_EOF))
            scan.incomplete++;
        if (status & (GDMA_LL_EVENT_TX_L1_FIFO_UDF | GDMA_LL_EVENT_TX_L3_FIFO_UDF | GDMA_LL_EVENT_TX_DESC_ERROR))
            scan.fifo_errors++;
        uint32_t now = (uint32_t)esp_timer_get_time();
        uint32_t gap = now - scan.previous_us;
        if (scan.frames && gap > scan.max_gap_us)
            scan.max_gap_us = gap;
        scan.previous_us = now;
        scan.frames++;
#ifdef SUNTON_RGB_BENCH
        sunton_bench_eof();
#endif
        restart_frame();
    }
    portEXIT_CRITICAL_ISR(&restart_lock);
}

// SPI1 page programs send single-bit data even with QIO mapped reads.
// Keep the original page/alignment rules and shorten the bus hold, not
// the application write. The SDK still owns locking, retries and erase.
static DRAM_ATTR spi_flash_host_driver_t limited;
static DRAM_ATTR const spi_flash_host_driver_t *original;
#ifdef SUNTON_RGB_BENCH
static DRAM_ATTR volatile uint32_t shortened;
#endif

static int IRAM_ATTR slice_write(spi_flash_host_inst_t *host, uint32_t addr, uint32_t len,
                                 uint32_t *aligned, uint32_t page) {
    int size = original->write_data_slicer(host, addr, len, aligned, page);
#ifdef SUNTON_RGB_BENCH
    if (size > 16)
        shortened++;
#endif
    return size > 16 ? 16 : size;
}

static esp_err_t allocate_frame(unsigned i) {
    // All PSRAM transfers (including the tail) start and end on 64-byte boundaries.
    const size_t chunk = DMA_DESCRIPTOR_BUFFER_MAX_SIZE & ~63U;
    size_t count = (panel.bytes + chunk - 1) / chunk;
    uint8_t *frame = heap_caps_aligned_calloc(64, 1, panel.bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    panel.frame[i] = frame;
    dma_descriptor_t *nodes = heap_caps_calloc(count, sizeof(*nodes), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    scan.chain[i] = nodes;
    if (!frame || !nodes)
        return ESP_ERR_NO_MEM;
    for (size_t n = 0; n < count; ++n) {
        size_t remaining = panel.bytes - n * chunk;
        nodes[n].dw0.size = nodes[n].dw0.length = remaining < chunk ? remaining : chunk;
        nodes[n].dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        nodes[n].dw0.suc_eof = n + 1 == count;
        nodes[n].buffer = frame + n * chunk;
        nodes[n].next = n + 1 == count ? NULL : &nodes[n + 1];
    }
    return Cache_WriteBack_Addr((uint32_t)frame, panel.bytes) == 0 ? ESP_OK : ESP_FAIL;
}

static void route(int pin, int signal) {
    gpio_hal_iomux_func_sel(GPIO_PIN_MUX_REG[pin], PIN_FUNC_GPIO);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    esp_rom_gpio_connect_out_signal(pin, signal, false, false);
}

static void configure(const esp_lcd_rgb_panel_config_t *cfg) {
    const esp_lcd_rgb_timing_t *t = &cfg->timings;
    const typeof(lcd_periph_signals.panels[0]) *pins = &lcd_periph_signals.panels[0];
    periph_module_enable(pins->module);
    periph_module_reset(pins->module);
    panel.enabled = true;
    lcd_hal_context_t hal;
    lcd_hal_init(&hal, 0);
    lcd_cam_dev_t *lcd = hal.dev;
    lcd_ll_enable_clock(lcd, true);
    lcd_ll_select_clk_src(lcd, cfg->clk_src);
    for (int i = 0; i < 16; ++i)
        route(cfg->data_gpio_nums[i], pins->data_sigs[i]);
    route(cfg->hsync_gpio_num, pins->hsync_sig);
    route(cfg->vsync_gpio_num, pins->vsync_sig);
    route(cfg->pclk_gpio_num, pins->pclk_sig);
    route(cfg->de_gpio_num, pins->de_sig);
    lcd_ll_fifo_reset(lcd);
    lcd_ll_reset(lcd);
    lcd_hal_cal_pclk_freq(&hal, 160000000, t->pclk_hz, 0);
    lcd_ll_set_clock_idle_level(lcd, t->flags.pclk_idle_high);
    lcd_ll_set_pixel_clock_edge(lcd, t->flags.pclk_active_neg);
    lcd_ll_enable_rgb_mode(lcd, true);
    lcd_ll_set_data_width(lcd, cfg->data_width);
    lcd_ll_set_phase_cycles(lcd, 0, 0, 1);
    lcd_ll_enable_output_always_on(lcd, true);
    lcd_ll_set_idle_level(lcd, !t->flags.hsync_idle_low, !t->flags.vsync_idle_low, t->flags.de_idle_high);
    lcd_ll_set_blank_cycles(lcd, 1, 1);
    lcd_ll_set_horizontal_timing(lcd, t->hsync_pulse_width, t->hsync_back_porch, t->h_res, t->hsync_front_porch);
    lcd_ll_set_vertical_timing(lcd, t->vsync_pulse_width, t->vsync_back_porch, t->v_res, t->vsync_front_porch);
    lcd_ll_enable_output_hsync_in_porch_region(lcd, true);
    lcd_ll_set_hsync_position(lcd, 0);
    lcd_ll_enable_auto_next_frame(lcd, false);
    lcd_ll_clear_interrupt_status(lcd, LCD_LL_EVENT_VSYNC_END);
}

static esp_err_t start(const esp_lcd_rgb_panel_config_t *cfg) {
    if (cfg->clk_src != LCD_CLK_SRC_PLL160M || cfg->data_width != 16 || cfg->psram_trans_align != 64)
        return ESP_ERR_INVALID_ARG;
    panel.bytes = cfg->timings.h_res * cfg->timings.v_res * 2;
    if (!panel.bytes || panel.bytes % 64)
        return ESP_ERR_INVALID_SIZE;
    for (unsigned i = 0; i < 2; ++i) {
        esp_err_t err = allocate_frame(i);
        if (err != ESP_OK)
            return err;
    }
    gdma_channel_alloc_config_t channel = {.direction = GDMA_CHANNEL_DIRECTION_TX};
    esp_err_t err = gdma_new_channel(&channel, &panel.dma);
    if (err != ESP_OK)
        return err;
    err = gdma_connect(panel.dma, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_LCD, 0));
    if (err != ESP_OK)
        return err;
    panel.connected = true;
    gdma_transfer_ability_t ability = {.psram_trans_align = 64, .sram_trans_align = 4};
    err = gdma_set_transfer_ability(panel.dma, &ability);
    if (err != ESP_OK)
        return err;
    err = gdma_get_channel_id(panel.dma, &scan.channel);
    if (err != ESP_OK)
        return err;
    // Every GDMA channel starts at priority 0. The AES/SHA accelerators
    // (MBEDTLS_HARDWARE_AES/SHA) run through shared GDMA channels during
    // each TLS handshake, so at equal priority they share arbitration with
    // the scanout. The panel has no slack, crypto does: give scanout the
    // maximum TX priority (0..9 on the S3). Channel reset keeps it.
    gdma_ll_tx_set_priority(GDMA_LL_GET_HW(0), scan.channel, 9);
    configure(cfg);
    err = esp_intr_alloc(lcd_periph_signals.panels[0].irq_id, ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL2 | ESP_INTR_FLAG_LEVEL1,
                         frame_end, NULL, &panel.irq);
    if (err != ESP_OK)
        return err;
    spi_flash_host_inst_t *host = esp_flash_default_chip->host;
    original = host->driver;
    limited = *original;
    limited.write_data_slicer = slice_write;
    __atomic_store_n(&host->driver, &limited, __ATOMIC_RELEASE);
    // LVGL starts drawing into buffer 0.
    scan.requested = 1;
    lcd_ll_enable_interrupt(LCD_LL_GET_HW(0), LCD_LL_EVENT_VSYNC_END, true);
    restart_frame();
    return ESP_OK;
}

esp_err_t sunton_start(const esp_lcd_rgb_panel_config_t *cfg) {
    if (panel.enabled)
        return ESP_ERR_INVALID_STATE;
    esp_err_t err = start(cfg);
    if (err != ESP_OK)
        sunton_stop();
    return err;
}

void sunton_stop(void) {
    if (panel.enabled) {
        lcd_ll_enable_interrupt(LCD_LL_GET_HW(0), LCD_LL_EVENT_VSYNC_END, false);
        if (panel.irq)
            esp_intr_free(panel.irq);
        lcd_ll_stop(LCD_LL_GET_HW(0));
        periph_module_disable(lcd_periph_signals.panels[0].module);
    }
    if (panel.connected) {
        gdma_reset(panel.dma);
        gdma_disconnect(panel.dma);
    }
    if (panel.dma)
        gdma_del_channel(panel.dma);
    if (original)
        __atomic_store_n(&esp_flash_default_chip->host->driver, original, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 2; ++i) {
        free(scan.chain[i]);
        free(panel.frame[i]);
    }
    panel = (typeof(panel)){0};
    scan = (typeof(scan)){0};
}

void *sunton_buffer(unsigned index) {
    return panel.frame[index];
}

static void report(void) {
    // IDF logging in this C file is compiled at ERROR. Use the Arduino
    // UART logger from task context, with the ISR lock already released.
    portENTER_CRITICAL(&restart_lock);
    unsigned frames = scan.frames, gap = scan.max_gap_us, incomplete = scan.incomplete;
    unsigned errors = scan.fifo_errors, recoveries = scan.recoveries;
#ifdef SUNTON_RGB_BENCH
    scan.max_gap_us = 0;
#endif
    portEXIT_CRITICAL(&restart_lock);
    log_i("SuntonRGB frames=%u max_gap_us=%u incomplete=%u fifo_errors=%u recoveries=%u",
          frames, gap, incomplete, errors, recoveries);
}

#ifdef SUNTON_RGB_BENCH
void sunton_bench_unlimit(void) {
    __atomic_store_n(&esp_flash_default_chip->host->driver, original, __ATOMIC_RELEASE);
}

void sunton_bench_report(void) {
    report();
    log_i("SuntonRGB shortened=%u", (unsigned)shortened);
}
#endif

void sunton_present(const void *frame) {
    unsigned next = frame == panel.frame[1];
    assert(frame == panel.frame[next]);
    ESP_ERROR_CHECK(Cache_WriteBack_Addr((uint32_t)frame, panel.bytes));
    __atomic_store_n(&scan.requested, next, __ATOMIC_RELEASE);
    // LVGL 8 synchronizes dirty rectangles into the old front buffer
    // before its next refresh. Do not release that buffer prematurely.
    TickType_t started = xTaskGetTickCount();
    while (__atomic_load_n(&scan.scanning, __ATOMIC_ACQUIRE) != next) {
        vTaskDelay(1);
        if (xTaskGetTickCount() - started >= pdMS_TO_TICKS(120)) {
            // Four missed frame periods. Serialize with the ISR, recheck
            // ownership and recover without returning a live buffer to LVGL.
            portENTER_CRITICAL(&restart_lock);
            if (__atomic_load_n(&scan.scanning, __ATOMIC_ACQUIRE) != next) {
                lcd_ll_clear_interrupt_status(LCD_LL_GET_HW(0), LCD_LL_EVENT_VSYNC_END);
                restart_frame();
                scan.recoveries++;
            }
            portEXIT_CRITICAL(&restart_lock);
            break;
        }
    }

    static unsigned reported, last_recovery;
    if (scan.frames - reported >= 1024 || scan.recoveries != last_recovery) {
        reported = scan.frames;
        last_recovery = scan.recoveries;
        report();
    }
}
#endif
