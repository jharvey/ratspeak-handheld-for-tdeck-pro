#include "TDeckProTouch.h"
#include "TDeckProPins.h"

namespace tdeckpro {

bool TDeckProTouch::begin() {
    pinMode(TDP_TOUCH_INT, INPUT_PULLUP);
    wire_.beginTransmission(TDP_TOUCH_ADDR);
    return wire_.endTransmission() == 0;
}

bool TDeckProTouch::touched(uint32_t gapMs) {
    const int v = digitalRead(TDP_TOUCH_INT);
    const bool edge = lastInt_ == HIGH && v == LOW;
    lastInt_ = v;
    if (!edge || millis() - lastMs_ < gapMs) return false;
    lastMs_ = millis();
    return true;
}

bool TDeckProTouch::read(int16_t& x, int16_t& y) {
    // Register 0xD000: finger 1. Byte 0 low nibble 6 = finger down; x and y are 12 bits,
    // high 8 bits in bytes 1 and 2, low 4 bits packed in byte 3.
    wire_.beginTransmission(TDP_TOUCH_ADDR);
    wire_.write((uint8_t)0xD0);
    wire_.write((uint8_t)0x00);
    if (wire_.endTransmission(false) != 0) return false;
    if (wire_.requestFrom((int)TDP_TOUCH_ADDR, 7) < 5) return false;
    const uint8_t d0 = wire_.read(), d1 = wire_.read(), d2 = wire_.read(), d3 = wire_.read();
    while (wire_.available()) (void)wire_.read();
    if ((d0 & 0x0F) != 0x06) return false;
    x = (int16_t)((d1 << 4) | (d3 >> 4));
    y = (int16_t)((d2 << 4) | (d3 & 0x0F));
    return true;
}

}  // namespace tdeckpro
