#pragma once
#include <stdint.h>
void displayDsiBegin();   // painel MIPI-DSI HX8394 (paisagem 1280x720 pelo LVGL), touch GT911 e backlight
void displaySetBrightness(uint8_t percent);   // 0..100
