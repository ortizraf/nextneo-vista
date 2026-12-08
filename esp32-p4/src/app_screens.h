#pragma once
// Contrato do app na placa ESP32-P4 5" (720x1280): núcleo compartilhado (shared/) + a
// parte de UI desta placa. Tamanhos de UI em dp() (core/board.h): mesmo tamanho FÍSICO
// que na S3, com 1,8x mais pixels.
#include <lvgl.h>
#include "core/app_core.h"
#include "core/board.h"
#include "core/screen_lifecycle.h"

// Resolução desta placa na orientação do app: paisagem 1280x720. O painel é 720x1280 em
// pé; o LVGL desenha deitado e display_dsi.cpp gira cada área antes de enviar.
#define SCR_W 1280
#define SCR_H 720

// ---------------------------------------------------------------- UI kit (core/ui_kit.cpp)
lv_obj_t *makeLabel(lv_obj_t *parent, const char *txt, const lv_font_t *font, uint32_t color);
lv_obj_t *makeCard(lv_obj_t *parent, int w, int h);
lv_obj_t *addBackButton(lv_obj_t *parent);     // the app's one back button (goes to the menu)
void setLabelIfChanged(lv_obj_t *label, const char *text);
void setTextColorIfChanged(lv_obj_t *obj, uint32_t hex);
// Same for any colour property, e.g. setColorIfChanged(o, LV_STYLE_BG_COLOR, c, LV_PART_INDICATOR).
void setColorIfChanged(lv_obj_t *obj, lv_style_prop_t prop, lv_color_t color, lv_style_selector_t selector = 0);
void renderWifiIndicator(lv_obj_t *icon, bool up);
