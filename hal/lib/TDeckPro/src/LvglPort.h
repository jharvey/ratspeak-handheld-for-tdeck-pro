#pragma once
// LVGL 8.3 on the T-Deck Pro's e-ink panel. LVGL draws into a small band buffer; flush turns
// every pixel black or white into DisplayEink's frame buffer; the panel is refreshed only when
// you ask (updateAndRefresh / DisplayEink::refreshIfDirty), since an e-ink refresh is slow.
//
// Needs lv_conf.h with LV_TICK_CUSTOM (millis) and LV_COLOR_DEPTH 16 (see include/lv_conf.h).

#include <lvgl.h>
#include "DisplayEink.h"

class LvglPort {
public:
    static bool begin(DisplayEink& display);
    static void tick();
    static DisplayEink* display() { return display_; }

    // Run LVGL, then a partial refresh of whatever changed.
    static void updateAndRefresh();

    // Run LVGL, then a partial refresh of only the given rectangle.
    static void updateAndPartial(uint16_t x, uint16_t y, uint16_t w, uint16_t h);

private:
    static void flush_cb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_map);

    static DisplayEink* display_;
    static lv_disp_draw_buf_t draw_buf_;
    static lv_color_t* buf1_;
    static lv_disp_drv_t disp_drv_;
};
