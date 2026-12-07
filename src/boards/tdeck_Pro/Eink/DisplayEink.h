#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <lvgl.h>
#include "config/BoardConfig.h"

class DisplayEink {
public:
    DisplayEink();

    bool begin();
    void fillScreen(bool black);
    void setPixel(uint16_t x, uint16_t y, bool black);

    // Only update the 1-bit buffer (no panel I/O)
    void flush(const lv_area_t* area, lv_color_t* color_map);

    // Push entire buffer to panel (full refresh — clears ghosting)
    void fullRefresh();
    // The slow full refresh: the panel's own waveform for the room temperature (~3 s) instead
    // of the fast one (forced to 90 C, ~1 s). Deeper black; for a screen that then stays up
    // with no power (battery empty, switched off).
    void fullRefreshDeep();
    // No partial updates for ms (they wait, dirty): keeps a test screen up (console batempty).
    void holdPanel(uint32_t ms) { holdUntil_ = (millis() + ms) | 1; }

    // Fast localized update (partial window). Only rows inside the window that
    // differ from what the panel already shows are sent; if none differ, the
    // panel is not touched. Never auto-escalates to full.
    // maxBands > 1: changed rows far apart are refreshed as separate bands (idle screen: less
    // fading of unchanged rows, but ~0.7 s per band, so not for screens being typed on).
    void partialRefresh(uint16_t x, uint16_t y, uint16_t w, uint16_t h, int maxBands = 1);

    // Re-ink rows y .. y+h-1 without the black / white flash of a full refresh: every black
    // pixel in those rows is driven to black again (the panel is told they were white), pixels
    // that turn white are driven white, white ones that stay white are left alone. Keeps text
    // that does not change as black as text that does (a plain partial update drives only
    // what changes, and the rest fades to grey). For screens nobody is typing on (idle).
    void reinkRefresh(uint16_t y, uint16_t h);

    // How a partial update is sent to the panel (console "eink <0|1|2>", for finding what
    // stops black text going grey on the idle screen; not saved, a restart gives 2):
    //   0 = a window of the changed rows, gates scanned over the whole panel (GxEPD2's way);
    //   1 = the same window, gates scanned only inside it (rows outside are left alone);
    //   2 = no window: the whole panel takes part in every partial update (TDP-0A04 stayed evenly
    //       black for 18 min in it, 2026-11-30; in mode 0 its banner went grey in 10).
    void setPartialMode(uint8_t m) { partialMode_ = m > 2 ? 0 : m; }
    uint8_t partialMode() const { return partialMode_; }

    // After LVGL batch: partial update of the changed rows. Full only via fullRefresh().
    void refreshIfDirty(int maxBands = 1);
    void markDirty() { dirty_ = true; }
    // Called at the start of every full and partial refresh, for something that belongs on
    // every screen whatever drew it (the build line at the bottom edge). It may set pixels.
    void setPreRefresh(void (*cb)()) { preRefresh_ = cb; }
    // LVGL draws smoothed (grey) edges; flush() makes each pixel black or white. Light theme:
    // anything not pure white is ink. Dark theme (white ink on black): anything not pure black
    // is ink, so thin white text and lines keep their pixels too (owner photo 2026-12-03).
    void setWhiteInk(bool on) { whiteInk_ = on; }
    bool whiteInk() const { return whiteInk_; }

    // Switch the panel's charge pump off (the image stays). GxEPD2 leaves it on after a
    // refresh; the next refresh turns it back on (~50 ms). Called before light sleep.
    void powerOff();
    // Controller deep sleep (command 0x07). The next refresh resets and re-inits it.
    void hibernate();

    // Called repeatedly while the panel is busy (~0.7 s per partial refresh),
    // so the app can keep reading input. The callback must not draw.
    void setBusyCallback(void (*cb)(const void*), const void* param = nullptr);

    uint8_t partialCount() const { return partialCount_; }
    uint32_t lastRefreshMs() const { return lastRefreshMs_; }
    uint32_t totalRefreshMs() const { return totalRefreshMs_; }   // energy monitor

    uint16_t width()  const { return EPD_WIDTH; }
    uint16_t height() const { return EPD_HEIGHT; }
    uint8_t* framebuffer() { return framebuffer_; }

private:
    void parkSpiCs();

    uint8_t* framebuffer_;
    uint8_t* shadow_;          // what the panel currently shows (1 = black)
    uint32_t lastRefreshMs_;
    uint32_t totalRefreshMs_ = 0;
    uint32_t holdUntil_ = 0;
    bool     ready_;
    bool     dirty_;
    uint8_t  partialCount_;
    uint8_t  partialMode_ = 2;
    void (*preRefresh_)() = nullptr;
    bool whiteInk_ = false;
    static constexpr uint8_t kMaxPartialsBeforeFull = 5;
};
