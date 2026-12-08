#pragma once
// Multi-touch (pinch on the Airport screen): number of fingers and the 2nd finger in
// screen (landscape, SCR_W x SCR_H) coordinates. LVGL itself only gets the first finger.
// Filled by the GT911 reader in touch_gt911.cpp.
#include <stdint.h>
extern volatile uint8_t gTouchCount;
extern volatile int16_t gTouch2X, gTouch2Y;
