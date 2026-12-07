// T-Deck Pro: keyboard, touch, battery gauge, charger, side button, motor and lights.
// The screen shows what you type, where you touch and the battery / charger readings
// (updated every 5 s, or at once after input).
//   type         text appears (Shift, double Shift = Caps Lock, SYM layer); Enter clears it
//   MIC          a full refresh of the screen
//   touch        the position is shown and the motor buzzes briefly
//   top button   press: key backlight on / off;  hold 2 s: front light on / off
// Serial monitor at 115200 logs every event.

#include <Arduino.h>
#include <lvgl.h>
#include <esp_heap_caps.h>
#include "TDeckProBoard.h"
#include "DisplayEink.h"
#include "LvglPort.h"
#include "TDeckProKeyboard.h"
#include "TDeckProTouch.h"
#include "BQ27220Gauge.h"
#include "BQ25896Charger.h"
#include "TDeckProControls.h"

using namespace tdeckpro;

static DisplayEink display;
static TDeckProKeyboard keyboard;
static TDeckProTouch touch;
static BQ27220Gauge gauge;
static BQ25896Charger charger;
static SideButton button(2000);

static lv_obj_t *textLbl, *touchLbl, *batLbl, *chgLbl, *lightLbl;
static String text;
static bool kbLight = false, frontLight = false;
static bool dirty = true;

static lv_obj_t* label(int y, const lv_font_t* font) {
    lv_obj_t* l = lv_label_create(lv_scr_act());
    lv_obj_set_width(l, 228);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_pos(l, 6, y);
    return l;
}

static void buildScreen() {
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_white(), 0);
    lv_obj_t* title = label(4, &lv_font_montserrat_16);
    lv_label_set_text(title, "Input and power");
    textLbl = label(40, &lv_font_montserrat_16);
    touchLbl = label(130, &lv_font_montserrat_12);
    batLbl = label(160, &lv_font_montserrat_12);
    chgLbl = label(230, &lv_font_montserrat_12);
    lightLbl = label(290, &lv_font_montserrat_12);
    lv_label_set_text(touchLbl, "Touch: -");
}

static const char* stateName(ChargeState s) {
    switch (s) {
        case ChargeState::NotCharging: return "not charging";
        case ChargeState::PreCharge:   return "pre-charge";
        case ChargeState::FastCharge:  return "charging";
        case ChargeState::Done:        return "done";
        default:                       return "?";
    }
}

static void updatePower() {
    GaugeReading g;
    if (gauge.read(g)) {
        lv_label_set_text_fmt(batLbl, "Battery %u.%03u V  %+d mA\nGauge %u %%  %u / %u mAh\n%d C%s",
                              g.mV / 1000, g.mV % 1000, g.mA, g.soc, g.remainingMah, g.fullMah,
                              (int)g.tempC, g.fullMah >= 2500 ? "  (gauge set for 3000 mAh)" : "");
        Serial.printf("[gauge] %u mV %+d mA soc %u %% rem %u full %u mAh %.1f C flags 0x%04x\n", g.mV, g.mA,
                      g.soc, g.remainingMah, g.fullMah, g.tempC, g.flags);
    } else {
        lv_label_set_text(batLbl, "Battery gauge: no answer");
    }
    ChargerStatus c;
    if (charger.readStatus(c)) {
        lv_label_set_text_fmt(chgLbl, "Charger: %s, USB %s\nlimit %u mV, %u mA", stateName(c.state),
                              c.powerGood ? "yes" : "no", charger.chargeVoltage(), charger.chargeCurrent());
        Serial.printf("[charger] %s pg %d vbus %u faults 0x%02x\n", stateName(c.state), c.powerGood, c.vbusType, c.faults);
    } else {
        lv_label_set_text(chgLbl, "Charger: no answer");
    }
    lv_label_set_text_fmt(lightLbl, "Key light %s, front light %s", kbLight ? "on" : "off", frontLight ? "on" : "off");
    dirty = true;
}

// While the panel refreshes (~0.7 s) keep reading keys so none are lost: they wait in the
// chip's FIFO (10 events) and are read in loop().
static void onBusy(const void*) { button.poll(); delay(1); }

void setup() {
    heap_caps_malloc_extmem_enable(1024);
    Serial.begin(115200);
    delay(300);
    Serial.println("\n[demo] input_power");

    tdeckpro::beginBoard();
    Serial.printf("[demo] keyboard %s, touch %s, gauge %s, charger %s\n", keyboard.begin() ? "ok" : "MISSING",
                  touch.begin() ? "ok" : "MISSING", gauge.begin() ? "ok" : "MISSING", charger.begin() ? "ok" : "MISSING");
    button.begin();
    if (!display.begin() || !LvglPort::begin(display)) {
        Serial.println("[demo] display failed");
        return;
    }
    display.setBusyCallback(onBusy);
    buildScreen();
    updatePower();
    lv_label_set_text(textLbl, "Type something");
    lv_refr_now(nullptr);
    display.fullRefresh();
    dirty = false;
}

void loop() {
    static uint32_t lastPower = 0, lastDraw = 0;
    lv_timer_handler();
    button.poll();

    KeyEvent k;
    while (keyboard.read(k)) {
        if (k.mic) {
            Serial.println("[key] MIC: full refresh");
            lv_refr_now(nullptr);
            display.fullRefresh();
            continue;
        }
        Serial.printf("[key] '%c' (0x%02x)%s%s%s\n", k.ch >= 32 ? k.ch : '.', (uint8_t)k.ch, k.shift ? " shift" : "",
                      k.alt ? " alt" : "", k.sym ? " sym" : "");
        if (k.ch == '\n') text = "";
        else if (k.ch == '\b') { if (text.length()) text.remove(text.length() - 1); }
        else if (text.length() < 60) text += k.ch;
        lv_label_set_text(textLbl, text.length() ? text.c_str() : " ");
        dirty = true;
    }

    if (touch.touched()) {
        int16_t x, y;
        if (touch.read(x, y)) {
            Serial.printf("[touch] %d,%d\n", x, y);
            lv_label_set_text_fmt(touchLbl, "Touch: %d, %d", x, y);
            vibrate(40);
            dirty = true;
        }
    }

    if (button.pressed()) {
        kbLight = !kbLight;
        keyboard.setBacklight(kbLight ? 100 : 0);
        Serial.printf("[button] key light %s\n", kbLight ? "on" : "off");
        updatePower();
    }
    if (button.held()) {
        frontLight = !frontLight;
        setFrontLight(frontLight ? 50 : 0);
        Serial.printf("[button] front light %s\n", frontLight ? "on" : "off");
        updatePower();
    }

    if (millis() - lastPower >= 5000) {
        lastPower = millis();
        updatePower();
    }
    if (dirty && millis() - lastDraw >= 300) {
        lastDraw = millis();
        dirty = false;
        lv_refr_now(nullptr);
        display.refreshIfDirty();
    }
    delay(5);
}
