#pragma once
// The T-Deck Pro battery gauge: TI BQ27220 (I2C 0x55). Read-only use of its standard commands.
//
// What to know on this board (measured on several units):
//  - Units leave the factory with the gauge set up for different batteries: some for 1500 mAh
//    (the fitted cell is ~1450 mAh nominal), some for 3000 mAh. A 3000 mAh setup shows a
//    full-charge capacity of 2500+ and a state of charge that is far off (30..70 % when full).
//  - Even when set up right, the charger usually ends the charge before the gauge sees the
//    taper it needs to call the battery full, so the state of charge tops out at ~85..95 %.
//    Learn the raw value at a real charge-done and scale by it (the RatSpeak app does this).
//  - Voltage and current are always good; trust them over stateOfCharge for decisions.

#include <Arduino.h>
#include <Wire.h>

namespace tdeckpro {

struct GaugeReading {
    uint16_t mV = 0;              // battery voltage
    int16_t mA = 0;               // average current: + charging, - discharging
    uint8_t soc = 0;              // state of charge as the gauge reports it, 0..100 (see above)
    uint16_t remainingMah = 0;
    uint16_t fullMah = 0;         // full-charge capacity the gauge believes in
    uint16_t timeToEmptyMin = 0xFFFF;   // 0xFFFF = not discharging
    float tempC = 0;              // gauge temperature (on the board, near the cell)
    uint16_t flags = 0;           // BatteryStatus; bit 0 DSG = discharging
    bool discharging() const { return flags & 0x0001; }
};

class BQ27220Gauge {
public:
    explicit BQ27220Gauge(TwoWire& wire = Wire) : wire_(wire) {}

    bool begin();                           // false: the gauge does not answer
    bool read(GaugeReading& out);           // false: no valid voltage (gauge absent or busy)
    bool readU16(uint8_t cmd, uint16_t& out);   // any standard command (two bytes, little-endian)

    // Standard command codes.
    enum : uint8_t {
        TEMPERATURE = 0x06, VOLTAGE = 0x08, BATTERY_STATUS = 0x0A, CURRENT = 0x0C,
        REMAINING_CAPACITY = 0x10, FULL_CHARGE_CAPACITY = 0x12, AVERAGE_CURRENT = 0x14,
        TIME_TO_EMPTY = 0x16, STATE_OF_CHARGE = 0x2C, DESIGN_CAPACITY = 0x3C,
    };

private:
    TwoWire& wire_;
};

}  // namespace tdeckpro
