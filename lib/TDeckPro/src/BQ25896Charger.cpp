#include "BQ25896Charger.h"
#include "TDeckProPins.h"

namespace tdeckpro {

// Registers used (datasheet SLUSBX9):
//   REG00 bit 7 EN_HIZ                     REG03 bit 6 WD_RST
//   REG04 bits 6:0 ICHG, 64 mA steps       REG06 bits 7:2 VREG, 3.840 V + 16 mV steps
//   REG07 bits 5:4 WATCHDOG (0 off, 1 40 s, 2 80 s, 3 160 s)
//   REG0B VBUS_STAT 7:5, CHRG_STAT 4:3, PG_STAT 2      REG0C faults

bool BQ25896Charger::begin() {
    wire_.beginTransmission(TDP_CHARGER_ADDR);
    return wire_.endTransmission() == 0;
}

int BQ25896Charger::readReg(uint8_t reg) {
    wire_.beginTransmission(TDP_CHARGER_ADDR);
    wire_.write(reg);
    if (wire_.endTransmission(false) != 0) return -1;
    if (wire_.requestFrom((int)TDP_CHARGER_ADDR, 1) != 1) return -1;
    return wire_.read();
}

bool BQ25896Charger::writeReg(uint8_t reg, uint8_t val) {
    wire_.beginTransmission(TDP_CHARGER_ADDR);
    wire_.write(reg);
    wire_.write(val);
    return wire_.endTransmission() == 0;
}

bool BQ25896Charger::updateReg(uint8_t reg, uint8_t mask, uint8_t val) {
    const int r = readReg(reg);
    if (r < 0) return false;
    return writeReg(reg, (uint8_t)((r & ~mask) | (val & mask)));
}

bool BQ25896Charger::readStatus(ChargerStatus& out) {
    const int r = readReg(0x0B);
    if (r < 0) return false;
    out.vbusType = (r >> 5) & 0x07;
    out.state = (ChargeState)((r >> 3) & 0x03);
    out.powerGood = (r & 0x04) != 0;
    const int f = readReg(0x0C);
    out.faults = f < 0 ? 0 : (uint8_t)f;
    return true;
}

bool BQ25896Charger::setChargeVoltage(uint16_t mV) {
    if (mV < 3840) mV = 3840;
    uint16_t n = (mV - 3840) / 16;
    if (n > 48) n = 48;                                 // 4.608 V, the chip's top
    return updateReg(0x06, 0xFC, (uint8_t)(n << 2));
}

uint16_t BQ25896Charger::chargeVoltage() {
    const int r = readReg(0x06);
    return r < 0 ? 0 : (uint16_t)(3840 + 16 * (r >> 2));
}

bool BQ25896Charger::setChargeCurrent(uint16_t mA) {
    uint16_t n = mA / 64;
    if (n > 47) n = 47;                                 // 3.008 A
    return updateReg(0x04, 0x7F, (uint8_t)n);
}

uint16_t BQ25896Charger::chargeCurrent() {
    const int r = readReg(0x04);
    return r < 0 ? 0xFFFF : (uint16_t)(64 * (r & 0x7F));
}

bool BQ25896Charger::setInputOff(bool off) { return updateReg(0x00, 0x80, off ? 0x80 : 0x00); }

bool BQ25896Charger::inputOff() {
    const int r = readReg(0x00);
    return r >= 0 && (r & 0x80);
}

bool BQ25896Charger::setWatchdog(uint8_t s) {
    const uint8_t code = s == 0 ? 0 : s <= 40 ? 1 : s <= 80 ? 2 : 3;
    return updateReg(0x07, 0x30, (uint8_t)(code << 4));
}

bool BQ25896Charger::kickWatchdog() { return updateReg(0x03, 0x40, 0x40); }

}  // namespace tdeckpro
