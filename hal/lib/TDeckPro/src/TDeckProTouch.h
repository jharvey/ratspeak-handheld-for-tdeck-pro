#pragma once
// The T-Deck Pro touch panel: a CST328 controller (I2C 0x1A, interrupt GPIO 12 active low,
// reset GPIO 38, shared with the 1.8 V enable on v1.1). Coordinates come out in screen pixels,
// 0..239 across and 0..319 down, the same way up as DisplayEink.
// tdeckpro::beginBoard() resets the controller and starts Wire.

#include <Arduino.h>
#include <Wire.h>

namespace tdeckpro {

class TDeckProTouch {
public:
    explicit TDeckProTouch(TwoWire& wire = Wire) : wire_(wire) {}

    bool begin();                          // false: the controller does not answer
    // A new touch: INT went low since the last call (and at least gapMs after the previous
    // touch, so one tap is one touch). Read its position with read().
    bool touched(uint32_t gapMs = 350);
    // The first finger's position; false when no finger is down or the bus fails.
    bool read(int16_t& x, int16_t& y);

private:
    TwoWire& wire_;
    int lastInt_ = HIGH;
    uint32_t lastMs_ = 0;
};

}  // namespace tdeckpro
