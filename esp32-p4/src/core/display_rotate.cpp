// Rotação por software das faixas do LVGL para o painel em pé (ver display_rotate.h).
//
// Por que é próprio e não lv_draw_sw_rotate: cada coluna da faixa vira um trecho de `h`
// pixels numa linha do painel. Se esse trecho não cobre linhas de cache (64 B) inteiras, o
// cache precisa LER da PSRAM a linha que vai sobrescrever. Com as faixas alinhadas
// (displayAlignInvalidated) e escrita de 2 pixels por vez, a rotação ficou ~15% mais rápida.
#include "core/display_rotate.h"
#include "core/display_panel.h"
#include "app_screens.h"
#include "core/board.h"

void rotate270Band(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx) {
  if ((h & 1) || ((uintptr_t)dst & 3)) {               // ímpar/desalinhado: versão simples
    for (int x = 0; x < w; ++x) {
      uint16_t *d = dst + x * PANEL_W;
      const uint16_t *sp = src + x;
      for (int y = 0; y < h; ++y, sp += srcStridePx) d[h - 1 - y] = *sp;
    }
    return;
  }
  for (int x = 0; x < w; ++x) {
    uint32_t *d = (uint32_t *)(dst + x * PANEL_W);
    const uint16_t *sp = src + (h - 1) * srcStridePx + x;   // última linha -> 1º pixel do destino
    for (int i = 0; i < h / 2; ++i, sp -= 2 * srcStridePx)
      d[i] = (uint32_t)sp[0] | ((uint32_t)sp[-srcStridePx] << 16);
  }
}

// x no painel = PANEL_W-1-y, então as bordas das faixas ficam onde y % 32 == PANEL_W % 32.
void displayAlignInvalidated(lv_event_t *e) {
  lv_area_t *a = (lv_area_t *)lv_event_get_param(e);
  if (!a || PANEL_ROT != LV_DISPLAY_ROTATION_270) return;
  const int off = PANEL_W % 32, maxY = SCR_H - 1;
  const int y1 = a->y1 - ((a->y1 - off) % 32 + 32) % 32;
  const int y2 = a->y2 + (31 - ((a->y2 - off) % 32 + 32) % 32);
  a->y1 = y1 < 0 ? 0 : y1;
  a->y2 = y2 > maxY ? maxY : y2;
}
