#pragma once
// Rotação das faixas que o LVGL desenhou (paisagem) para o framebuffer do painel (em pé).
#include <stdint.h>
#include <lvgl.h>

// Gira 270°: dst[x][h-1-y] = src[y][x] (mesma convenção do lv_draw_sw_rotate), dois pixels
// por escrita de 32 bits. dst aponta para o canto da área no framebuffer (stride PANEL_W).
void rotate270Band(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx);

// LV_EVENT_INVALIDATE_AREA: arredonda as áreas para faixas de 32 linhas alinhadas à linha
// de cache (64 B) no painel; assim a rotação grava linhas de cache inteiras na PSRAM.
// Gira 90° (tela de ponta-cabeça): dst[w-1-x][y] = src[y][x], mesmo custo da de 270°.
void rotate90Band(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx);

void displayAlignInvalidated(lv_event_t *e);
