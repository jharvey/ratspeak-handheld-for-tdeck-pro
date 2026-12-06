#pragma once
// The T-Deck Pro charger: TI BQ25896 (I2C 0x6B). Status, charge voltage and current, input
// on / off, and the chip's I2C watchdog.
//
// What to know on this board (measured on several units):
//  - The chip's own default charge current (~2 A, about 1.5 A in practice) is more than the
//    ~1450 mAh cell's capacity per hour. Half of it (~700 mA) is gentler on the cell.
//  - The I2C watchdog (40 s by default) puts EVERY register back to its default when the host
//    has not written for that long, which happens in light sleep or with the radio switched
//    off. A charge voltage or current you set is then lost. Switch the watchdog off
//    (setWatchdog(0)) after setting them, or keep it and kick it.
//  - Input off (setInputOff(true), the chip's HIZ) runs the radio from its battery with USB
//    plugged in, e.g. to measure a discharge. Keep the watchdog on (and kicked) while doing
//    that: if the ESP32 dies, the watchdog switches the input back on and the radio charges.

#include <Arduino.h>
#include <Wire.h>

namespace tdeckpro {

enum class ChargeState : uint8_t { NotCharging = 0, PreCharge = 1, FastCharge = 2, Done = 3, Unknown = 0xFF };

struct ChargerStatus {
    ChargeState state = ChargeState::Unknown;
    bool powerGood = false;     // a good input (USB) is present
    uint8_t vbusType = 0;       // REG0B VBUS_STAT: 0 none, 1 USB SDP, 2 adapter, ... 7 OTG
    uint8_t faults = 0;         // REG0C as read (cleared by reading)
};

class BQ25896Charger {
public:
    explicit BQ25896Charger(TwoWire& wire = Wire) : wire_(wire) {}

    bool begin();                                   // false: the charger does not answer
    bool readStatus(ChargerStatus& out);

    // Charge voltage, 3840..4608 mV in 16 mV steps (rounded down). 4208 mV is the chip's
    // default (full); ~4048 mV stops at about 90 %, 3856 mV (the lowest) at about 75 %.
    bool setChargeVoltage(uint16_t mV);
    uint16_t chargeVoltage();                       // 0 = no answer
    // Fast-charge current, 0..3008 mA in 64 mA steps (rounded down).
    bool setChargeCurrent(uint16_t mA);
    uint16_t chargeCurrent();                       // 0xFFFF = no answer

    bool setInputOff(bool off);                     // HIZ: run from the battery although USB is in
    bool inputOff();

    // Watchdog: 0 (off), 40, 80 or 160 s. kickWatchdog() starts the count again.
    bool setWatchdog(uint8_t seconds);
    bool kickWatchdog();

    int readReg(uint8_t reg);                       // -1 = no answer
    bool writeReg(uint8_t reg, uint8_t val);
    bool updateReg(uint8_t reg, uint8_t mask, uint8_t val);   // read, change the masked bits, write

private:
    TwoWire& wire_;
};

}  // namespace tdeckpro
