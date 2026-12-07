#include "BQ27220Gauge.h"
#include "TDeckProPins.h"

namespace tdeckpro {

bool BQ27220Gauge::begin() {
    wire_.beginTransmission(TDP_GAUGE_ADDR);
    return wire_.endTransmission() == 0;
}

bool BQ27220Gauge::readU16(uint8_t cmd, uint16_t& out) {
    wire_.beginTransmission(TDP_GAUGE_ADDR);
    wire_.write(cmd);
    if (wire_.endTransmission(false) != 0) return false;
    if (wire_.requestFrom((int)TDP_GAUGE_ADDR, 2) != 2) return false;
    out = (uint16_t)(wire_.read() | (wire_.read() << 8));
    return true;
}

bool BQ27220Gauge::read(GaugeReading& r) {
    uint16_t v = 0;
    if (!readU16(VOLTAGE, v) || v < 2500 || v > 4500) return false;
    r = GaugeReading();
    r.mV = v;
    if (readU16(AVERAGE_CURRENT, v)) r.mA = (int16_t)v;
    if (readU16(STATE_OF_CHARGE, v) && v <= 100) r.soc = (uint8_t)v;
    readU16(REMAINING_CAPACITY, r.remainingMah);
    readU16(FULL_CHARGE_CAPACITY, r.fullMah);
    readU16(TIME_TO_EMPTY, r.timeToEmptyMin);
    readU16(BATTERY_STATUS, r.flags);
    if (readU16(TEMPERATURE, v)) r.tempC = v / 10.0f - 273.15f;   // 0.1 K units
    return true;
}

}  // namespace tdeckpro
