#pragma once
// Touch capacitivo GT911 da P4 (I2C, 0x5D ou 0x14, sem pinos de reset/interrupção).
#include <lvgl.h>
void touchGt911Begin();                              // detecta o endereço (Wire já iniciado)
void touchGt911Read(lv_indev_t *indev, lv_indev_data_t *data);   // read_cb do LVGL
