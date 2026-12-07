#pragma once
// LilyGO T-Deck Pro (v1.1, ESP32-S3, 16 MB flash, 8 MB QSPI PSRAM): what is wired where.
// Checked against the v1.1 schematic (25-09-15) and on real units. Hardware facts only;
// application settings live with the application.

// ---- Power switches (GPIO high = on) ---------------------------------------------------
#define TDP_EN_1V8        38   // 1.8 V rail (also shared with the touch reset, see below)
#define TDP_EN_LORA       46   // SX1262 radio supply
#define TDP_EN_GPS        39   // GPS module supply
#define TDP_EN_MODEM      41   // optional 4G modem (A7682E) supply; leave off without the module
#define TDP_MOTOR          2   // vibration motor
#define TDP_KEYBOARD_LED  42   // keyboard backlight
#define TDP_FRONTLIGHT    45   // e-ink front light (PWM); keep LOW when not wanted (~2 mA)

// Back-power rule (measured): never leave a signal line driven high into a module whose supply
// is switched off. An unpowered GPS fed through its RX pin drew +18 mA; SPI lines driven into an
// unpowered SX1262 drew +20 mA. Before switching a rail off: end the UART / SPI use, drive TX
// lines LOW and make RX lines inputs.

// ---- Shared SPI bus: e-ink, LoRa radio and SD card --------------------------------------
// One bus, three chip selects. Keep every CS high (idle) before any traffic, and hold
// SharedSPILock around each transaction when more than one task uses the bus.
#define TDP_SPI_SCK       36
#define TDP_SPI_MOSI      33
#define TDP_SPI_MISO      47

// ---- E-ink panel: GDEQ031T10, 240 x 320, black / white ------------------------------------
#define TDP_EPD_CS        34
#define TDP_EPD_DC        35
#define TDP_EPD_BUSY      37
#define TDP_EPD_RST       16
#define TDP_EPD_WIDTH    240
#define TDP_EPD_HEIGHT   320

// ---- LoRa radio: Semtech SX1262 -------------------------------------------------------------
#define TDP_LORA_CS        3
#define TDP_LORA_IRQ       5   // DIO1
#define TDP_LORA_RST       4
#define TDP_LORA_BUSY      6
#define TDP_LORA_TCXO_V    1.8f // TCXO on DIO3 (SetDIO3AsTCXOCtrl voltage code 0x02)
// DIO2 drives the RF switch; the DC-DC regulator is fitted; max output +22 dBm.

// ---- SD card (microSD, FAT32) on the shared SPI bus --------------------------------------
#define TDP_SD_CS         48

// ---- I2C bus: keyboard, touch, battery gauge, charger --------------------------------------
#define TDP_I2C_SDA       13
#define TDP_I2C_SCL       14
#define TDP_I2C_HZ    400000

#define TDP_KB_ADDR     0x34   // TCA8418 keyboard matrix controller (4 x 10 keys)
#define TDP_KB_INT        15
#define TDP_TOUCH_ADDR  0x1A   // CST328 touch controller
#define TDP_TOUCH_INT     12
#define TDP_TOUCH_RST     38   // shares the pin with TDP_EN_1V8 on v1.1
#define TDP_GAUGE_ADDR  0x55   // BQ27220 battery fuel gauge
#define TDP_CHARGER_ADDR 0x6B  // BQ25896 charger

// ---- GPS: u-blox MIA-M10Q on UART ---------------------------------------------------------
#define TDP_GPS_TX        43   // ESP32 TX -> GPS RX
#define TDP_GPS_RX        44   // ESP32 RX <- GPS TX
#define TDP_GPS_PPS        1
#define TDP_GPS_BAUD   38400

// ---- Audio (voice variant): PCM5102A DAC on I2S, PDM microphone -------------------------
#define TDP_I2S_BCK        7
#define TDP_I2S_DOUT       8
#define TDP_I2S_WS         9
#define TDP_MIC_DATA      17
#define TDP_MIC_CLK       18

// ---- Buttons ----------------------------------------------------------------------------
#define TDP_BOOT_BUTTON    0   // top side button (low = pressed)
