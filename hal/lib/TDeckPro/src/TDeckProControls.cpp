#include "TDeckProControls.h"
#include "TDeckProPins.h"

namespace tdeckpro {

static constexpr uint32_t kDebounceMs = 30;

void SideButton::begin() {
    pinMode(TDP_BOOT_BUTTON, INPUT_PULLUP);
    raw_ = down_ = digitalRead(TDP_BOOT_BUTTON) == LOW;
    holdDone_ = down_;                    // held at start-up (e.g. after flashing): no press
}

void SideButton::poll() {
    const bool raw = digitalRead(TDP_BOOT_BUTTON) == LOW;
    const uint32_t now = millis();
    if (raw != raw_) { raw_ = raw; changeAt_ = now; return; }
    if (raw != down_ && now - changeAt_ >= kDebounceMs) {
        down_ = raw;
        if (raw) { downAt_ = now; holdDone_ = false; }
        else if (!holdDone_) pressed_ = true;
    }
    if (down_ && !holdDone_ && holdMs_ && now - downAt_ >= holdMs_) { holdDone_ = true; held_ = true; }
}

bool SideButton::pressed() { const bool p = pressed_; pressed_ = false; return p; }
bool SideButton::held() { const bool h = held_; held_ = false; return h; }

void motor(bool on) {
    pinMode(TDP_MOTOR, OUTPUT);
    digitalWrite(TDP_MOTOR, on ? HIGH : LOW);
}

void vibrate(uint16_t ms) {
    motor(true);
    delay(ms);
    motor(false);
}

void setFrontLight(uint8_t percent, uint8_t ch) {
    static int attached = -1;
    if (percent == 0) {
        if (attached >= 0) { ledcDetachPin(TDP_FRONTLIGHT); attached = -1; }
        pinMode(TDP_FRONTLIGHT, OUTPUT);
        digitalWrite(TDP_FRONTLIGHT, LOW);
        return;
    }
    if (attached != ch) {
        ledcSetup(ch, 5000, 8);           // Arduino-ESP32 2.0.x API
        ledcAttachPin(TDP_FRONTLIGHT, ch);
        attached = ch;
    }
    ledcWrite(ch, (uint32_t)(percent > 100 ? 100 : percent) * 255 / 100);
}

}  // namespace tdeckpro
