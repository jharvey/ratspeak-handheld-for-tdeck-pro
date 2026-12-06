#include "LvglPort.h"
#include <lvgl.h>
#include <esp_heap_caps.h>

DisplayEink* LvglPort::display_ = nullptr;
lv_disp_draw_buf_t LvglPort::draw_buf_;
lv_color_t* LvglPort::buf1_ = nullptr;
lv_disp_drv_t LvglPort::disp_drv_;

static lv_color_t* allocDrawBuf(size_t pixels, size_t* outBytes) {
    const size_t bytes = pixels * sizeof(lv_color_t);
    *outBytes = bytes;

    lv_color_t* p = nullptr;
    if (psramFound() && ESP.getPsramSize() > 0) {
        p = (lv_color_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p) {
            Serial.printf("[LVGL] draw buf SPIRAM %u bytes\n", (unsigned)bytes);
            return p;
        }
    }

    p = (lv_color_t*)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p) {
        Serial.printf("[LVGL] draw buf INTERNAL %u bytes\n", (unsigned)bytes);
        return p;
    }

    p = (lv_color_t*)malloc(bytes);
    if (p) Serial.printf("[LVGL] draw buf malloc %u bytes\n", (unsigned)bytes);
    return p;
}

bool LvglPort::begin(DisplayEink& display) {
    display_ = &display;

    lv_init();

    static const size_t kLineTries[] = {20, 10, 5};
    size_t lines = 0;
    size_t bytes = 0;
    buf1_ = nullptr;

    for (size_t t = 0; t < sizeof(kLineTries) / sizeof(kLineTries[0]); t++) {
        lines = kLineTries[t];
        const size_t pixels = (size_t)TDP_EPD_WIDTH * lines;
        const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        Serial.printf("[LVGL] try %u lines need=%u largest_int=%u free_int=%u\n",
                      (unsigned)lines,
                      (unsigned)(pixels * sizeof(lv_color_t)),
                      (unsigned)largest,
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        buf1_ = allocDrawBuf(pixels, &bytes);
        if (buf1_) break;
    }

    if (!buf1_) {
        Serial.printf("[LVGL] draw buffer alloc failed free_int=%u largest=%u\n",
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        return false;
    }

    const size_t pixels = (size_t)TDP_EPD_WIDTH * lines;
    Serial.printf("[LVGL] draw buf %u lines (%u bytes) free_int=%u\n",
                  (unsigned)lines, (unsigned)bytes,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    lv_disp_draw_buf_init(&draw_buf_, buf1_, nullptr, pixels);

    lv_disp_drv_init(&disp_drv_);
    disp_drv_.hor_res = TDP_EPD_WIDTH;
    disp_drv_.ver_res = TDP_EPD_HEIGHT;
    disp_drv_.flush_cb = flush_cb;
    disp_drv_.draw_buf = &draw_buf_;
    lv_disp_drv_register(&disp_drv_);

    Serial.println("[LVGL] port ready (batched + partial refresh)");
    return true;
}

// Each pixel becomes black or white. LVGL draws smoothed (grey) edges: light theme, anything
// not pure white is ink; dark theme (white ink on black), anything not pure black is ink, so
// thin text keeps its pixels in both.
void LvglPort::flush_cb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_map) {
    if (display_) {
        const int32_t w = area->x2 - area->x1 + 1, h = area->y2 - area->y1 + 1;
        const bool whiteInk = display_->whiteInk();
        const uint16_t white = lv_color_white().full, black = lv_color_black().full;
        for (int32_t y = 0; y < h; y++)
            for (int32_t x = 0; x < w; x++) {
                const uint16_t c = color_map[y * w + x].full;
                display_->setPixel((uint16_t)(area->x1 + x), (uint16_t)(area->y1 + y),
                                   whiteInk ? c == black : c != white);
            }
        display_->markDirty();
    }
    lv_disp_flush_ready(drv);
}

void LvglPort::tick() {
    lv_timer_handler();
}

void LvglPort::updateAndRefresh() {
    lv_timer_handler();
    if (display_) display_->refreshIfDirty();
}

void LvglPort::updateAndPartial(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    lv_timer_handler();
    if (display_) display_->partialRefresh(x, y, w, h);
}
