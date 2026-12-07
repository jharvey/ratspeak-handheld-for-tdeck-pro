#include "DisplayEink.h"
#include <string.h>
// The panel driver keeps its window and update commands private; the partial-update modes
// below (setPartialMode) need them. Same class layout, only the access check is lifted.
#define private public
#define protected public
#include <GxEPD2_BW.h>
#include <gdeq/GxEPD2_310_GDEQ031T10.h>
#undef private
#undef protected
#include <esp_heap_caps.h>
#include "hal/SharedSPIBus.h"

// Small page height keeps GxEPD2 static RAM tiny after the 200KB protocol node.
// Full frame lives in framebuffer_; we push it with firstPage/drawBitmap.
static GxEPD2_BW<GxEPD2_310_GDEQ031T10, 16>
    g_epd(GxEPD2_310_GDEQ031T10(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

DisplayEink::DisplayEink()
    : framebuffer_(nullptr), shadow_(nullptr), lastRefreshMs_(0), ready_(false), dirty_(false), partialCount_(0) {}

void DisplayEink::parkSpiCs() {
    digitalWrite(LORA_CS, HIGH);
#ifdef SD_CS
    digitalWrite(SD_CS, HIGH);
#endif
}

bool DisplayEink::begin() {
    pinMode(EPD_CS, OUTPUT);
    digitalWrite(EPD_CS, HIGH);
    pinMode(LORA_CS, OUTPUT);
    digitalWrite(LORA_CS, HIGH);
#ifdef SD_CS
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);
#endif

    const size_t fb_bytes = (size_t)EPD_WIDTH * EPD_HEIGHT / 8;  // 9600
    framebuffer_ = (uint8_t*)ps_malloc(fb_bytes);
    if (!framebuffer_) {
        framebuffer_ = (uint8_t*)malloc(fb_bytes);
        if (framebuffer_) {
            Serial.println("[EINK] using internal heap for FB");
        }
    }
    if (!framebuffer_) {
        Serial.printf("[EINK] framebuffer alloc failed (%u bytes)\n",
                      (unsigned)fb_bytes);
        return false;
    }
    // bit 1 = black (Adafruit_GFX / GxEPD2 drawBitmap)
    memset(framebuffer_, 0x00, fb_bytes);
    // Shadow of what the panel shows; lets partial updates send only changed rows.
    shadow_ = (uint8_t*)ps_malloc(fb_bytes);
    if (!shadow_) shadow_ = (uint8_t*)malloc(fb_bytes);
    if (shadow_) memset(shadow_, 0xFF, fb_bytes);   // unknown: forces first update
    Serial.printf("[EINK] framebuffer %u bytes OK free_int=%u\n",
                  (unsigned)fb_bytes,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    Serial.println("[EINK] init GxEPD2...");
    SharedSPILock bus;   // the SD card (storage worker task) shares this SPI bus
    g_epd.init(0, true, 2, false);
    g_epd.setRotation(0);
    ready_ = true;
    dirty_ = false;
    partialCount_ = 0;
    Serial.printf("[EINK] DisplayEink ready free_int=%u\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return true;
}

void DisplayEink::fillScreen(bool black) {
    if (!framebuffer_) return;
    memset(framebuffer_, black ? 0xFF : 0x00,
           (size_t)EPD_WIDTH * EPD_HEIGHT / 8);
    dirty_ = true;
}

void DisplayEink::setPixel(uint16_t x, uint16_t y, bool black) {
    if (!framebuffer_ || x >= EPD_WIDTH || y >= EPD_HEIGHT) return;
    uint32_t idx = (y * EPD_WIDTH + x) / 8;
    uint8_t  mask = 0x80 >> (x % 8);
    if (black) framebuffer_[idx] |=  mask;
    else       framebuffer_[idx] &= ~mask;
}

void DisplayEink::flush(const lv_area_t* area, lv_color_t* color_map) {
    if (!framebuffer_) return;

    const int32_t w = area->x2 - area->x1 + 1;
    const int32_t h = area->y2 - area->y1 + 1;
    const lv_color_t white = lv_color_white();

    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            lv_color_t c = color_map[y * w + x];
            bool black = whiteInk_ ? (c.full == lv_color_black().full) : (c.full != white.full);
            setPixel((uint16_t)(area->x1 + x),
                     (uint16_t)(area->y1 + y), black);
        }
    }
    dirty_ = true;
}

// Panel RAM uses 1 = white; framebuffer_ uses 1 = black, so images are written inverted.
// Writing straight to the controller replaces GxEPD2's paged drawBitmap path, which
// redrew all 76,800 pixels per 16-line page, twice per partial update (~3M drawPixel
// calls) before the panel even started refreshing.
static constexpr int kRowBytes = EPD_WIDTH / 8;
static constexpr size_t kFbBytes = (size_t)EPD_WIDTH * EPD_HEIGHT / 8;

void DisplayEink::setBusyCallback(void (*cb)(const void*), const void* param) {
    g_epd.epd2.setBusyCallback(cb, param);
}

void DisplayEink::fullRefresh() {
    if (!ready_ || !framebuffer_) return;
    if (preRefresh_) preRefresh_();
    const uint32_t t0 = millis();
    SharedSPILock bus;   // recursive: the busy callback may service the radio on this task
    parkSpiCs();
    g_epd.epd2.writeImageForFullRefresh(framebuffer_, 0, 0, EPD_WIDTH, EPD_HEIGHT, true);
    g_epd.epd2.refresh(false);
    if (shadow_) memcpy(shadow_, framebuffer_, kFbBytes);
    dirty_ = false;
    partialCount_ = 0;
    lastRefreshMs_ = millis() - t0;
    totalRefreshMs_ += lastRefreshMs_;
    Serial.printf("[EINK] full %ums\n", (unsigned)lastRefreshMs_);
}

void DisplayEink::fullRefreshDeep() {
    if (!ready_ || !framebuffer_) return;
    if (preRefresh_) preRefresh_();
    const uint32_t t0 = millis();
    SharedSPILock bus;
    parkSpiCs();
    auto& epd = g_epd.epd2;
    epd.writeImageForFullRefresh(framebuffer_, 0, 0, EPD_WIDTH, EPD_HEIGHT, true);
    // GxEPD2's full update forces the temperature to 90 C (TSFIX + TSSET) for its fast waveform,
    // and the partial update forces 121 C; the fix stays until cleared. Clear it: the panel
    // reads its own sensor and takes the normal full waveform.
    epd._writeCommand(0xE0);
    epd._writeData(0x00);
    epd._writeCommand(0x50);
    epd._writeData(0x97);
    epd._PowerOn();
    epd._writeCommand(0x12);
    epd._waitWhileBusy("fullRefreshDeep", 3100);
    if (shadow_) memcpy(shadow_, framebuffer_, kFbBytes);
    dirty_ = false;
    partialCount_ = 0;
    lastRefreshMs_ = millis() - t0;
    totalRefreshMs_ += lastRefreshMs_;
    Serial.printf("[EINK] full deep %ums\n", (unsigned)lastRefreshMs_);
}

void DisplayEink::partialRefresh(uint16_t x, uint16_t y, uint16_t w, uint16_t h, int maxBands) {
    if (!ready_ || !framebuffer_) return;
    if (preRefresh_) preRefresh_();
    if (w == 0 || h == 0 || x >= EPD_WIDTH || y >= EPD_HEIGHT) return;
    if (holdUntil_) {
        if ((int32_t)(millis() - holdUntil_) < 0) return;     // held: stays dirty, drawn later
        holdUntil_ = 0;
    }
    if (y + h > EPD_HEIGHT) h = EPD_HEIGHT - y;
    (void)x; (void)w;   // window is widened to full rows (byte-aligned, cheap)

    // Narrow to the rows that actually changed, in up to kMaxBands bands. One window from the
    // first to the last changed row also drove every unchanged row between them; with only a
    // top line and a bottom line changing (idle screen clock + position) that was the whole
    // panel once a minute, and its black faded to grey (TDP-0A01 2026-11-28). A gap of
    // kBandGap unchanged rows or more starts a new band (each band ~0.7 s).
    constexpr int kMaxBands = 3, kBandGap = 24;
    if (maxBands < 1) maxBands = 1;
    if (maxBands > kMaxBands) maxBands = kMaxBands;
    int bFirst[kMaxBands], bLast[kMaxBands], nb = 0;
    for (int row = y; row < y + h; row++) {
        const size_t off = (size_t)row * kRowBytes;
        if (shadow_ && memcmp(framebuffer_ + off, shadow_ + off, kRowBytes) == 0) continue;
        if (nb && (row - bLast[nb - 1] <= kBandGap || nb == maxBands)) bLast[nb - 1] = row;
        else { bFirst[nb] = bLast[nb] = row; nb++; }
    }
    dirty_ = false;
    if (!nb) { lastRefreshMs_ = 0; return; }   // identical: no panel I/O

    const uint32_t t0 = millis();
    SharedSPILock bus;
    parkSpiCs();
    auto& epd = g_epd.epd2;
    // Tell the panel what it shows now (our copy of the last image) before each partial update.
    // The update drives a pixel only where the panel's "previous" memory differs from the new
    // image; after a restart (or a panel sleep) that memory no longer matched the glass, and old
    // black pixels were never driven white: the new screen came out on top of the old one
    // (TDP-0A03 / 0A04 after the 2026-12-03 update, once entering idle had no full refresh).
    if (shadow_)
        for (int b = 0; b < nb; b++)
            epd.writeImageToPrevious(shadow_ + (size_t)bFirst[b] * kRowBytes, 0, bFirst[b], EPD_WIDTH,
                                     (uint16_t)(bLast[b] - bFirst[b] + 1), true);
    if (partialMode_ == 2) {
        // No window: every band goes into the panel's memory, then one update of the whole
        // panel (the library's own note: "usePartialUpdateWindow ... set false for better image").
        for (int b = 0; b < nb; b++)
            epd.writeImage(framebuffer_ + (size_t)bFirst[b] * kRowBytes, 0, bFirst[b], EPD_WIDTH,
                           (uint16_t)(bLast[b] - bFirst[b] + 1), true);
        epd._setPartialRamArea(0, 0, EPD_WIDTH, EPD_HEIGHT);
        epd._Update_Part();
        for (int b = 0; b < nb; b++) {
            const uint16_t rows = (uint16_t)(bLast[b] - bFirst[b] + 1);
            const uint8_t* src = framebuffer_ + (size_t)bFirst[b] * kRowBytes;
            epd.writeImageAgain(src, 0, bFirst[b], EPD_WIDTH, rows, true);
            if (shadow_) memcpy(shadow_ + (size_t)bFirst[b] * kRowBytes, src, (size_t)rows * kRowBytes);
        }
    } else for (int b = 0; b < nb; b++) {
        // Bands only happen on the idle screen (maxBands > 1). Leave the panel alone for 2 s
        // between two of them: back-to-back updates are a suspect for black going grey there.
        if (b) delay(2000);
        const int first = bFirst[b];
        const uint16_t rows = (uint16_t)(bLast[b] - first + 1);
        const uint8_t* src = framebuffer_ + (size_t)first * kRowBytes;
        epd.writeImage(src, 0, first, EPD_WIDTH, rows, true);
        if (partialMode_ == 1) {
            // The window as GxEPD2 sets it, but with the last byte 0: gates are scanned only
            // inside the window, so rows outside it get no drive at all.
            const uint16_t ye = (uint16_t)(first + rows - 1);
            epd._writeCommand(0x91);
            epd._writeCommand(0x90);
            epd._writeData(0);
            epd._writeData((EPD_WIDTH - 1) | 0x07);
            epd._writeData(first / 256);
            epd._writeData(first % 256);
            epd._writeData(ye / 256);
            epd._writeData(ye % 256);
            epd._writeData(0x00);
            epd._Update_Part();
            epd._writeCommand(0x92);
        } else {
            epd.refresh(0, first, EPD_WIDTH, rows);
        }
        epd.writeImageAgain(src, 0, first, EPD_WIDTH, rows, true);
        if (shadow_) memcpy(shadow_ + (size_t)first * kRowBytes, src, (size_t)rows * kRowBytes);
    }

    partialCount_++;
    lastRefreshMs_ = millis() - t0;
    totalRefreshMs_ += lastRefreshMs_;
    if (partialMode_ != 2) Serial.printf("[EINK] partial mode %d: ", (int)partialMode_);
    if (nb == 1) Serial.printf("[EINK] partial rows %d-%d %ums\n", bFirst[0], bLast[0], (unsigned)lastRefreshMs_);
    else Serial.printf("[EINK] partial rows %d-%d %d-%d%s %ums\n", bFirst[0], bLast[0], bFirst[1], bLast[1],
                       nb > 2 ? " +1" : "", (unsigned)lastRefreshMs_);
}

void DisplayEink::reinkRefresh(uint16_t y, uint16_t h) {
    if (!ready_ || !framebuffer_ || !shadow_) { partialRefresh(0, y, EPD_WIDTH, h); return; }
    if (h == 0 || y >= EPD_HEIGHT) return;
    if (y + h > EPD_HEIGHT) h = EPD_HEIGHT - y;
    static uint8_t* prev = nullptr;              // what the panel is told it shows now
    if (!prev) {
        prev = (uint8_t*)ps_malloc(kFbBytes);
        if (!prev) prev = (uint8_t*)malloc(kFbBytes);
        if (!prev) { partialRefresh(0, y, EPD_WIDTH, h); return; }
    }
    const uint8_t* src = framebuffer_ + (size_t)y * kRowBytes;
    const uint8_t* old = shadow_ + (size_t)y * kRowBytes;
    const size_t n = (size_t)h * kRowBytes;
    // Bit 1 = black. "Was black" only where the new image is white, so that pixel is driven
    // white; where the new image is black the panel is told "was white" and drives it black.
    for (size_t i = 0; i < n; i++) prev[i] = old[i] & (uint8_t)~src[i];
    const uint32_t t0 = millis();
    SharedSPILock bus;
    parkSpiCs();
    g_epd.epd2.writeImageToPrevious(prev, 0, y, EPD_WIDTH, h, true);
    g_epd.epd2.writeImage(src, 0, y, EPD_WIDTH, h, true);
    g_epd.epd2.refresh(0, y, EPD_WIDTH, h);
    g_epd.epd2.writeImageAgain(src, 0, y, EPD_WIDTH, h, true);
    memcpy(shadow_ + (size_t)y * kRowBytes, src, n);
    if (memcmp(framebuffer_, shadow_, kFbBytes) == 0) dirty_ = false;
    partialCount_++;
    lastRefreshMs_ = millis() - t0;
    totalRefreshMs_ += lastRefreshMs_;
    Serial.printf("[EINK] re-ink rows %d-%d %ums\n", (int)y, (int)(y + h - 1), (unsigned)lastRefreshMs_);
}

void DisplayEink::powerOff() {
    if (!ready_) return;
    SharedSPILock bus;
    parkSpiCs();
    g_epd.epd2.powerOff();         // no-op when already off
}

void DisplayEink::hibernate() {
    if (!ready_) return;
    SharedSPILock bus;
    parkSpiCs();
    g_epd.epd2.hibernate();
}

void DisplayEink::refreshIfDirty(int maxBands) {
    if (!dirty_) return;
    partialRefresh(0, 0, EPD_WIDTH, EPD_HEIGHT, maxBands);
}
