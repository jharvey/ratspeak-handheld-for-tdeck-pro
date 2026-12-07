#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <esp_system.h>

#if !defined(SIMULATOR)
#include <bootloader_random.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>
#if __has_include(<esp_bt.h>)
#include <esp_bt.h>
#define RS_ENTROPY_HAVE_BT 1
#endif
#endif

// Platform entropy for the FFI: esp_random() is the hardware TRNG (RF
// subsystem enabled on all three boards). The Rust side generates no
// randomness — every key/iv/tag/seed is caller-supplied through this helper.
// Never use fixed values on-device; fixed entropy is vectors-only.
namespace RustEntropy {

inline void fill(uint8_t* buf, size_t len) {
    size_t i = 0;
    while (i + 4 <= len) {
        uint32_t r = esp_random();
        memcpy(buf + i, &r, 4);
        i += 4;
    }
    if (i < len) {
        uint32_t r = esp_random();
        memcpy(buf + i, &r, len - i);
    }
}

// For keys that last (a new identity). esp_random() is a true random source only while WiFi or
// Bluetooth runs, or while the SAR ADC noise source is on (bootloader_random_enable); otherwise
// its output is only pseudo-random. A new radio makes its identity at the first start, before
// WiFi is ever set up. So: with the radio part off, the ADC noise source is switched on for the
// time of the reading (it must not be on while WiFi / BT run, or while an ADC is read: only
// called for a new identity, a rare moment), 512 bytes are read and the result is SHA-256 of
// that pool with a counter (no single weak word decides a key).
inline void fillStrong(uint8_t* buf, size_t len) {
#if defined(SIMULATOR)
    fill(buf, len);
#else
    bool rf = false;
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_NULL) rf = true;
#if defined(RS_ENTROPY_HAVE_BT)
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) rf = true;
#endif
    if (!rf) bootloader_random_enable();
    uint8_t pool[512 + 8];
    fill(pool, 512);
    const int64_t us = esp_timer_get_time();
    memcpy(pool + 512, &us, 8);
    if (!rf) bootloader_random_disable();
    for (uint32_t block = 0, done = 0; done < len; block++) {
        uint8_t out[32];
        mbedtls_sha256_context c;
        mbedtls_sha256_init(&c);
        mbedtls_sha256_starts_ret(&c, 0);
        mbedtls_sha256_update_ret(&c, (const uint8_t*)&block, sizeof(block));
        mbedtls_sha256_update_ret(&c, pool, sizeof(pool));
        mbedtls_sha256_finish_ret(&c, out);
        mbedtls_sha256_free(&c);
        const size_t n = len - done < 32 ? len - done : 32;
        memcpy(buf + done, out, n);
        memset(out, 0, sizeof(out));
        done += n;
    }
    memset(pool, 0, sizeof(pool));
#endif
}

}  // namespace RustEntropy
