#include "TDeckProKeyboard.h"
#include "TDeckProPins.h"

namespace tdeckpro {

// TCA8418 registers (datasheet SCPS215).
static constexpr uint8_t REG_CFG = 0x01, REG_INT_STAT = 0x02, REG_KEY_LCK_EC = 0x03, REG_KEY_EVENT_A = 0x04;
static constexpr uint8_t REG_GPIO_INT_STAT1 = 0x11, REG_GPIO_INT_EN1 = 0x1A, REG_KP_GPIO1 = 0x1D;
static constexpr uint8_t REG_GPI_EM1 = 0x20;

// The matrix as wired: event code - 1 = row x 10 + col. Measured key by key on real units.
static const char kMap[4][10] = {
    {'p', 'o', 'i', 'u', 'y', 't', 'r', 'e', 'w', 'q'},
    {KEY_BACKSPACE, 'l', 'k', 'j', 'h', 'g', 'f', 'd', 's', 'a'},
    {KEY_ENTER, '$', 'm', 'n', 'b', 'v', 'c', 'x', 'z', KEY_ALT},
    {KEY_RSHIFT, KEY_SYM, KEY_SPACE, KEY_MIC, KEY_LSHIFT, 0, 0, 0, 0, 0},
};

static constexpr uint32_t kShiftDoubleTapMs = 400;

char TDeckProKeyboard::symbolFor(char k) {
    switch (k) {
        case 'q': return '#';  case 'w': return '1';  case 'e': return '2';  case 'r': return '3';
        case 't': return '(';  case 'y': return ')';  case 'u': return '-';  case 'i': return '_';
        case 'o': return '+';  case 'p': return '@';
        case 'a': return '*';  case 's': return '4';  case 'd': return '5';  case 'f': return '6';
        case 'g': return '/';  case 'h': return ':';  case 'j': return ';';  case 'k': return '\'';
        case 'l': return '"';
        case 'z': return '7';  case 'x': return '8';  case 'c': return '9';  case 'v': return '?';
        case 'b': return '!';  case 'n': return '\''; case 'm': return '`';
        default:  return k;
    }
}

bool TDeckProKeyboard::writeReg(uint8_t reg, uint8_t val) {
    wire_.beginTransmission(TDP_KB_ADDR);
    wire_.write(reg);
    wire_.write(val);
    return wire_.endTransmission() == 0;
}

int TDeckProKeyboard::readReg(uint8_t reg) {
    wire_.beginTransmission(TDP_KB_ADDR);
    wire_.write(reg);
    if (wire_.endTransmission(false) != 0) return -1;
    if (wire_.requestFrom((int)TDP_KB_ADDR, 1) != 1) return -1;
    return wire_.read();
}

bool TDeckProKeyboard::begin() {
    wire_.beginTransmission(TDP_KB_ADDR);
    if (wire_.endTransmission() != 0) return false;

    // Rows 0..3 and columns 0..9 are keypad lines, nothing is a GPIO.
    writeReg(REG_KP_GPIO1, 0x0F);
    writeReg(REG_KP_GPIO1 + 1, 0xFF);
    writeReg(REG_KP_GPIO1 + 2, 0x03);
    for (uint8_t i = 0; i < 3; i++) {
        writeReg(REG_GPIO_INT_EN1 + i, 0x00);
        writeReg(REG_GPI_EM1 + i, 0x00);
    }
    // INT_CFG (INT pulses again while events remain), overflow and key-event interrupts on.
    writeReg(REG_CFG, 0x19);
    discardPending();

    pinMode(TDP_KEYBOARD_LED, OUTPUT);
    digitalWrite(TDP_KEYBOARD_LED, LOW);
    ledcSetup(ledcCh_, 5000, 8);                // Arduino-ESP32 2.0.x API
    ledcAttachPin(TDP_KEYBOARD_LED, ledcCh_);
    ledcWrite(ledcCh_, 0);
    ledcReady_ = true;
    return true;
}

uint8_t TDeckProKeyboard::pending() {
    const int r = readReg(REG_KEY_LCK_EC);
    return r < 0 ? 0 : (uint8_t)(r & 0x0F);
}

bool TDeckProKeyboard::readRaw(RawKey& out) {
    while (pending()) {
        const int raw = readReg(REG_KEY_EVENT_A);
        if (raw <= 0) return false;
        const uint8_t code = raw & 0x7F;        // bit 7: 1 = down, 0 = up
        if (code < 1 || code > 40) continue;    // 41+ are GPI events: not keys
        out.row = (code - 1) / 10;
        out.col = (code - 1) % 10;
        out.pressed = (raw & 0x80) != 0;
        out.key = kMap[out.row][out.col];
        if (out.key == KEY_NONE) continue;
        return true;
    }
    return false;
}

bool TDeckProKeyboard::read(KeyEvent& out) {
    RawKey k;
    while (readRaw(k)) {
        switch (k.key) {
            case KEY_LSHIFT:
            case KEY_RSHIFT:
                if (k.pressed) {
                    const uint32_t now = millis();
                    if (lastShiftMs_ && now - lastShiftMs_ <= kShiftDoubleTapMs) { caps_ = !caps_; lastShiftMs_ = 0; }
                    else lastShiftMs_ = now;
                }
                shift_ = k.pressed;
                continue;
            case KEY_ALT: alt_ = k.pressed; continue;
            case KEY_SYM: sym_ = k.pressed; continue;
            default: break;
        }
        if (!k.pressed) continue;               // characters are typed on the way down
        out = KeyEvent();
        out.shift = shift_;
        out.alt = alt_;
        out.sym = sym_;
        if (k.key == KEY_MIC) {
            if (sym_) out.ch = '0';             // printed on the MIC key
            else out.mic = true;
            return true;
        }
        char c = k.key;
        if (sym_) c = symbolFor(c);
        else if (c >= 'a' && c <= 'z' && (caps_ != shift_)) c = (char)(c - 'a' + 'A');
        out.ch = c;
        return true;
    }
    return false;
}

void TDeckProKeyboard::discardPending() {
    for (int i = 0; i < 16 && pending(); i++) (void)readReg(REG_KEY_EVENT_A);
    for (uint8_t i = 0; i < 3; i++) (void)readReg(REG_GPIO_INT_STAT1 + i);
    clearInterrupt();
}

void TDeckProKeyboard::clearInterrupt() {
    writeReg(REG_INT_STAT, 0x1F);               // write 1 to clear every interrupt bit
}

void TDeckProKeyboard::setBacklight(uint8_t percent) {
    if (!ledcReady_) return;
    if (percent > 100) percent = 100;
    ledcWrite(ledcCh_, (uint32_t)percent * 255 / 100);
}

}  // namespace tdeckpro
