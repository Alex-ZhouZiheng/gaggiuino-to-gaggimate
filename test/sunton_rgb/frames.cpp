// Exercise the firmware flush callback and LVGL 8.4 with only the physical panel mocked.
#include "display/drivers/common/LV_Helper.h"
#include <cassert>
#include <cstring>

static lv_color_t frames[2][480][800];
static lv_color_t saved[480][800];
static unsigned front = 1, presents;
extern "C" void *sunton_buffer(unsigned index) { return frames[index]; }
extern "C" unsigned long millis() { return 1000; }

struct Panel : Display {
    bool supportsDirectMode() override { return true; }
    uint16_t width() override { return 800; }
    uint16_t height() override { return 480; }
    uint8_t getPoint(int16_t *, int16_t *, uint8_t) override { return 0; }
    void pushColors(uint16_t x, uint16_t y, uint16_t endX, uint16_t endY, uint16_t *data) override {
        assert(x == 0 && y == 0 && endX == 800 && endY == 480);
        assert(memcmp(saved, frames[front], sizeof(saved)) == 0);
        front ^= 1;
        assert(data == (void *)frames[front]);
        memcpy(saved, frames[front], sizeof(saved));
        presents++;
    }
};

int main() {
    Panel panel;
    beginLvglHelper(panel);
    auto screen = lv_scr_act();
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *tiles[3];
    lv_color_t expected[3] = {};
    for (int i = 0; i < 3; i++) {
        tiles[i] = lv_obj_create(screen);
        lv_obj_remove_style_all(tiles[i]);
        lv_obj_set_pos(tiles[i], i * 385, i * 230);
        lv_obj_set_size(tiles[i], 30, 20);
        lv_obj_set_style_bg_opa(tiles[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tiles[i], lv_color_black(), 0);
    }
    for (unsigned n = 1; n <= 512; ++n) {
        for (int i = 0; i < 3; i++) {
            if ((n % 7 + 1) & (1 << i)) {
                expected[i] = lv_color_make(n * 17, n * 13, i * 90);
                lv_obj_set_style_bg_color(tiles[i], expected[i], 0);
            }
        }
        if (n % 31 == 0)
            lv_obj_invalidate(screen);
        lv_refr_now(nullptr);
        assert(presents == n);
        for (int y = 0; y < 480; ++y)
            for (int x = 0; x < 800; ++x) {
                unsigned i = y / 230;
                bool inside = y % 230 < 20 && unsigned(x - i * 385) < 30;
                assert(saved[y][x].full == (inside ? expected[i].full : 0));
            }
        lv_refr_now(nullptr);
        assert(presents == n);
    }
    puts("PASS: 512 RGB565 frames, partial updates, full redraws and idle refreshes");
}
