#pragma once
// The T-Deck Pro keyboard: a TCA8418 matrix controller (I2C 0x34, 4 rows x 10 columns,
// interrupt on GPIO 15) plus the key backlight on GPIO 42.
//
// Two levels, use either:
//   readRaw()  every key going down or up, as row / column / key name (no typing logic);
//   read()     typed text: letters with Shift and Caps Lock (double Shift), the SYM layer with
//              the legends printed on the keys, Backspace, Enter, Space. Modifier keys alone
//              give no event, except MIC (see KeyEvent::mic).
// tdeckpro::beginBoard() must have started Wire first.

#include <Arduino.h>
#include <Wire.h>

namespace tdeckpro {

// Key names for the keys that are not characters.
enum : char {
    KEY_NONE = 0, KEY_BACKSPACE = '\b', KEY_ENTER = '\n', KEY_SPACE = ' ',
    KEY_ALT = (char)0x80, KEY_SYM = (char)0x81, KEY_MIC = (char)0x82,
    KEY_LSHIFT = (char)0x83, KEY_RSHIFT = (char)0x84,
};

struct RawKey {
    uint8_t row = 0, col = 0;   // matrix position (row 0 = Q..P, row 3 = the bottom row)
    bool pressed = false;       // true = went down, false = came up
    char key = KEY_NONE;        // lower-case letter, '$', or one of the KEY_ names
};

struct KeyEvent {
    char ch = 0;                // the character typed ('\b', '\n', ' ' included); 0 = none
    bool shift = false, alt = false, sym = false;   // modifiers held at the time
    bool mic = false;           // the MIC key alone (ch = 0); MIC with SYM held types '0'
};

class TDeckProKeyboard {
public:
    explicit TDeckProKeyboard(TwoWire& wire = Wire) : wire_(wire) {}

    bool begin();                       // false: the chip does not answer
    uint8_t pending();                  // events waiting in the chip's FIFO (0..10)
    bool readRaw(RawKey& out);          // false: nothing waiting
    bool read(KeyEvent& out);           // false: nothing typed (modifier changes are consumed)
    void discardPending();              // drop everything in the FIFO
    // Acknowledge the interrupt so INT (GPIO 15, active low) goes high again until the next
    // key. Needed before light sleep when INT is the wake-up source.
    void clearInterrupt();

    bool capsLock() const { return caps_; }
    void setCapsLock(bool on) { caps_ = on; }

    // Key backlight, 0..100 % (LEDC PWM on GPIO 42; channel 6 unless changed before begin()).
    void setBacklight(uint8_t percent);
    void setBacklightChannel(uint8_t ch) { ledcCh_ = ch; }

    static char symbolFor(char key);    // the SYM legend printed on a key ('q' -> '#', ...)

private:
    bool writeReg(uint8_t reg, uint8_t val);
    int readReg(uint8_t reg);           // -1 = no answer

    TwoWire& wire_;
    bool shift_ = false, alt_ = false, sym_ = false;
    bool caps_ = false;
    uint32_t lastShiftMs_ = 0;
    uint8_t ledcCh_ = 6;
    bool ledcReady_ = false;
};

}  // namespace tdeckpro
