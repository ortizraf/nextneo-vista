#include "core/fonts_p4.h"
#include "core/board.h"
#include "services/app_log.h"

extern "C" const uint8_t montserrat_medium_ttf[];
extern "C" const size_t montserrat_medium_ttf_len;

const lv_font_t *FONT_S = &lv_font_montserrat_24, *FONT_M = &lv_font_montserrat_36,
                *FONT_L = &lv_font_montserrat_48, *FONT_XL = &lv_font_montserrat_48;

// Glyph cache per size: the menu and Settings use ~120 distinct glyphs per font.
static const lv_font_t *makeFont(int px, const lv_font_t *symbols) {
  lv_font_t *f = lv_tiny_ttf_create_data_ex(montserrat_medium_ttf, montserrat_medium_ttf_len, px,
                                            LV_FONT_KERNING_NORMAL, 256);
  if (!f) { Log.printf("Fonte TTF %d px: falhou, usando a embutida\n", px); return symbols; }
  f->fallback = symbols;                 // LV_SYMBOL_* (Wi-Fi, setas, engrenagem...)
  return f;
}

void fontsP4Begin() {
  FONT_S = makeFont(dp(14), &lv_font_montserrat_24);
  FONT_M = makeFont(dp(20), &lv_font_montserrat_36);
  FONT_L = makeFont(dp(28), &lv_font_montserrat_48);
  FONT_XL = makeFont(dp(48), &lv_font_montserrat_48);
}

const lv_font_t *fontP4(int px) {
  static struct { int px; const lv_font_t *f; } made[40];   // every size used by the screens
  for (auto &m : made) if (m.px == px) return m.f;
  for (auto &m : made) if (!m.px) { m.px = px; m.f = makeFont(px, px < 30 ? &lv_font_montserrat_24 : px < 42 ? &lv_font_montserrat_36 : &lv_font_montserrat_48); return m.f; }
  return FONT_L;
}
