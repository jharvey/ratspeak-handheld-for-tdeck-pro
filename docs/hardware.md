# LilyGO T-Deck Pro: hardware notes

What the code in `lib/TDeckPro` relies on, measured on v1.1 boards (schematic 25-09-15).
The pin numbers are in [`TDeckProPins.h`](../lib/TDeckPro/src/TDeckProPins.h).

## The parts

| Part | Chip | Bus | Notes |
|---|---|---|---|
| Processor | ESP32-S3, 240 MHz, 16 MB flash, 8 MB QSPI PSRAM | | USB Serial/JTAG for the console and flashing |
| Screen | GDEQ031T10 e-ink, 240 x 320, black / white | SPI (shared) | keeps its image without power; front light on GPIO 45 |
| LoRa radio | Semtech SX1262, TCXO, DC-DC, up to +22 dBm | SPI (shared) | own power switch (GPIO 46); DIO2 drives the RF switch |
| SD card | microSD, FAT32 | SPI (shared) | |
| Keyboard | TCA8418 matrix controller, 4 x 10 keys | I2C 0x34 | interrupt on GPIO 15, backlight GPIO 42 |
| Touch | CST328 | I2C 0x1A | interrupt GPIO 12, reset GPIO 38 |
| Battery gauge | TI BQ27220 | I2C 0x55 | state of charge, current, capacity |
| Charger | TI BQ25896 | I2C 0x6B | charge voltage / current, input on / off |
| GPS | u-blox MIA-M10Q | UART 38400 | own power switch (GPIO 39), PPS on GPIO 1 |
| Audio (voice variant) | PCM5102A DAC + PDM microphone | I2S | |
| Vibration motor | | GPIO 2 | |

## One SPI bus, three devices

The e-ink panel, the radio and the SD card share SCK 36 / MOSI 33 / MISO 47 with their own
chip selects (34, 3, 48). Two rules keep them from talking over each other:

1. Every chip select is driven high (idle) before the bus is used (`tdeckpro::beginBoard()`).
2. Whoever uses the bus holds a `SharedSPILock` for the whole transaction. The lock is
   recursive, so a refresh that calls back into code using the bus does not deadlock.

## Power rails and back-powering

The 1.8 V rail, the radio, the GPS and the optional modem each have a switch (a GPIO, high =
on). A module whose rail is off must not have its signal lines driven high: it powers itself
through them. Measured: an unpowered GPS fed through its RX line drew +18 mA; SPI lines driven
into an unpowered SX1262 drew +20 mA. So before switching a rail off, stop the UART / SPI use,
drive output lines low and make input lines inputs (`tdeckpro::setGpsPower(false)` does this
for the GPS).

## The e-ink panel

- A **partial refresh** takes about 0.7 s and sends only the rows that changed
  (`DisplayEink::partialRefresh`). A **full refresh** (about 1 s, the black / white flash)
  clears ghosting; `fullRefreshDeep()` (about 3 s) gives the deepest black for a screen that
  stays up without power.
- Text that stays on the panel through many partial refreshes fades to grey, because a partial
  refresh only drives pixels that change. Partial mode 2 (the default: the whole panel takes
  part in each update) and `reinkRefresh()` keep it black.
- The panel's charge pump stays on after a refresh unless switched off: call `powerOff()`
  before sleeping.

## Keyboard

The TCA8418 scans the 4 x 10 matrix by itself and keeps up to 10 key events (down and up) in
a FIFO, so keys typed while the panel refreshes are not lost as long as they are read
afterwards. Its interrupt line (GPIO 15) stays low until the interrupt is acknowledged
(`clearInterrupt()`), which matters when the line is a light-sleep wake-up source. The
bottom row is Shift, MIC, Space, SYM, Shift; the second legends on the keys (`symbolFor()`)
are typed with SYM held, and MIC with SYM types 0.

## Battery gauge and charger

- The gauge (BQ27220) gives good voltage and current on every unit, but its state of charge
  depends on how it was set up at the factory: units come with a 1500 mAh or a 3000 mAh
  setup for the same ~1450 mAh cell. A 3000 mAh setup shows 30..70 % on a full battery.
- Even with the right setup the charger usually ends the charge before the gauge calls the
  battery full, so the gauge's own percentage tops out at 85..95 %. RatSpeak learns the raw
  value at a real end of charge on each unit and scales by it.
- The charger (BQ25896) resets every register to its default (4.208 V, ~2 A) when its I2C
  watchdog (40 s) runs out, which happens in light sleep or with the ESP32 off. Set the
  charge voltage and current, then switch the watchdog off (`setWatchdog(0)`) to keep them.
- Charge voltage sets how full the battery gets: 4.208 V = full, about 4.048 V = about 90 %,
  3.856 V (the chip's lowest) = about 75 %. Measured at rest after the charge on four units.
