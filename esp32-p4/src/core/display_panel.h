#pragma once
// Geometria do painel da P4 (Waveshare 5", HX8394): fisicamente EM PÉ (720x1280); o LVGL
// desenha deitado (SCR_W x SCR_H = 1280x720) e flush_cb gira cada faixa para o painel.
#include <lvgl.h>
constexpr int PANEL_W = 720, PANEL_H = 1280;
// Qual lado da placa fica para cima: 270 = USB à direita (padrão), 90 = USB à esquerda
// (tela de ponta-cabeça). Lido do NVS ("panelRot") no boot; muda pela página web.
extern lv_display_rotation_t gPanelRot;
#define PANEL_ROT gPanelRot
