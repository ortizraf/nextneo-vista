// Menu principal da P4 (5", 1280x720): grade de 6 x 3 ícones por página, na ordem da S3;
// passando de 18 apps, o resto vai para a página 2 (deslize para o lado, bolinhas embaixo). Mesmos ícones desenhados da S3 (modules/menu/menu.cpp
// em ../esp32-s3), agora a 128 px: as medidas do desenho original (caixa de 72) passam
// por K(), então ficam nítidos em vez de ampliados.
// Desempenho: a grade (~150 objetos com gradiente e sombra) é desenhada uma vez numa
// imagem (lv_snapshot, PSRAM) e mostrada como uma figura; os blocos continuam como áreas
// de toque. A imagem é refeita só quando o ícone do calendário muda (novo dia).
#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <initializer_list>
#include <lvgl.h>
#include "app_screens.h"
#include "core/fonts_p4.h"
#include "core/screen_registry.h"
#include "modules/garden/garden.h"
#include "modules/servers/servers.h"
#include "services/app_log.h"

static const int ICON = dp(78);                 // ~139 px
static const int TILE_W = dp(106), TILE_H = ICON + dp(32);
static const int COLS = 6, ROWS = 3, PER_PAGE = COLS * ROWS, GAP_X = dp(6), GAP_Y = dp(12);
static constexpr int MAX_PAGES = 3;
static inline int K(float v) { return (int)lroundf(v * ICON / 72.0f); }   // desenho base 72 -> ICON

static lv_obj_t *mainMenu, *menuStrip, *menuWifi, *menuServersBadge, *menuGardenBadge;
static lv_obj_t *menuGrids[MAX_PAGES], *menuSnapImgs[MAX_PAGES], *menuDots[MAX_PAGES];
static lv_draw_buf_t *menuSnaps[MAX_PAGES];
static int menuPages = 1, menuCurPage = 0, menuTileCount = 0;
static lv_obj_t *menuCalDay, *menuCalWeek;
static constexpr int ART_MAX = 64;
static lv_obj_t *menuArt[ART_MAX];
static int menuArtN = 0, menuSnapKey = -100;

// Each page's grid is drawn once into a picture (lv_snapshot); the tiles stay as touch areas.
static void snapPage(int p) {
  lv_obj_t *g = menuGrids[p];
  if (menuSnapImgs[p]) lv_obj_set_hidden(menuSnapImgs[p], true);
  for (int i = 0; i < menuArtN; ++i) if (lv_obj_get_parent(lv_obj_get_parent(menuArt[i])) == g) lv_obj_set_hidden(menuArt[i], false);
  lv_obj_update_layout(g);
  lv_draw_buf_t *nb = lv_snapshot_take(g, LV_COLOR_FORMAT_ARGB8888);
  if (!nb) return;
  if (!menuSnapImgs[p]) {
    menuSnapImgs[p] = lv_image_create(g);
    lv_obj_add_flag(menuSnapImgs[p], LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_pos(menuSnapImgs[p], 0, 0);
    lv_obj_set_clickable(menuSnapImgs[p], false);
  }
  lv_image_set_src(menuSnapImgs[p], nb);
  lv_obj_move_background(menuSnapImgs[p]);
  if (menuSnaps[p]) lv_draw_buf_destroy(menuSnaps[p]);
  menuSnaps[p] = nb;
  lv_obj_set_hidden(menuSnapImgs[p], false);
  for (int i = 0; i < menuArtN; ++i) if (lv_obj_get_parent(lv_obj_get_parent(menuArt[i])) == g) lv_obj_set_hidden(menuArt[i], true);
}
static void refreshMenuSnapshot(int key) {
  menuSnapKey = key;
  const uint32_t t0 = millis();
  lv_obj_t *badges[2] = {menuServersBadge, menuGardenBadge};
  bool shown[2];
  for (int k = 0; k < 2; ++k) { shown[k] = badges[k] && !lv_obj_is_hidden(badges[k]); if (shown[k]) lv_obj_set_hidden(badges[k], true); }
  for (int p = 0; p < menuPages; ++p) snapPage(p);
  for (int k = 0; k < 2; ++k) if (shown[k]) lv_obj_set_hidden(badges[k], false);
  LogV.printf("Menu: %d p\xC3\xA1gina(s) em %lums\n", menuPages, (unsigned long)(millis() - t0));
}

static void showPageDots() {
  for (int p = 0; p < menuPages; ++p)
    lv_obj_set_style_bg_opa(menuDots[p], p == menuCurPage ? LV_OPA_COVER : LV_OPA_40, 0);
}

static void renderMenu() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  const bool up = sh.wifiUp;
  xSemaphoreGive(mtx);
  renderWifiIndicator(menuWifi, up);
  struct tm ti;
  if (localNow(&ti)) {
    char b[8];
    setLabelIfChanged(menuCalWeek, weekdayUpper(ti.tm_wday));
    snprintf(b, sizeof b, "%d", ti.tm_mday); setLabelIfChanged(menuCalDay, b);
    if (menuSnapKey != ti.tm_mday) refreshMenuSnapshot(ti.tm_mday);
  } else if (menuSnapKey == -100) refreshMenuSnapshot(-1);
  if (menuServersBadge) {
    const bool alert = serversAlert();
    if (alert == lv_obj_is_hidden(menuServersBadge)) lv_obj_set_hidden(menuServersBadge, !alert);
  }
  if (menuGardenBadge) {
    const bool thirsty = gardenNeedsWater();
    if (thirsty == lv_obj_is_hidden(menuGardenBadge)) lv_obj_set_hidden(menuGardenBadge, !thirsty);
  }
}

// ---- hand-drawn app glyphs (same artwork as the S3, scaled by K) ----------------------
static void noClickBox(lv_obj_t *o) {
  lv_obj_set_style_border_width(o, 0, 0); lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_clickable(o, false); lv_obj_set_scrollable(o, false);
}
static lv_obj_t *blob(lv_obj_t *p, float x, float y, float w, float h, uint32_t color, int radius = LV_RADIUS_CIRCLE,
                      lv_opa_t opa = LV_OPA_COVER) {
  lv_obj_t *o = lv_obj_create(p); noClickBox(o);
  lv_obj_set_size(o, K(w), K(h)); lv_obj_set_pos(o, K(x), K(y));
  lv_obj_set_style_radius(o, radius == LV_RADIUS_CIRCLE ? radius : K(radius), 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0); lv_obj_set_style_bg_opa(o, opa, 0);
  return o;
}
// Points live as long as the line: a static pool (the menu is built once).
static lv_point_precise_t ptPool[96];
static int ptUsed = 0;
static lv_obj_t *polyline(lv_obj_t *p, std::initializer_list<lv_point_precise_t> pts, float width, uint32_t color) {
  lv_point_precise_t *dst = &ptPool[ptUsed];
  for (const auto &q : pts) { if (ptUsed >= 96) break; ptPool[ptUsed].x = K(q.x); ptPool[ptUsed].y = K(q.y); ++ptUsed; }
  lv_obj_t *l = lv_line_create(p);
  lv_line_set_points(l, dst, (uint32_t)(&ptPool[ptUsed] - dst));
  lv_obj_set_style_line_width(l, K(width), 0);
  lv_obj_set_style_line_color(l, lv_color_hex(color), 0);
  lv_obj_set_style_line_rounded(l, true, 0);
  lv_obj_set_pos(l, 0, 0);
  lv_obj_set_clickable(l, false);
  return l;
}
static void iconBg(lv_obj_t *box, uint32_t top, uint32_t bottom) {
  lv_obj_set_style_bg_color(box, lv_color_hex(top), 0);
  lv_obj_set_style_bg_grad_color(box, lv_color_hex(bottom), 0);
}

LV_IMAGE_DECLARE(icon_financas);
LV_IMAGE_DECLARE(radar_icon_jet);
static void drawAppGlyph(lv_obj_t *box, const char *app, const char *symbol) {
  if (!strcmp(app, "Arte")) {
    iconBg(box, 0x0B2A6B, 0x020A24);
    polyline(box, {{8, 48}, {18, 42}, {28, 50}, {38, 56}, {48, 50}, {58, 42}, {64, 46}}, 3, 0x1E6BFF);
    polyline(box, {{8, 40}, {18, 30}, {28, 38}, {38, 48}, {48, 40}, {58, 28}, {64, 32}}, 3, 0x38D6F5);
    blob(box, 16, 14, 5, 5, 0x9FEFFF); blob(box, 34, 18, 4, 4, 0x38D6F5);
    blob(box, 50, 12, 6, 6, 0x9FEFFF); blob(box, 26, 22, 3, 3, 0x1E90FF);
  } else if (!strcmp(app, "Jardim")) {
    iconBg(box, 0x9ED8F5, 0x4FA8DA);
    blob(box, 4, 50, 64, 18, 0x3E8A3A);
    polyline(box, {{36, 48}, {36, 22}}, 4, 0x2F6A1E);
    lv_obj_t *l1 = blob(box, 16, 30, 20, 10, 0x5FB04A); lv_obj_set_style_transform_rotation(l1, 250, 0);
    lv_obj_t *l2 = blob(box, 37, 34, 20, 10, 0x5FB04A); lv_obj_set_style_transform_rotation(l2, -250, 0);
    for (int k = 0; k < 8; ++k) {
      const float a = k * 0.7853982f;
      blob(box, 31 + sinf(a) * 8, 13 - cosf(a) * 8, 10, 10, 0xFFC21E);
    }
    blob(box, 30, 12, 12, 12, 0x5A3212);
    lv_obj_t *pot = blob(box, 22, 46, 28, 20, 0xD0743F, 4);
    lv_obj_set_style_bg_grad_color(pot, lv_color_hex(0x7A3A1C), 0); lv_obj_set_style_bg_grad_dir(pot, LV_GRAD_DIR_HOR, 0);
    blob(box, 19, 42, 34, 7, 0xE08A58, 3);
  } else if (!strcmp(app, "Futebol")) {
    iconBg(box, 0x2FB55A, 0x167A36);
    blob(box, 8, 10, 56, 2, 0xFFFFFF, 0, LV_OPA_60); blob(box, 8, 60, 56, 2, 0xFFFFFF, 0, LV_OPA_60);
    blob(box, 35, 10, 2, 52, 0xFFFFFF, 0, LV_OPA_60);
    lv_obj_t *ring = blob(box, 24, 24, 24, 24, 0xFFFFFF, LV_RADIUS_CIRCLE, LV_OPA_TRANSP);
    lv_obj_set_style_border_width(ring, K(2), 0); lv_obj_set_style_border_color(ring, lv_color_white(), 0);
    lv_obj_set_style_border_opa(ring, LV_OPA_60, 0);
    lv_obj_t *ball = blob(box, 40, 36, 20, 20, 0xFFFFFF);
    lv_obj_set_style_border_width(ball, K(1), 0); lv_obj_set_style_border_color(ball, lv_color_hex(0x1B1B1B), 0);
    blob(ball, 6, 6, 7, 7, 0x1B1B1B); blob(ball, 1, 2, 4, 4, 0x1B1B1B); blob(ball, 14, 2, 4, 4, 0x1B1B1B);
    blob(ball, 1, 13, 4, 4, 0x1B1B1B); blob(ball, 14, 13, 4, 4, 0x1B1B1B);
  } else if (!strcmp(app, "Clima")) {
    iconBg(box, 0x4FB3FF, 0x1A6FE0);
    blob(box, 34, 12, 24, 24, 0xFFD43B);
    blob(box, 14, 34, 22, 22, 0xFFFFFF); blob(box, 26, 26, 26, 26, 0xFFFFFF);
    blob(box, 42, 34, 18, 18, 0xFFFFFF); blob(box, 14, 42, 46, 14, 0xFFFFFF, 7);
  } else if (!strcmp(app, "Finan\xC3\xA7" "as")) {        // NXTN pixel chart (72 px art, scaled)
    iconBg(box, 0x44484F, 0x14161A);
    lv_obj_t *img = lv_image_create(box);
    lv_image_set_src(img, &icon_financas);
    lv_image_set_scale(img, 256 * ICON / 72);
    lv_image_set_antialias(img, true);
    lv_obj_align(img, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_clickable(img, false);
  } else if (!strcmp(app, "Servidores")) {
    iconBg(box, 0x3A4558, 0x161B24);
    for (int r = 0; r < 3; ++r) {
      lv_obj_t *u = blob(box, 14, 14 + r * 16, 44, 12, 0xDDE3EC, 4);
      lv_obj_set_style_bg_grad_color(u, lv_color_hex(0xA9B3C2), 0); lv_obj_set_style_bg_grad_dir(u, LV_GRAD_DIR_VER, 0);
      blob(u, 6, 4, 4, 4, r == 2 ? 0xFFB020 : 0x2EE07A);
      blob(u, 14, 5, 22, 2, 0x6B7585, 1);
    }
  } else if (!strcmp(app, "Ajustes")) {
    iconBg(box, 0xB7BDC6, 0x7D848F);
    lv_obj_t *g = lv_label_create(box); lv_label_set_text(g, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_font(g, &lv_font_montserrat_48, 0);
    lv_obj_set_style_transform_pivot_x(g, LV_PCT(50), 0); lv_obj_set_style_transform_pivot_y(g, LV_PCT(50), 0);
    lv_obj_set_style_transform_scale(g, 256 * ICON / 72, 0);   // the 48 px symbol at the S3 proportion
    lv_obj_set_style_text_color(g, lv_color_hex(0x3B4049), 0); lv_obj_center(g);
  } else if (!strcmp(app, "Calend\xC3\xA1rio")) {
    iconBg(box, 0xFFFFFF, 0xF1F2F5);
    menuCalWeek = lv_label_create(box); lv_label_set_text(menuCalWeek, "SEG");
    lv_obj_set_style_text_font(menuCalWeek, FONT_S, 0);
    lv_obj_set_style_text_color(menuCalWeek, lv_color_hex(0xF23B38), 0);
    lv_obj_align(menuCalWeek, LV_ALIGN_TOP_MID, 0, K(5));
    menuCalDay = lv_label_create(box); lv_label_set_text(menuCalDay, "--");
    lv_obj_set_style_text_font(menuCalDay, fontP4(K(36)), 0);
    lv_obj_set_style_text_color(menuCalDay, lv_color_hex(0x15171C), 0);
    lv_obj_align(menuCalDay, LV_ALIGN_CENTER, 0, K(8));
  } else if (!strcmp(app, "Radar")) {
    iconBg(box, 0x1FA27A, 0x0A4F3C);
    for (int i = 0; i < 3; ++i) {
      const float d = 56 - i * 18;
      lv_obj_t *ring = blob(box, (72 - d) / 2, (72 - d) / 2, d, d, 0, LV_RADIUS_CIRCLE, LV_OPA_TRANSP);
      lv_obj_set_style_border_width(ring, K(2), 0);
      lv_obj_set_style_border_color(ring, lv_color_hex(0xB9FBE0), 0);
      lv_obj_set_style_border_opa(ring, i == 0 ? LV_OPA_70 : LV_OPA_40, 0);
    }
    polyline(box, {{36, 36}, {56, 18}}, 3, 0xE9FFF6);
    blob(box, 33, 33, 6, 6, 0xFFFFFF);
    blob(box, 46, 42, 5, 5, 0xFFE066); blob(box, 20, 22, 4, 4, 0xFFE066);
  } else if (!strcmp(app, "Aeroporto")) {
    iconBg(box, 0x1B3A63, 0x081426);
    lv_obj_t *strip = polyline(box, {{12, 64}, {62, 10}}, 20, 0x2E4560);
    lv_obj_set_style_line_rounded(strip, false, 0);
    lv_obj_t *centre = polyline(box, {{12, 64}, {62, 10}}, 2, 0xD9E4F0);
    lv_obj_set_style_line_dash_width(centre, K(5), 0); lv_obj_set_style_line_dash_gap(centre, K(5), 0);
    lv_obj_set_style_line_opa(centre, LV_OPA_80, 0);
    for (int k = 0; k < 4; ++k) {
      const int t = 14 + k * 11;
      blob(box, t - 1, 66 - t - 9, 2, 2, 0xFFD56B);
      blob(box, t + 8, 66 - t, 2, 2, 0xFFD56B);
    }
    lv_obj_t *jet = lv_image_create(box);
    lv_image_set_src(jet, &radar_icon_jet);
    lv_obj_set_size(jet, K(28), K(28));
    lv_image_set_inner_align(jet, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_pivot(jet, K(14), K(14));
    lv_image_set_antialias(jet, true);
    lv_image_set_scale(jet, 380 * ICON / 72 * 28 / (int)radar_icon_jet.header.w);   // drawn for a 28 px icon
    lv_image_set_rotation(jet, 430);
    lv_obj_set_style_image_recolor(jet, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_image_recolor_opa(jet, LV_OPA_COVER, 0);
    lv_obj_set_pos(jet, K(30), K(14));
    lv_obj_set_clickable(jet, false);
  } else if (!strcmp(app, "Rel\xC3\xB3gio")) {
    iconBg(box, 0x22252B, 0x0B0C0F);
    lv_obj_t *face = blob(box, 8, 8, 56, 56, 0xFFFFFF);
    for (int k = 0; k < 12; ++k) {
      const float a = k * 0.5235988f;
      blob(face, 27 + sinf(a) * 23, 27 - cosf(a) * 23, 2, 2, 0x2A2D34, 1);
    }
    polyline(face, {{28, 28}, {17, 21}}, 4, 0x15171C); polyline(face, {{28, 28}, {44, 17}}, 3, 0x15171C);
    blob(face, 25, 25, 6, 6, 0xF49B35);
  } else if (!strcmp(app, "C\xC3\xA9u")) {
    iconBg(box, 0x0B1638, 0x27407A);
    static const int st[7][3] = {{10, 12, 3}, {40, 9, 2}, {18, 34, 2}, {44, 40, 3}, {30, 22, 2}, {8, 46, 2}, {50, 24, 2}};
    for (int k = 0; k < 7; ++k) blob(box, st[k][0], st[k][1], st[k][2], st[k][2], 0xEAF0FF);
    blob(box, 26, 14, 24, 24, 0xF4E9C0);
    blob(box, 33, 10, 22, 22, 0x13224C);
  } else if (!strcmp(app, "F1")) {
    iconBg(box, 0xFFFFFF, 0xF1F2F5);
    struct Bar { lv_point_precise_t a, b; float w; uint32_t c; };
    static const Bar kBars[] = {
      {{18, 52}, {28, 16}, 10, 0xE10600}, {{22, 20}, {48, 20}, 9, 0xE10600}, {{18, 35}, {39, 35}, 8, 0xE10600},
      {{50, 52}, {60, 16}, 10, 0xE10600}, {{45, 27}, {55, 19}, 6, 0xE10600}, {{9, 58}, {59, 58}, 2, 0xAAAAAF},
    };
    for (const auto &bar : kBars) lv_obj_set_style_line_rounded(polyline(box, {bar.a, bar.b}, bar.w, bar.c), false, 0);
  } else if (!strcmp(app, "Fotos")) {
    iconBg(box, 0xFFFFFF, 0xF3F4F7);
    static const uint32_t pc[8] = {0xFF9F0A, 0xFFD60A, 0x8FD14F, 0x34C759, 0x32ADE6, 0x5E5CE6, 0xBF5AF2, 0xFF375F};
    for (int k = 0; k < 8; ++k) {
      const float a = k * 0.7853982f;
      blob(box, 26 + sinf(a) * 14, 26 - cosf(a) * 14, 20, 20, pc[k], LV_RADIUS_CIRCLE, LV_OPA_80);
    }
  } else {
    lv_obj_t *icon = lv_label_create(box); lv_label_set_text(icon, symbol);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(0xFFFFFF), 0); lv_obj_center(icon);
  }
}

static void tilePressFx(lv_event_t *e) {
  lv_obj_t *shade = (lv_obj_t *)lv_event_get_user_data(e);
  lv_obj_set_hidden(shade, lv_event_get_code(e) != LV_EVENT_PRESSED);
}

// Caption in the current language; `key` (Portuguese) also picks the glyph.
static const char *menuCaption(const char *key) {
  static const char *const kNames[][2] = {
    {"Finan\xC3\xA7" "as", "Finance"}, {"Fotos", "Photos"}, {"Servidores", "Servers"}, {"Ajustes", "Settings"},
    {"Calend\xC3\xA1rio", "Calendar"}, {"Radar", "Radar"}, {"Clima", "Weather"}, {"Rel\xC3\xB3gio", "Clock"},
    {"Aeroporto", "Airport"}, {"C\xC3\xA9u", "Sky"}, {"F1", "F1"}, {"Arte", "Art"}, {"Futebol", "Football"}, {"Jardim", "Garden"}};
  for (const auto &n : kNames) if (!strcmp(key, n[0])) return T(n[0], n[1]);
  return key;
}

static lv_obj_t *menuTile(const char *symbol, const char *caption, uint32_t tileColor, ScreenID target) {
  const int page = menuTileCount++ / PER_PAGE;            // 19th app -> page 2
  if (page >= MAX_PAGES) return nullptr;
  if (page + 1 > menuPages) menuPages = page + 1;
  lv_obj_t *tile = lv_button_create(menuGrids[page]);
  lv_obj_set_size(tile, TILE_W, TILE_H);
  lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, 0);
  lv_obj_set_style_bg_opa(tile, LV_OPA_TRANSP, LV_STATE_PRESSED);
  lv_obj_set_style_border_width(tile, 0, 0);
  lv_obj_set_style_shadow_width(tile, 0, 0);
  lv_obj_set_style_pad_all(tile, 0, 0);
  lv_obj_set_scrollable(tile, false);
  lv_obj_add_event_cb(tile, [](lv_event_t *e) { switchScreen((ScreenID)(intptr_t)lv_event_get_user_data(e)); },
                      LV_EVENT_CLICKED, (void *)(intptr_t)target);

  const lv_color_t base = lv_color_hex(tileColor);
  lv_obj_t *iconBox = lv_obj_create(tile);
  lv_obj_set_size(iconBox, ICON, ICON);
  lv_obj_align(iconBox, LV_ALIGN_TOP_MID, 0, 0);
  noClickBox(iconBox);
  lv_obj_set_style_radius(iconBox, K(17), 0);                     // ~23 % like iOS
  lv_obj_set_style_bg_color(iconBox, lv_color_mix(lv_color_white(), base, LV_OPA_20), 0);
  lv_obj_set_style_bg_grad_color(iconBox, lv_color_mix(lv_color_black(), base, LV_OPA_10), 0);
  lv_obj_set_style_bg_grad_dir(iconBox, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_opa(iconBox, LV_OPA_COVER, 0);
  lv_obj_set_style_border_side(iconBox, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(iconBox, K(1), 0);
  lv_obj_set_style_border_color(iconBox, lv_color_white(), 0);
  lv_obj_set_style_border_opa(iconBox, LV_OPA_30, 0);
  lv_obj_set_style_shadow_width(iconBox, K(8), 0);
  lv_obj_set_style_shadow_offset_y(iconBox, K(3), 0);
  lv_obj_set_style_shadow_opa(iconBox, LV_OPA_50, 0);
  lv_obj_set_style_shadow_color(iconBox, lv_color_hex(0x01040C), 0);
  lv_obj_set_style_clip_corner(iconBox, true, 0);
  drawAppGlyph(iconBox, caption, symbol);
  if (menuArtN < ART_MAX) menuArt[menuArtN++] = iconBox;

  lv_obj_t *shade = lv_obj_create(tile);              // press feedback: darken the icon
  lv_obj_set_size(shade, ICON, ICON); lv_obj_align(shade, LV_ALIGN_TOP_MID, 0, 0); noClickBox(shade);
  lv_obj_set_style_radius(shade, K(17), 0);
  lv_obj_set_style_bg_color(shade, lv_color_black(), 0); lv_obj_set_style_bg_opa(shade, LV_OPA_40, 0);
  lv_obj_set_hidden(shade, true);
  lv_obj_add_event_cb(tile, tilePressFx, LV_EVENT_PRESSED, shade);
  lv_obj_add_event_cb(tile, tilePressFx, LV_EVENT_RELEASED, shade);
  lv_obj_add_event_cb(tile, tilePressFx, LV_EVENT_PRESS_LOST, shade);

  lv_obj_t *label = lv_label_create(tile);
  lv_label_set_text(label, menuCaption(caption));
  lv_obj_set_width(label, TILE_W);
  lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_font(label, FONT_S, 0);
  lv_obj_set_style_text_color(label, lv_color_hex(0xF4F7FF), 0);
  lv_obj_align(label, LV_ALIGN_TOP_MID, 0, ICON + dp(6));
  if (menuArtN < ART_MAX) menuArt[menuArtN++] = label;
  return tile;
}

static lv_obj_t *badge(lv_obj_t *tile, uint32_t color, int size) {
  lv_obj_t *b = lv_obj_create(tile);
  lv_obj_set_size(b, size, size);
  lv_obj_align(b, LV_ALIGN_TOP_MID, ICON / 2 - dp(4), -dp(4));
  lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_set_style_border_color(b, lv_color_hex(0x06163C), 0);
  lv_obj_set_style_border_width(b, dp(2), 0);
  lv_obj_set_style_pad_all(b, 0, 0);
  lv_obj_set_scrollable(b, false); lv_obj_set_clickable(b, false);
  lv_obj_set_hidden(b, true);
  return b;
}

static void stripScrolled(lv_event_t *) {
  const int p = (lv_obj_get_scroll_x(menuStrip) + SCR_W / 2) / SCR_W;
  if (p != menuCurPage && p >= 0 && p < menuPages) { menuCurPage = p; showPageDots(); }
}

static void buildMenuScreen(lv_obj_t *scr) {
  mainMenu = lv_obj_create(scr);
  lv_obj_set_size(mainMenu, SCR_W, SCR_H);
  lv_obj_set_pos(mainMenu, 0, 0);
  lv_obj_set_style_pad_all(mainMenu, 0, 0);
  lv_obj_set_style_border_width(mainMenu, 0, 0);
  lv_obj_set_style_radius(mainMenu, 0, 0);
  lv_obj_set_style_bg_color(mainMenu, lv_color_hex(0x06163C), 0);
  lv_obj_set_style_bg_grad_color(mainMenu, lv_color_hex(0x073B86), 0);
  lv_obj_set_style_bg_grad_dir(mainMenu, LV_GRAD_DIR_VER, 0);
  lv_obj_set_style_bg_opa(mainMenu, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(mainMenu, false);

  // pages side by side in a strip that scrolls one page at a time
  menuStrip = lv_obj_create(mainMenu);
  lv_obj_set_size(menuStrip, SCR_W, SCR_H); lv_obj_set_pos(menuStrip, 0, 0);
  lv_obj_set_style_bg_opa(menuStrip, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(menuStrip, 0, 0); lv_obj_set_style_pad_all(menuStrip, 0, 0);
  lv_obj_set_style_radius(menuStrip, 0, 0);
  lv_obj_set_scroll_dir(menuStrip, LV_DIR_HOR);
  // CENTER: the grids are centred in their pages; START snapped the grid's left edge and
  // slid the icons ~50 px left on the first touch
  lv_obj_set_scroll_snap_x(menuStrip, LV_SCROLL_SNAP_CENTER);
  lv_obj_add_flag(menuStrip, LV_OBJ_FLAG_SCROLL_ONE);
  lv_obj_set_scrollbar_mode(menuStrip, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_event_cb(menuStrip, stripScrolled, LV_EVENT_SCROLL_END, NULL);
  const int gridW = COLS * TILE_W + (COLS - 1) * GAP_X, gridH = ROWS * TILE_H + (ROWS - 1) * GAP_Y;
  for (int p = 0; p < MAX_PAGES; ++p) {
    lv_obj_t *g = menuGrids[p] = lv_obj_create(menuStrip);
    lv_obj_set_size(g, gridW, gridH);
    lv_obj_set_pos(g, p * SCR_W + (SCR_W - gridW) / 2, (SCR_H - dp(14) - gridH) / 2);
    lv_obj_set_style_bg_opa(g, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g, 0, 0); lv_obj_set_style_pad_all(g, 0, 0);
    lv_obj_set_style_pad_row(g, GAP_Y, 0); lv_obj_set_style_pad_column(g, GAP_X, 0);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_scrollable(g, false); lv_obj_set_clickable(g, false);
    lv_obj_add_flag(g, LV_OBJ_FLAG_EVENT_BUBBLE);
  }

  // same order as the 3.5" menu
  menuTile("", "Finan\xC3\xA7" "as", 0x15171D, SCREEN_FINANCE);
  menuTile("", "Fotos", 0x39B982, SCREEN_PHOTOS);
  if (lv_obj_t *srv = menuTile("", "Servidores", 0x2E3A4C, SCREEN_SERVERS)) menuServersBadge = badge(srv, 0xF0453A, dp(18));
  menuTile("", "Ajustes", 0x8993A3, SCREEN_SETTINGS);
  menuTile("", "Calend\xC3\xA1rio", 0xF8F8FA, SCREEN_CALENDARIO);
  menuTile("", "Radar", 0x126E58, SCREEN_FLIGHT_RADAR);
  menuTile("", "Clima", 0x078BDD, SCREEN_WEATHER);
  menuTile("", "Rel\xC3\xB3gio", 0x22252B, SCREEN_CLOCK);
  menuTile("", "Aeroporto", 0x0B1A2E, SCREEN_AIRPORT);
  menuTile("", "C\xC3\xA9u", 0x1B2C5E, SCREEN_SKY);
  if (lv_obj_t *gdn = menuTile("", "Jardim", 0x2E7A3A, SCREEN_GARDEN)) {
    menuGardenBadge = badge(gdn, 0x2A9BF0, dp(26));       // blue drop: the plant needs water
    lv_obj_t *drop = makeLabel(menuGardenBadge, LV_SYMBOL_TINT, FONT_S, 0xFFFFFF); lv_obj_center(drop);
  }
  menuTile("", "Arte", 0x07112A, SCREEN_ART);
  menuTile("", "F1", 0x15171D, SCREEN_F1);
  menuTile("", "Futebol", 0x167A36, SCREEN_FOOTBALL);

  // unused pages out of the strip; page dots only when there is more than one page
  for (int p = menuPages; p < MAX_PAGES; ++p) { lv_obj_delete(menuGrids[p]); menuGrids[p] = nullptr; }
  for (int p = 0; p < menuPages; ++p) {
    lv_obj_t *d = menuDots[p] = lv_obj_create(mainMenu);
    lv_obj_set_size(d, dp(9), dp(9));
    lv_obj_set_pos(d, SCR_W / 2 - menuPages * dp(10) + p * dp(20) + dp(5), SCR_H - dp(16));
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(d, lv_color_white(), 0);
    lv_obj_set_style_border_width(d, 0, 0);
    lv_obj_set_clickable(d, false);
    lv_obj_set_hidden(d, menuPages < 2);
  }
  showPageDots();
  menuWifi = makeLabel(mainMenu, LV_SYMBOL_WIFI, FONT_S, 0xF07878);       // small, top-right
  lv_obj_align(menuWifi, LV_ALIGN_TOP_RIGHT, -dp(8), dp(4));
}

static void menuOnEnter() { lv_obj_scroll_to_x(menuStrip, menuCurPage * SCR_W, LV_ANIM_OFF); }

const ScreenLifecycle kMenuScreen = {
  SCREEN_MENU, "menu", &mainMenu, buildMenuScreen, menuOnEnter, nullptr, renderMenu,
  nullptr, 0, 0, nullptr, 0, nullptr,
};
