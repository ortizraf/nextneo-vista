// Rotação por software das faixas do LVGL para o painel em pé (ver display_rotate.h).
//
// Por que é própria e não lv_draw_sw_rotate: cada coluna da faixa vira um trecho de `h`
// pixels numa linha do painel. Se esse trecho não cobre linhas de cache (64 B) inteiras, o
// cache precisa LER da PSRAM a linha que vai sobrescrever. Com as faixas alinhadas
// (displayAlignInvalidated) e escrita de 2 pixels por vez, a rotação ficou ~15% mais rápida.
// A lógica pura fica em rotate_band.* (testada no computador).
#include "core/display_rotate.h"
#include "core/display_panel.h"
#include "core/rotate_band.h"
#include "app_screens.h"
#include "core/board.h"

void rotate270Band(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx) {
  rotateBand270(src, dst, w, h, srcStridePx, PANEL_W);
}
void rotate90Band(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx) {
  rotateBand90(src, dst, w, h, srcStridePx, PANEL_W);
}

void displayAlignInvalidated(lv_event_t *e) {
  lv_area_t *a = (lv_area_t *)lv_event_get_param(e);
  if (!a) return;
  int y1 = a->y1, y2 = a->y2;
  alignBandRows(y1, y2, bandAlignOffset(PANEL_ROT == LV_DISPLAY_ROTATION_270, PANEL_W), SCR_H - 1);
  a->y1 = y1; a->y2 = y2;
}
