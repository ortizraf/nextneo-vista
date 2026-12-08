#pragma once
// Rotação pura das faixas do LVGL para o painel em pé (sem LVGL/IDF: testada no computador,
// esp32-p4/test/test_native_p4). display_rotate.cpp chama com dstStride = PANEL_W.
#include <stdint.h>

// 270° (USB à direita): dst[x][h-1-y] = src[y][x]. Mesma convenção do lv_draw_sw_rotate.
void rotateBand270(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx, int dstStridePx);
// 90° (USB à esquerda): dst[w-1-x][y] = src[y][x].
void rotateBand90(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx, int dstStridePx);

// Arredonda as linhas [y1, y2] da área para faixas de 32 linhas cujas bordas caem em
// y % 32 == off (borda de linha de cache no painel), limitadas a [0, maxY].
void alignBandRows(int &y1, int &y2, int off, int maxY);
// `off` da rotação: em 270° a coluna do painel é PANEL_W-1-y; em 90°, é y.
inline int bandAlignOffset(bool rot270, int panelW) { return rot270 ? panelW % 32 : 0; }
