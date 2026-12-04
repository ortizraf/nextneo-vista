#pragma once
// Geometria do painel da P4 (Waveshare 5", HX8394): fisicamente EM PÉ (720x1280); o LVGL
// desenha deitado (SCR_W x SCR_H = 1280x720) e flush_cb gira cada faixa para o painel.
#include <lvgl.h>
constexpr int PANEL_W = 720, PANEL_H = 1280;
#ifndef PANEL_ROT
#define PANEL_ROT LV_DISPLAY_ROTATION_270                 // qual lado da placa fica para cima
#endif
