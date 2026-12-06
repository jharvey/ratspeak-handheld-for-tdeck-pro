// LVGL 8.3 settings for the T-Deck Pro examples. Only what differs from LVGL's defaults
// (lv_conf_internal.h fills in the rest).
#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

// 16-bit colour: LvglPort turns every pixel into black or white for the e-ink panel.
#define LV_COLOR_DEPTH 16

// Memory from the C heap. On the ESP32-S3 with PSRAM, large blocks go to PSRAM
// (heap_caps_malloc_extmem_enable), so LVGL does not need its own fixed pool.
#define LV_MEM_CUSTOM 1
#define LV_MEM_CUSTOM_INCLUDE <stdlib.h>
#define LV_MEM_CUSTOM_ALLOC   malloc
#define LV_MEM_CUSTOM_FREE    free
#define LV_MEM_CUSTOM_REALLOC realloc

// Time from Arduino's millis().
#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "Arduino.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (millis())

// No animations on e-ink (each frame would be a slow panel refresh).
#define LV_DISP_DEF_REFR_PERIOD 30
#define LV_USE_ANIMATION 0

#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_DEFAULT &lv_font_montserrat_16

#define LV_USE_LOG 0

#endif  // LV_CONF_H
