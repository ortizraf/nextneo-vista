#pragma once
// Fontes da P4 (5", ~294 dpi): Montserrat Medium com acentos, desenhada pelo TinyTTF no
// tamanho exato. Equivalem às da S3 em tamanho físico: FONT_S = weather_14, FONT_M =
// weather_20, FONT_L = 28 px, FONT_XL = 48 px. Os LV_SYMBOL_* vêm da Montserrat embutida
// (fallback). Válidas depois de fontsP4Begin() (chamada por displayDsiBegin).
#include <lvgl.h>

extern const lv_font_t *FONT_S, *FONT_M, *FONT_L, *FONT_XL;
void fontsP4Begin();
const lv_font_t *fontP4(int px);   // extra size (created once, kept); px in real pixels
