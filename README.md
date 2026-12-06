# RatSpeak for the LilyGO T-Deck Pro (v2 repository)

This is the clean, step-by-step home of the RatSpeak firmware for the
[LilyGO T-Deck Pro](https://lilygo.cc/): encrypted text messaging over LoRa
([Reticulum](https://reticulum.network/) / LXMF), offline maps and location sharing on a
pocket radio with a keyboard and an e-ink screen. No phone, no internet, no account.

The firmware is moving here from
[ratspeak-handheld-for-tdeck-pro](https://github.com/jharvey/ratspeak-handheld-for-tdeck-pro)
in layers, lowest first, so each piece can be read, built and copied on its own. If you only
need to drive the T-Deck Pro's screen, keyboard or radio in your own project, take the layer
you need from `lib/TDeckPro` and leave the rest.

## Where it stands

| Step | What | Status |
|---|---|---|
| 1 | Pin map, board power-up, shared SPI bus, **e-ink display driver**, LVGL port | **here** |
| 2 | Keyboard, touch, battery gauge and charger, side button, vibration, lights | **here** |
| 3 | LoRa radio (SX1262), GPS, SD card | next |
| 4 | The RatSpeak application (messaging, maps, settings) | planned |

Until step 4, the complete firmware (beta, in daily use on several radios) is in the original
repository.

## What is in here

```
lib/TDeckPro/            the hardware layer, a PlatformIO library
  src/TDeckProPins.h       what is wired where (v1.1 board)
  src/TDeckProBoard.*      power rails, chip selects, I2C / SPI start-up
  src/SharedSPIBus.*       one lock for the bus the screen, radio and SD card share
  src/DisplayEink.*        the 240 x 320 e-ink panel: frame buffer, partial / full refresh
  src/LvglPort.*           LVGL 8.3 on that panel (optional)
  src/TDeckProKeyboard.*   TCA8418 keyboard: raw key events or typed text, SYM layer, key light
  src/TDeckProTouch.*      CST328 touch panel, in screen pixels
  src/BQ27220Gauge.*       battery gauge: voltage, current, state of charge, capacity
  src/BQ25896Charger.*     charger: status, charge voltage / current, input off, watchdog
  src/TDeckProControls.*   top side button, vibration motor, front light
examples/display_hello/  draws on the panel, then LVGL text with partial refreshes
examples/input_power/    shows typed text, touches, battery and charger readings
include/lv_conf.h        LVGL settings for the examples
docs/hardware.md         the parts, the buses, power rails, e-ink behaviour
```

## Build and try it

You need [PlatformIO](https://platformio.org/) (VS Code extension or `pip install platformio`).

```sh
pio run -e display_hello                                  # build
pio run -e display_hello -t upload --upload-port COM5     # flash (your port)
pio device monitor -b 115200                              # watch the log
```

Flashing an example replaces the firmware on the radio. To go back to RatSpeak, flash its
release image again (see the original repository).

## Use the hardware layer in your own project

Copy `lib/TDeckPro` into your project's `lib/` folder (it pulls in GxEPD2 and LVGL), then:

```cpp
#include "TDeckProBoard.h"
#include "DisplayEink.h"

DisplayEink display;

void setup() {
    tdeckpro::beginBoard();          // rails on, chip selects parked, I2C + SPI started
    display.begin();
    display.fillScreen(false);
    display.setPixel(10, 10, true);  // 1 = black
    display.fullRefresh();
}
```

`DisplayEink` works without LVGL; add `LvglPort` when you want widgets and fonts.

The input and power parts need only `beginBoard()` (it starts I2C) and do not depend on the
display:

```cpp
#include "TDeckProKeyboard.h"
#include "BQ27220Gauge.h"

tdeckpro::TDeckProKeyboard keyboard;
tdeckpro::BQ27220Gauge gauge;

// in setup():  tdeckpro::beginBoard(); keyboard.begin(); gauge.begin();
// in loop():
tdeckpro::KeyEvent k;
while (keyboard.read(k)) Serial.print(k.ch);
tdeckpro::GaugeReading g;
if (gauge.read(g)) Serial.printf("%u mV %+d mA
", g.mV, g.mA);
```

Read the notes at the top of `BQ27220Gauge.h` and `BQ25896Charger.h` before trusting the
battery percentage or changing charger settings: units differ, and the charger resets its
settings after 40 s without a word from the ESP32 unless its watchdog is switched off.

## License

[AGPL-3.0-or-later](LICENSE). Libraries and fonts keep their own licenses:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
