// Display-only bench. No controller link, OTA, settings or automatic file writes.
#include <Arduino.h>
#include <LittleFS.h>
#include <driver/pcnt.h>
#include <esp_rom_gpio.h>
#include <soc/pcnt_struct.h>
#include <soc/gpio_sig_map.h>
#include <soc/io_mux_reg.h>
#include <esp_lcd_panel_ops.h>
#include "SuntonRGB.h"
#include "SuntonScanout.h"

using namespace sunton8048;
static constexpr char scratch[] = "/rgb18-test.bin";
static constexpr size_t block = 4096;
static constexpr size_t count = 32;
static uint8_t data[block];
static volatile uint32_t previous, worst, frames;
static portMUX_TYPE statsLock = portMUX_INITIALIZER_UNLOCKED;

// Read back the live output pads through the GPIO input matrix. PCNT counts
// rising PCLK edges while G0 is high. Only the last row carries the marker.
static constexpr int marker = 64;
static volatile unsigned armed, checked, wrong, low = 32767, high;
static void initProbe() {
    pcnt_config_t cfg{};
    cfg.pulse_gpio_num = PCNT_PIN_NOT_USED;
    cfg.ctrl_gpio_num = PCNT_PIN_NOT_USED;
    cfg.unit = PCNT_UNIT_0;
    cfg.channel = PCNT_CHANNEL_0;
    cfg.pos_mode = PCNT_COUNT_INC;
    cfg.neg_mode = PCNT_COUNT_DIS;
    cfg.lctrl_mode = PCNT_MODE_DISABLE;
    cfg.hctrl_mode = PCNT_MODE_KEEP;
    cfg.counter_h_lim = 32767;
    cfg.counter_l_lim = -32768;
    ESP_ERROR_CHECK(pcnt_unit_config(&cfg));
    PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[PIN_PCLK]);
    PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[PIN_DATA[5]]);
    esp_rom_gpio_connect_in_signal(PIN_PCLK, PCNT_SIG_CH0_IN0_IDX, false);
    esp_rom_gpio_connect_in_signal(PIN_DATA[5], PCNT_CTRL_CH0_IN0_IDX, false);
    ESP_ERROR_CHECK(pcnt_counter_clear(PCNT_UNIT_0));
    ESP_ERROR_CHECK(pcnt_counter_resume(PCNT_UNIT_0));
    __atomic_store_n(&armed, 1, __ATOMIC_RELEASE);
}

extern "C" void IRAM_ATTR sunton_bench_eof() {
    unsigned active = __atomic_load_n(&armed, __ATOMIC_ACQUIRE);
    if (!active)
        return;
    unsigned n = PCNT.cnt_unit[0].pulse_cnt_un;
    PCNT.ctrl.val |= 1U;
    PCNT.ctrl.val &= ~1U;
    if (active == 1) {
        __atomic_store_n(&armed, 2, __ATOMIC_RELEASE);
        return;
    }
    if (n < low)
        low = n;
    if (n > high)
        high = n;
    if (n != marker)
        wrong++;
    checked++;
}

static bool IRAM_ATTR baselineFrame(esp_lcd_panel_handle_t, esp_lcd_rgb_panel_event_data_t *, void *) {
    portENTER_CRITICAL_ISR(&statsLock);
    uint32_t now = esp_timer_get_time();
    if (frames && now - previous > worst)
        worst = now - previous;
    sunton_bench_eof();
    previous = now;
    frames++;
    portEXIT_CRITICAL_ISR(&statsLock);
    return false;
}

static void sample(bool stock, const char *phase) {
    Serial.printf("tail samples=%u wrong=%u min=%u max=%u\n", unsigned(checked), unsigned(wrong),
                  unsigned(low), unsigned(high));
    Serial.printf("phase=%s time_ms=%lu ", phase, millis());
    if (stock) {
        portENTER_CRITICAL(&statsLock);
        unsigned total = frames, gap = worst;
        worst = 0;
        portEXIT_CRITICAL(&statsLock);
        Serial.printf("stock frames=%u max_gap_us=%u\n", total, gap);
    } else {
        sunton_bench_report();
    }
}

static unsigned drawState, swaps;

static void redraw(void *) {
    unsigned back = 1;
    while (__atomic_load_n(&drawState, __ATOMIC_ACQUIRE) == 1) {
        auto dst = static_cast<uint16_t *>(sunton_buffer(back));
        // Copy a full screen across PSRAM, then move a small bar without
        // changing G0. Alternate real LVGL-sized buffers at frame boundaries.
        memcpy(dst, sunton_buffer(back ^ 1), WIDTH * HEIGHT * 2);
        for (int y = 206; y < 234; ++y)
            for (int x = 120; x < 680; ++x)
                dst[y * WIDTH + x] = (x - 120) / 20 == swaps % 28 ? 0xffdf : 0;
        sunton_present(dst);
        swaps++;
        back ^= 1;
    }
    __atomic_store_n(&drawState, 0, __ATOMIC_RELEASE);
    vTaskDelete(nullptr);
}

static bool stress(bool stock) {
    if (LittleFS.exists(scratch) || LittleFS.totalBytes() - LittleFS.usedBytes() < 512 * 1024)
        return false;
    auto file = LittleFS.open(scratch, FILE_WRITE);
    if (!file)
        return false;
    bool ok = true;
    for (size_t i = 0; i < count && ok; ++i) {
        for (size_t j = 0; j < block; ++j)
            data[j] = uint8_t(i * 19 + j);
        ok = file.write(data, block) == block;
        file.flush();
    }
    file.close();
    sample(stock, "written");
    file = LittleFS.open(scratch, FILE_READ);
    ok = ok && file && file.size() == block * count;
    for (size_t i = 0; i < count && ok; ++i) {
        ok = file.read(data, block) == block;
        for (size_t j = 0; j < block && ok; ++j)
            ok = data[j] == uint8_t(i * 19 + j);
    }
    file.close();
    sample(stock, "read");
    return LittleFS.remove(scratch) && ok;
}

void setup() {
    Serial.begin(115200);
    pinMode(PIN_BACKLIGHT, OUTPUT);
    digitalWrite(PIN_BACKLIGHT, LOW);
    Serial.println("Send a=stock, b=IRAM + stock writes, c=IRAM + short writes, d=redraw stress. 128 KiB per round, d runs four rounds.");
}

void loop() {
    int mode = Serial.read();
    if (mode < 'a' || mode > 'd') {
        delay(20);
        return;
    }
    bool stock = mode == 'a';
    Serial.printf("mode %c\n", mode);
    auto cfg = rgbConfig();
    esp_lcd_panel_handle_t lcd = nullptr;
    uint16_t *pixels;
    if (stock) {
        cfg.on_frame_trans_done = baselineFrame;
        ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&cfg, &lcd));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd));
        ESP_ERROR_CHECK(esp_lcd_panel_init(lcd));
        pixels = static_cast<uint16_t *>(ps_malloc(WIDTH * HEIGHT * 2));
        if (!pixels)
            abort();
    } else {
        ESP_ERROR_CHECK(sunton_start(&cfg));
        if (mode == 'b')
            sunton_bench_unlimit();
        pixels = static_cast<uint16_t *>(sunton_buffer(0));
    }
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < WIDTH; ++x)
            pixels[y * WIDTH + x] = x % 40 < 2 || y % 40 < 2 ? 0xffdf : (x < 400 ? 0x001f : 0xf800);
    for (unsigned i = 2; i < marker + 2; i++)
        pixels[WIDTH * HEIGHT - i] |= 0x20;
    if (stock)
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(lcd, 0, 0, WIDTH, HEIGHT, pixels));
    else
        sunton_present(pixels);
    delay(100);
    initProbe();
    digitalWrite(PIN_BACKLIGHT, HIGH);
    delay(3000);
    sample(stock, "idle");
    Serial.println("Flash start");
    uint32_t start = millis();
    bool ok = LittleFS.begin(false);
    sample(stock, "mounted");
    bool dynamic = mode == 'd';
    if (dynamic && ok) {
        __atomic_store_n(&drawState, 1, __ATOMIC_RELEASE);
        ok = xTaskCreatePinnedToCore(redraw, "redraw", 4096, nullptr, 1, nullptr, 1) == pdPASS;
        if (!ok)
            __atomic_store_n(&drawState, 0, __ATOMIC_RELEASE);
    }
    for (int i = 0; ok && i < (dynamic ? 4 : 1); ++i)
        ok = stress(stock);
    if (dynamic && __atomic_load_n(&drawState, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&drawState, 2, __ATOMIC_RELEASE);
        while (__atomic_load_n(&drawState, __ATOMIC_ACQUIRE))
            delay(1);
        Serial.printf("redraw swaps=%u\n", swaps);
        ok = ok && swaps > 0;
    }
    Serial.printf("Flash %s, %u ms\n", ok ? "readback OK" : "skipped or FAILED", unsigned(millis() - start));
    delay(3000);
    sample(stock, "settled");
    Serial.println("Reset before the next mode.");
    for (;;)
        delay(1000);
}
