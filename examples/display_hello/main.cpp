// T-Deck Pro: the e-ink panel, two ways.
//  1. Straight into the frame buffer (setPixel), then one full refresh.
//  2. LVGL widgets and fonts, then partial refreshes of only what changed: a counter that
//     goes up every 5 s, each update about 0.7 s on the panel.
// Serial monitor at 115200 shows each step and how long the panel took.

#include <Arduino.h>
#include <lvgl.h>
#include <esp_heap_caps.h>
#include "TDeckProBoard.h"
#include "DisplayEink.h"
#include "LvglPort.h"

static DisplayEink display;
static lv_obj_t* counter = nullptr;

static void drawFrameBufferTest() {
    // A border and a checkerboard corner, pixel by pixel (1 = black).
    display.fillScreen(false);
    const int w = display.width(), h = display.height();
    for (int x = 0; x < w; x++) { display.setPixel(x, 0, true); display.setPixel(x, h - 1, true); }
    for (int y = 0; y < h; y++) { display.setPixel(0, y, true); display.setPixel(w - 1, y, true); }
    for (int y = 8; y < 72; y++)
        for (int x = 8; x < 72; x++) display.setPixel(x, y, ((x / 8) + (y / 8)) % 2 == 0);
    display.fullRefresh();
    Serial.printf("[demo] frame buffer drawn, full refresh %u ms\n", (unsigned)display.lastRefreshMs());
}

static void buildLvglScreen() {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_white(), 0);

    lv_obj_t* title = lv_label_create(scr);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_label_set_text(title, "T-Deck Pro");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 90);

    lv_obj_t* sub = lv_label_create(scr);
    lv_label_set_text(sub, "e-ink + LVGL 8.3");
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 130);

    lv_obj_t* box = lv_obj_create(scr);
    lv_obj_set_size(box, 200, 70);
    lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 170);
    lv_obj_set_style_border_width(box, 2, 0);
    lv_obj_set_style_border_color(box, lv_color_black(), 0);
    lv_obj_set_style_radius(box, 0, 0);

    counter = lv_label_create(box);
    lv_obj_set_style_text_font(counter, &lv_font_montserrat_28, 0);
    lv_obj_center(counter);
    lv_label_set_text(counter, "0");
}

void setup() {
    heap_caps_malloc_extmem_enable(1024);   // big allocations (LVGL, frame buffers) go to PSRAM
    Serial.begin(115200);
    delay(300);
    Serial.println("\n[demo] display_hello");

    tdeckpro::beginBoard();
    if (!display.begin()) {
        Serial.println("[demo] display failed");
        return;
    }
    drawFrameBufferTest();
    delay(3000);

    if (!LvglPort::begin(display)) {
        Serial.println("[demo] LVGL failed");
        return;
    }
    buildLvglScreen();
    lv_refr_now(nullptr);
    display.fullRefresh();   // a full refresh once when the whole screen changes
    Serial.println("[demo] LVGL screen up");
}

void loop() {
    static uint32_t last = 0, n = 0;
    lv_timer_handler();
    if (counter && millis() - last >= 5000) {
        last = millis();
        lv_label_set_text_fmt(counter, "%lu", (unsigned long)++n);
        lv_refr_now(nullptr);
        display.refreshIfDirty();   // partial: only the counter's rows
        Serial.printf("[demo] %lu, partial refresh %u ms\n", (unsigned long)n, (unsigned)display.lastRefreshMs());
    }
    delay(10);
}
