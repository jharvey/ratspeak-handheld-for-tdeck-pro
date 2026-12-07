#pragma once
// The small things: the top side button (GPIO 0), the vibration motor (GPIO 2) and the e-ink
// front light (GPIO 45). The key backlight is in TDeckProKeyboard.

#include <Arduino.h>

namespace tdeckpro {

// The top side button, debounced, polled from loop(). A press counts when it is released;
// holding it past holdMs gives one held() instead (e.g. for an emergency or power-off action).
class SideButton {
public:
    explicit SideButton(uint32_t holdMs = 3000) : holdMs_(holdMs) {}
    void begin();
    void poll();                          // call often (every few ms to 50 ms)
    bool pressed();                       // a short press happened (clears itself)
    bool held();                          // the hold time was reached (clears itself)
    bool isDown() const { return down_; }

private:
    uint32_t holdMs_;
    bool raw_ = false, down_ = false, holdDone_ = false, pressed_ = false, held_ = false;
    uint32_t changeAt_ = 0, downAt_ = 0;
};

// Vibration motor. vibrate() blocks for ms; start / stop for longer patterns from loop().
void vibrate(uint16_t ms);
void motor(bool on);

// Front light, 0..100 % (LEDC PWM; channel 7 unless given); 0 drives the pin low, fully off
// (left high it draws ~2 mA). The RatSpeak app only ever keeps it off, so dimming by PWM is
// less tested than the rest of this library.
void setFrontLight(uint8_t percent, uint8_t ledcChannel = 7);

}  // namespace tdeckpro
