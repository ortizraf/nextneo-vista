// Leitura do GT911 (ver touch_gt911.h). Coordenadas do painel em pé: o LVGL gira o 1º
// dedo; o 2º (pinça no Aeroporto) é girado aqui e publicado em display_touch.h.
#include "core/touch_gt911.h"
#include <Arduino.h>
#include <Wire.h>
#include "app_screens.h"
#include "core/board.h"
#include "core/display_panel.h"
#include "core/display_touch.h"
#include "services/app_log.h"

static uint8_t touchAddr = 0;
volatile uint8_t gTouchCount = 0;
volatile int16_t gTouch2X = 0, gTouch2Y = 0;

// GT911: status em 0x814E (bit7 = pronto, bits 0-3 = nº de toques); 1º ponto em 0x8150.
static bool gtRead(uint16_t reg, uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(touchAddr); Wire.write(reg >> 8); Wire.write(reg & 0xFF);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)touchAddr, (int)n) != n) return false;
  for (uint8_t i = 0; i < n; ++i) buf[i] = Wire.read();
  return true;
}
static void gtClear() {
  Wire.beginTransmission(touchAddr); Wire.write(0x81); Wire.write(0x4E); Wire.write(0); Wire.endTransmission();
}
void touchGt911Read(lv_indev_t *, lv_indev_data_t *data) {
  static int16_t lastX = 0, lastY = 0;
  static bool pressed = false;
  uint8_t st;
  if (touchAddr && gtRead(0x814E, &st, 1) && (st & 0x80)) {
    pressed = false;
    const uint8_t n = st & 0x0F;
    gTouchCount = n <= 5 ? n : 0;
    if (n >= 2) {                                           // 2nd point: 8 bytes after the 1st (0x8158)
      uint8_t q[4];
      if (gtRead(0x8158, q, 4)) {
        const int px = q[0] | q[1] << 8, py = q[2] | q[3] << 8;
        // same transform LVGL applies to the 1st finger for the 270 degree rotation
        const bool flip = PANEL_ROT == LV_DISPLAY_ROTATION_90;
        gTouch2X = (int16_t)constrain(flip ? py : SCR_W - 1 - py, 0, SCR_W - 1);
        gTouch2Y = (int16_t)constrain(flip ? SCR_H - 1 - px : px, 0, SCR_H - 1);
      }
    }
    if (n > 0) {
      uint8_t p[4];
      if (gtRead(0x8150, p, 4)) {
        lastX = (int16_t)(p[0] | p[1] << 8); lastY = (int16_t)(p[2] | p[3] << 8);
        if (lastX >= PANEL_W) lastX = PANEL_W - 1;
        if (lastY >= PANEL_H) lastY = PANEL_H - 1;
        pressed = true;
      }
    }
    gtClear();
  }
  data->point.x = lastX; data->point.y = lastY;            // coordenadas do painel; o LVGL gira
  data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void touchGt911Begin() {
  for (uint8_t a : {(uint8_t)0x5D, (uint8_t)0x14}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { touchAddr = a; break; }
  }
  Log.printf("Touch GT911: %s\n", touchAddr ? (touchAddr == 0x5D ? "0x5D" : "0x14") : "não encontrado");
}

