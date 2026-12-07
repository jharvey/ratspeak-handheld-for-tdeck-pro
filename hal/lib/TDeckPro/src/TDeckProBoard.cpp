#include "TDeckProBoard.h"
#include <SPI.h>
#include <Wire.h>
#include <driver/gpio.h>
#include "SharedSPIBus.h"

namespace tdeckpro {

void beginBoard(const BoardOptions& opt) {
    // A pad hold left by other firmware (a deep-sleep test, say) survives resets on the RTC pins
    // and would keep LoRa CS / RST low: release the holds on every pin driven here.
    static const int kPins[] = {TDP_LORA_CS, TDP_LORA_RST, TDP_LORA_IRQ, TDP_LORA_BUSY, TDP_EN_LORA, TDP_EN_GPS,
                                TDP_GPS_TX, TDP_GPS_RX, TDP_EN_MODEM, TDP_EN_1V8, TDP_FRONTLIGHT,
                                TDP_KEYBOARD_LED, TDP_MOTOR, TDP_EPD_CS, TDP_SD_CS};
    for (int p : kPins) gpio_hold_dis((gpio_num_t)p);
    gpio_deep_sleep_hold_dis();

    pinMode(TDP_EN_1V8, OUTPUT);
    digitalWrite(TDP_EN_1V8, HIGH);
    pinMode(TDP_EN_LORA, OUTPUT);
    digitalWrite(TDP_EN_LORA, opt.lora ? HIGH : LOW);
    pinMode(TDP_EN_MODEM, OUTPUT);
    digitalWrite(TDP_EN_MODEM, LOW);
    setGpsPower(opt.gps);
    delay(30);

    // Nothing on the shared SPI bus may answer before it is addressed.
    for (int cs : {TDP_EPD_CS, TDP_LORA_CS, TDP_SD_CS}) {
        pinMode(cs, OUTPUT);
        digitalWrite(cs, HIGH);
    }

    for (int p : {TDP_FRONTLIGHT, TDP_KEYBOARD_LED, TDP_MOTOR}) {
        pinMode(p, OUTPUT);
        digitalWrite(p, LOW);
    }

    // Touch reset (on v1.1 the same pin as the 1.8 V enable: a short low pulse, as the
    // vendor firmware does).
    pinMode(TDP_TOUCH_RST, OUTPUT);
    digitalWrite(TDP_TOUCH_RST, LOW);
    delay(10);
    digitalWrite(TDP_TOUCH_RST, HIGH);
    delay(50);
    pinMode(TDP_TOUCH_INT, INPUT_PULLUP);
    pinMode(TDP_KB_INT, INPUT_PULLUP);
    pinMode(TDP_BOOT_BUTTON, INPUT_PULLUP);

    Wire.begin(TDP_I2C_SDA, TDP_I2C_SCL);
    Wire.setClock(TDP_I2C_HZ);
    initializeSharedSPIBus();
    SPI.begin(TDP_SPI_SCK, TDP_SPI_MISO, TDP_SPI_MOSI);
}

void setGpsPower(bool on) {
    pinMode(TDP_EN_GPS, OUTPUT);
    if (on) {
        digitalWrite(TDP_EN_GPS, HIGH);
        return;
    }
    // Rail off: no line may stay high into the unpowered module (it powers itself through RX).
    pinMode(TDP_GPS_TX, OUTPUT);
    digitalWrite(TDP_GPS_TX, LOW);
    pinMode(TDP_GPS_RX, INPUT);
    digitalWrite(TDP_EN_GPS, LOW);
}

}  // namespace tdeckpro
