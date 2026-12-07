#pragma once
// The T-Deck Pro's 240 x 320 black / white e-ink panel (GDEQ031T10), on top of GxEPD2.
//
// Draw into a 1-bit frame buffer (setPixel / fillScreen / framebuffer()), then send it with
// partialRefresh() (fast, ~0.7 s, only the rows that changed) or fullRefresh() (the black /
// white flash, clears ghosting). The panel keeps its image with no power.
//
// It does not need LVGL: LvglPort.h connects LVGL to it when you want widgets and fonts.
// SPI.begin(TDP_SPI_SCK, TDP_SPI_MISO, TDP_SPI_MOSI) must run before begin().

#include <Arduino.h>
#include <SPI.h>
#include "TDeckProPins.h"

class DisplayEink {
public:
    DisplayEink();

    bool begin();
    void fillScreen(bool black);
    void setPixel(uint16_t x, uint16_t y, bool black);

    // Push entire buffer to panel (full refresh — clears ghosting)
    void fullRefresh();
    // The slow full refresh: the panel's own waveform for the room temperature (~3 s) instead
    // of the fast one (forced to 90 C, ~1 s). Deeper black; for a screen that then stays up
    // with no power (battery empty, switched off).
    void fullRefreshDeep();
    // No partial updates for ms (they wait, dirty): keeps a test screen up.
    void holdPanel(uint32_t ms) { holdUntil_ = (millis() + ms) | 1; }

    // Fast localized update (partial window). Only rows inside the window that
    // differ from what the panel already shows are sent; if none differ, the
    // panel is not touched. Never auto-escalates to full.
    // maxBands > 1: changed rows far apart are refreshed as separate bands (a screen that is
    // only looked at: less fading of unchanged rows, but ~0.7 s per band, so not for typing).
    void partialRefresh(uint16_t x, uint16_t y, uint16_t w, uint16_t h, int maxBands = 1);

    // Re-ink rows y .. y+h-1 without the black / white flash of a full refresh: every black
    // pixel in those rows is driven to black again (the panel is told they were white), pixels
    // that turn white are driven white, white ones that stay white are left alone. Keeps text
    // that does not change as black as text that does (a plain partial update drives only
    // what changes, and the rest fades to grey).
    void reinkRefresh(uint16_t y, uint16_t h);

    // How a partial update is sent to the panel:
    //   0 = a window of the changed rows, gates scanned over the whole panel (GxEPD2's way);
    //   1 = the same window, gates scanned only inside it (rows outside are left alone);
    //   2 = no window: the whole panel takes part in every partial update (default: black text
    //       stayed evenly black for 18 min in it; in mode 0 a banner went grey in 10).
    void setPartialMode(uint8_t m) { partialMode_ = m > 2 ? 0 : m; }
    uint8_t partialMode() const { return partialMode_; }

    // Partial update of whatever changed since the last refresh. Full only via fullRefresh().
    void refreshIfDirty(int maxBands = 1);
    void markDirty() { dirty_ = true; }
    // Called at the start of every full and partial refresh, for something that belongs on
    // every screen whatever drew it (a status bar, an overlay). It may set pixels.
    void setPreRefresh(void (*cb)()) { preRefresh_ = cb; }
    // White ink on black (dark theme): used by LvglPort to decide which pixels are ink.
    void setWhiteInk(bool on) { whiteInk_ = on; }
    bool whiteInk() const { return whiteInk_; }

    // Switch the panel's charge pump off (the image stays). GxEPD2 leaves it on after a
    // refresh; the next refresh turns it back on (~50 ms). Call before light sleep.
    void powerOff();
    // Controller deep sleep (command 0x07). The next refresh resets and re-inits it.
    void hibernate();

    // Called repeatedly while the panel is busy (~0.7 s per partial refresh),
    // so the app can keep reading input. The callback must not draw.
    void setBusyCallback(void (*cb)(const void*), const void* param = nullptr);

    uint8_t partialCount() const { return partialCount_; }
    uint32_t lastRefreshMs() const { return lastRefreshMs_; }
    uint32_t totalRefreshMs() const { return totalRefreshMs_; }   // for energy estimates

    uint16_t width()  const { return TDP_EPD_WIDTH; }
    uint16_t height() const { return TDP_EPD_HEIGHT; }
    uint8_t* framebuffer() { return framebuffer_; }   // 1 bit per pixel, 1 = black, rows of 30 bytes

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
};
