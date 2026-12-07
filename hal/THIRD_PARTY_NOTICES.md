# Third-party notices

The code in this repository is under the [GNU Affero General Public License v3.0 or later](LICENSE).
It is built with these libraries, fetched by PlatformIO at the versions pinned in
`platformio.ini`; each keeps its own license:

| Library | License | Used for |
|---|---|---|
| [GxEPD2](https://github.com/ZinggJM/GxEPD2) by Jean-Marc Zingg | GPL-3.0 | the e-ink panel controller |
| [Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library) and [BusIO](https://github.com/adafruit/Adafruit_BusIO) | BSD | needed by GxEPD2 |
| [LVGL](https://github.com/lvgl/lvgl) 8.3 | MIT | widgets and fonts (Montserrat, SIL OFL 1.1) |
| [Arduino-ESP32](https://github.com/espressif/arduino-esp32) / ESP-IDF | LGPL-2.1 / Apache-2.0 | the framework |

The hardware layer comes from the RatSpeak T-Deck Pro firmware
([ratspeak-handheld-for-tdeck-pro](https://github.com/jharvey/ratspeak-handheld-for-tdeck-pro)),
by the contributors listed there.
