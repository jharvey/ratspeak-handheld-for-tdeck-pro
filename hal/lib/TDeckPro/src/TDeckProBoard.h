#pragma once
// Bring the T-Deck Pro up to the point where its buses work: power rails on, every chip
// select on the shared SPI bus parked high, front light / motor / keyboard light off, touch
// controller reset, I2C and SPI started. Call it first in setup().

#include <Arduino.h>
#include "TDeckProPins.h"

namespace tdeckpro {

struct BoardOptions {
    bool lora = true;   // power the SX1262 (off = it can never transmit, e.g. no antenna fitted)
    bool gps = false;   // power the GPS module (see the back-power rule in TDeckProPins.h)
};

void beginBoard(const BoardOptions& opt = BoardOptions());

// Switch the GPS rail, keeping the UART lines safe for an unpowered module.
void setGpsPower(bool on);

}  // namespace tdeckpro
