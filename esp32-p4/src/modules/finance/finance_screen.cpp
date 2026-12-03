// Finance screen, P4 5" (1280x720 landscape). Same look as the S3 (dark cards, trend border,
// sparkline with area fill, previous-close dashed line), but every asset fits at once in a
// grid (up to 8: 4x2) with a bigger, more detailed chart (grid, day high/low, open/now).
// Tap a card = refresh that quote; hold = full detail: 1D..1A tabs, large chart with price
// and time axes, period high/low markers, a crosshair that follows the finger, and extra
// statistics (period change, amplitude, average, swing, 52-week position).
#include "app_screens.h"
#include "core/screen_registry.h"
#include "core/board.h"
#include "core/fonts_p4.h"
#include "modules/finance/finance.h"
#include "services/psram_alloc.h"
#include <WiFi.h>
#include <time.h>
#include <math.h>
#include <esp_heap_caps.h>

enum : uint8_t { FIN_JOB_ALL = JOB_UPDATE, FIN_JOB_ONE, FIN_JOB_DETAIL };   // = kFinanceJobs order

static constexpr uint32_t UP = 0x35D879, DOWN = 0xFF5555, GREY = 0xAEB0B8, CARD_BG = 0x151719;
static constexpr int TOP = 92, MARGIN = 20, GAP = 18, PAD = 18;

static lv_obj_t *financeView, *financeGrid, *financeStatusLabel;
struct Card {
  lv_obj_t *box, *header, *sub, *age, *value, *delta, *plot, *fillImg, *line, *base, *dot, *hiLbl, *loLbl, *t0Lbl, *t1Lbl;
  uint16_t *fillBuf; size_t fillCap; lv_image_dsc_t fillDsc;
  int pw, ph, pricePx;
  lv_point_precise_t pts[FINANCE_HISTORY], basePts[2];
};
static Card cards[FINANCE_MAX_ASSETS];
static uint8_t builtCount = 0;
static uint32_t builtConfigVersion = UINT32_MAX, renderedFinanceVersion = UINT32_MAX, lastFinanceAgeRender = 0;

static void openDetail(int index);
static void detailRender(bool financeChanged);
static void closeDetail();
static void buildDetailPanel();

static inline uint16_t to565(uint32_t c) {
  return (uint16_t)((((c >> 16) & 0xF8) << 8) | (((c >> 8) & 0xFC) << 3) | ((c & 0xFF) >> 3));
}
// Area under a polyline: vertical fade from `color` (alpha a0 at the curve) to the background.
static void drawAreaFill(uint16_t *buf, int w, int h, const lv_point_precise_t *pts, int n,
                         uint32_t bg, uint32_t color, uint8_t a0) {
  const int br = (bg >> 16) & 255, bgc = (bg >> 8) & 255, bb = bg & 255;
  const int fr = (color >> 16) & 255, fg = (color >> 8) & 255, fb = color & 255;
  auto px = [&](int a) -> uint16_t {
    const int r = br + (fr - br) * a / 255, g = bgc + (fg - bgc) * a / 255, b = bb + (fb - bb) * a / 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
  };
  const uint16_t bgPx = px(0);
  for (int i = 0; i < w * h; ++i) buf[i] = bgPx;
  if (n < 2) return;
  int seg = 0;
  for (int x = 0; x < w; ++x) {
    while (seg < n - 2 && pts[seg + 1].x < x) ++seg;
    const float x0 = pts[seg].x, x1 = pts[seg + 1].x;
    if (x < x0 || x > pts[n - 1].x) continue;
    const float t = x1 > x0 ? (x - x0) / (x1 - x0) : 0;
    int top = (int)(pts[seg].y + (pts[seg + 1].y - pts[seg].y) * t);
    if (top < 0) top = 0;
    if (top >= h) continue;
    const int span = h - top;
    for (int y = top; y < h; ++y) buf[y * w + x] = px(a0 * (h - y) / span);
  }
}
// Faint dotted horizontal grid, only on plain background pixels.
static void drawGrid(uint16_t *buf, int w, int h, int lines, uint32_t bg, uint32_t col) {
  const uint16_t b = to565(bg), c = to565(col);
  for (int g = 1; g <= lines; ++g) {
    uint16_t *row = buf + (g * h / (lines + 1)) * w;
    for (int x = 0; x < w; x += 3) if (row[x] == b) row[x] = c;
  }
}

// Width of an ASCII price string in a font (sum of glyph advances, with kerning).
static int textWidth(const char *t, const lv_font_t *f) {
  int w = 0;
  for (const char *p = t; *p; ++p) w += lv_font_get_glyph_width(f, (uint8_t)p[0], (uint8_t)p[1]);
  return w;
}

static void formatPrice(float v, char *out, size_t size) {
  if (v >= 10000) snprintf(out, size, "%.0f", v);
  else if (v >= 1) snprintf(out, size, "%.2f", v);
  else snprintf(out, size, "%.4f", v);
}

static lv_point_t pressAt;                                 // where the card press started
static void refreshQuoteEvent(lv_event_t *event) {
  const intptr_t index = (intptr_t)lv_event_get_user_data(event);
  if (index < 0 || index >= builtCount) return;
  { lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);               // a swipe, not a tap
    if (LV_ABS(p.x - pressAt.x) > 24 || LV_ABS(p.y - pressAt.y) > 24) return; }
  financeSingleIndex = (int8_t)index;
  postScreenJob(FIN_JOB_ONE);
}

static lv_obj_t *plainBox(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_scrollable(o, false); lv_obj_set_clickable(o, false);
  return o;
}
static lv_obj_t *dashedLine(lv_obj_t *parent, int w, int h) {
  lv_obj_t *l = lv_line_create(parent);
  lv_obj_set_size(l, w, h); lv_obj_set_pos(l, 0, 0);
  lv_obj_set_style_line_width(l, 2, 0);
  lv_obj_set_style_line_dash_width(l, 8, 0); lv_obj_set_style_line_dash_gap(l, 6, 0);
  lv_obj_set_style_line_color(l, lv_color_hex(0x8A909C), 0); lv_obj_set_style_line_opa(l, LV_OPA_60, 0);
  lv_obj_set_hidden(l, true);
  return l;
}
static lv_obj_t *dotObj(lv_obj_t *parent, int d) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_set_size(o, d, d); lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(o, 0, 0); lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_clickable(o, false); lv_obj_set_scrollable(o, false); lv_obj_set_hidden(o, true);
  return o;
}

static void buildCard(int i, int x, int y, int w, int h, bool tall) {
  Card &k = cards[i];
  lv_obj_t *c = k.box = lv_obj_create(financeGrid);
  lv_obj_set_pos(c, x, y); lv_obj_set_size(c, w, h);
  lv_obj_set_style_bg_color(c, lv_color_hex(CARD_BG), 0); lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(c, 30, 0); lv_obj_set_style_border_width(c, 3, 0);
  lv_obj_set_style_border_color(c, lv_color_hex(0x45484D), 0);
  lv_obj_set_style_shadow_width(c, 0, 0); lv_obj_set_style_pad_all(c, 0, 0);
  lv_obj_set_scrollable(c, false); lv_obj_set_clickable(c, true);
  lv_obj_add_event_cb(c, refreshQuoteEvent, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
  // Hold = detail, only if the finger stayed put (the row no longer scrolls, so LVGL would
  // not cancel the long press of a slow swipe by itself).
  lv_obj_add_event_cb(c, [](lv_event_t *) { lv_indev_get_point(lv_indev_active(), &pressAt); },
                      LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(c, [](lv_event_t *e) {
    lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
    if (LV_ABS(p.x - pressAt.x) > 24 || LV_ABS(p.y - pressAt.y) > 24) return;
    openDetail((int)(intptr_t)lv_event_get_user_data(e));
  }, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
  const int inner = w - 2 * PAD;
  k.header = makeLabel(c, "", fontP4(28), GREY);
  lv_obj_set_pos(k.header, PAD, PAD); lv_obj_set_width(k.header, inner - 110);
  lv_label_set_long_mode(k.header, LV_LABEL_LONG_DOT);
  k.age = makeLabel(c, T("hora n/d", "time n/a"), fontP4(22), 0x9299A5);
  lv_obj_set_width(k.age, 110); lv_obj_set_pos(k.age, w - PAD - 110, PAD + 4);
  lv_obj_set_style_text_align(k.age, LV_TEXT_ALIGN_RIGHT, 0);
  k.sub = makeLabel(c, "", fontP4(22), 0x8A8F99);
  lv_obj_set_pos(k.sub, PAD, PAD + 36); lv_obj_set_width(k.sub, inner);
  lv_obj_set_hidden(k.sub, !tall);                         // small grid cards: room for a big price
  lv_label_set_long_mode(k.sub, LV_LABEL_LONG_DOT);
  // the price is the star: as big as the card allows (renderCard shrinks it to fit the width)
  k.pricePx = tall ? 100 : 72;
  const int vy = tall ? PAD + 62 : PAD + 38;
  k.value = makeLabel(c, "", fontP4(k.pricePx), 0xFFFFFF);
  lv_obj_set_pos(k.value, PAD - 4, vy);
  const int deltaPx = tall ? 34 : 30;                      // change line: a bit bigger than the captions
  k.delta = makeLabel(c, "", fontP4(deltaPx), UP);
  lv_obj_set_pos(k.delta, PAD, vy + k.pricePx * 23 / 20);

  // chart: anchored to the bottom (axis captions under it), with breathing room under the
  // delta line and a capped height so it does not climb up to the price.
  const int top = vy + k.pricePx * 23 / 20 + deltaPx + 56;   // delta + gap (hi label sits in it)
  k.pw = inner; k.ph = h - top - PAD - 26;
  const int maxH = tall ? inner * 50 / 100 : inner * 40 / 100;
  if (k.ph > maxH) k.ph = maxH;
  if (k.ph < 40) k.ph = 40;
  const int py = h - PAD - 26 - k.ph;
  k.plot = plainBox(c);
  lv_obj_set_pos(k.plot, PAD, py); lv_obj_set_size(k.plot, k.pw, k.ph);
  const size_t need = (size_t)k.pw * k.ph * 2;
  if (k.fillCap < need) { if (k.fillBuf) heap_caps_free(k.fillBuf); k.fillBuf = (uint16_t *)psramMalloc(need); k.fillCap = k.fillBuf ? need : 0; }
  k.fillImg = nullptr;
  if (k.fillBuf) {
    k.fillDsc = {};
    k.fillDsc.header.magic = LV_IMAGE_HEADER_MAGIC; k.fillDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    k.fillDsc.header.w = k.pw; k.fillDsc.header.h = k.ph; k.fillDsc.header.stride = k.pw * 2;
    k.fillDsc.data_size = need; k.fillDsc.data = (const uint8_t *)k.fillBuf;
    drawAreaFill(k.fillBuf, k.pw, k.ph, nullptr, 0, CARD_BG, UP, 0);
    k.fillImg = lv_image_create(k.plot); lv_image_set_src(k.fillImg, &k.fillDsc); lv_obj_set_pos(k.fillImg, 0, 0);
  }
  k.base = dashedLine(k.plot, k.pw, k.ph);
  k.line = lv_line_create(k.plot);
  lv_obj_set_size(k.line, k.pw, k.ph); lv_obj_set_pos(k.line, 0, 0);
  lv_obj_set_style_line_width(k.line, 4, 0); lv_obj_set_style_line_rounded(k.line, true, 0);
  lv_obj_set_style_line_color(k.line, lv_color_hex(UP), 0);
  k.dot = dotObj(k.plot, 14);
  k.hiLbl = makeLabel(c, "", fontP4(20), 0x8A8F99);
  lv_obj_set_width(k.hiLbl, inner); lv_obj_set_style_text_align(k.hiLbl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(k.hiLbl, PAD, py - 28);
  k.loLbl = makeLabel(c, "", fontP4(20), 0x8A8F99);
  lv_obj_set_width(k.loLbl, inner / 2); lv_obj_set_style_text_align(k.loLbl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(k.loLbl, PAD + inner / 2, py + k.ph + 2);
  k.t0Lbl = makeLabel(c, "", fontP4(20), 0x6F7686);
  lv_obj_set_pos(k.t0Lbl, PAD, py + k.ph + 2);
}

// Layout (Preferences "finLayout"):
//   grade:     everything at once. 1-4 assets: one row of tall cards; 5-6: 3x2; 7-8: 4x2.
//   carrossel: tall cards, 3 on screen, the rest by sliding sideways (like the S3).
// Chosen on the web page (card Finance), only shown for this board.
static bool carousel = false;
static int cardStep = 0, maxFirstCard = 0, firstCard = 0;                // carousel snapping
static void rebuildFinanceCards() {
  uint8_t count;
  xSemaphoreTake(finMtx, portMAX_DELAY);
  count = fin.assetCount;
  builtConfigVersion = fin.configVersion;
  xSemaphoreGive(finMtx);
  carousel = prefs.getUChar("finLayout", 0) == 1;
  lv_obj_clean(financeGrid);
  lv_obj_scroll_to_x(financeGrid, 0, LV_ANIM_OFF);
  const int gw = SCR_W - 2 * MARGIN, gh = SCR_H - TOP - MARGIN;
  const bool slide = carousel && count > 3;
  lv_obj_set_scrollable(financeGrid, slide);
  int rows, cols;
  if (slide) { rows = 1; cols = count; }
  else { rows = count > 4 ? 2 : 1; cols = rows == 1 ? (count ? count : 1) : (count + 1) / 2; }
  const int w = slide ? (gw - 2 * GAP) / 3 : (gw - (cols - 1) * GAP) / cols, h = (gh - (rows - 1) * GAP) / rows;
  cardStep = slide ? w + GAP : 0;
  maxFirstCard = slide ? count - 3 : 0;
  firstCard = 0;
  for (int i = 0; i < count; ++i)
    buildCard(i, (i % cols) * (w + GAP), (i / cols) * (h + GAP), w, h, rows == 1);
  builtCount = count;
  renderedFinanceVersion = UINT32_MAX;
  lastFinanceAgeRender = 0;
}

static void buildFinanceScreen(lv_obj_t *scr) {
  financeView = lv_obj_create(scr); lv_obj_set_size(financeView, SCR_W, SCR_H); lv_obj_set_pos(financeView, 0, 0);
  lv_obj_set_hidden(financeView, true);
  lv_obj_set_style_bg_color(financeView, lv_color_hex(0x050E24), 0); lv_obj_set_style_bg_grad_color(financeView, lv_color_hex(0x0B2A6B), 0);
  lv_obj_set_style_bg_grad_dir(financeView, LV_GRAD_DIR_VER, 0); lv_obj_set_style_bg_opa(financeView, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(financeView, 0, 0); lv_obj_set_style_pad_all(financeView, 0, 0); lv_obj_set_scrollable(financeView, false);
  financeGrid = plainBox(financeView);
  lv_obj_set_pos(financeGrid, MARGIN, TOP); lv_obj_set_size(financeGrid, SCR_W - 2 * MARGIN, SCR_H - TOP - MARGIN);
  lv_obj_set_scroll_dir(financeGrid, LV_DIR_HOR);
  // Own snapping (LVGL's START snap scrolled past the end and left only the last card on
  // screen): when the scroll stops, align to the nearest card, never beyond the last page.
  // Carousel by swipe: the cards do not follow the finger (redrawing the whole row every
  // frame is what made it heavy); a swipe moves one card with a short animation.
  lv_obj_set_scroll_dir(financeGrid, LV_DIR_NONE);
  lv_obj_add_event_cb(financeGrid, [](lv_event_t *) {
    if (cardStep <= 0) return;
    const lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
    if (d == LV_DIR_LEFT && firstCard < maxFirstCard) firstCard++;
    else if (d == LV_DIR_RIGHT && firstCard > 0) firstCard--;
    else return;
    lv_obj_scroll_to_x(financeGrid, firstCard * cardStep, LV_ANIM_ON);
    lv_indev_wait_release(lv_indev_active());               // no tap/hold from the same touch
  }, LV_EVENT_GESTURE, nullptr);
  lv_obj_set_scrollbar_mode(financeGrid, LV_SCROLLBAR_MODE_OFF);
  lv_obj_remove_flag(financeGrid, LV_OBJ_FLAG_GESTURE_BUBBLE);
  rebuildFinanceCards();
  lv_obj_t *title = makeLabel(financeView, T("Finanças", "Finance"), FONT_M, 0xFFFFFF);
  lv_obj_set_pos(title, dp(54), 22);
  financeStatusLabel = makeLabel(financeView, T("Aguardando cotações da API", "Waiting for API quotes"), FONT_S, GREY);
  lv_obj_set_width(financeStatusLabel, 900); lv_obj_set_style_text_align(financeStatusLabel, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(financeStatusLabel, SCR_W - MARGIN - 900, 30);
  addBackButton(financeView);
  buildDetailPanel();
}

static void financeOnEnter() {
  if (financeGrid) lv_obj_scroll_to_x(financeGrid, 0, LV_ANIM_OFF);   // always start at the first cards
  renderedFinanceVersion = UINT32_MAX;
  lastFinanceAgeRender = 0;
}

static void renderCard(int i, const FinanceAsset &a, const char *cur, bool ok, float price, bool dOk, float d,
                       const float *hist, int n, float prev) {
  Card &k = cards[i];
  char name[24], header[40], text[40];
  financeDisplayName(a.symbol, name, sizeof name);
  const char *sym = currencySymbol(cur);
  if (*sym) snprintf(header, sizeof header, "%s  %s", sym, name); else snprintf(header, sizeof header, "%s", name);
  setLabelIfChanged(k.header, header);
  if (a.label[0]) setLabelIfChanged(k.sub, a.label);
  else if (cur[0]) { snprintf(text, sizeof text, T("Cotação em %s", "Quote at %s"), cur); setLabelIfChanged(k.sub, text); }
  else setLabelIfChanged(k.sub, a.symbol);
  if (ok) {
    formatPrice(price, text, sizeof text);
    // biggest step whose real width (measured with that font) fits the card
    static const int kSteps[] = {100, 84, 72, 60, 48};
    const int avail = lv_obj_get_width(k.box) - 2 * PAD + 4;
    int px = 48;
    for (int st : kSteps) {
      if (st > k.pricePx) continue;
      if (textWidth(text, fontP4(st)) <= avail) { px = st; break; }
    }
    const lv_font_t *f = fontP4(px);
    if (lv_obj_get_style_text_font(k.value, LV_PART_MAIN) != f) lv_obj_set_style_text_font(k.value, f, 0);
    setLabelIfChanged(k.value, text);
  } else setLabelIfChanged(k.value, "");
  const uint32_t lineHex = dOk && d < 0 ? DOWN : UP;
  const lv_color_t trend = lv_color_hex(dOk ? lineHex : GREY);
  setColorIfChanged(k.header, LV_STYLE_TEXT_COLOR, trend);
  setColorIfChanged(k.box, LV_STYLE_BORDER_COLOR, dOk ? trend : lv_color_hex(0x45484D));
  if (dOk) {
    if (ok && prev > 0) {
      char v[20]; formatPrice(fabsf(price - prev), v, sizeof v);
      snprintf(text, sizeof text, "%s %+.2f%%   %s%s", d >= 0 ? LV_SYMBOL_UP : LV_SYMBOL_DOWN, d, price >= prev ? "+" : "-", v);
    } else snprintf(text, sizeof text, "%s %+.2f%%", d >= 0 ? LV_SYMBOL_UP : LV_SYMBOL_DOWN, d);
    setLabelIfChanged(k.delta, text);
    lv_obj_set_style_text_color(k.delta, lv_color_hex(lineHex), 0);
  } else setLabelIfChanged(k.delta, "");
  setColorIfChanged(k.line, LV_STYLE_LINE_COLOR, lv_color_hex(lineHex));
  if (n > 1) {
    float lo = hist[0], hi = lo, dlo = lo, dhi = lo;
    for (int j = 1; j < n; j++) { lo = fminf(lo, hist[j]); hi = fmaxf(hi, hist[j]); }
    dlo = lo; dhi = hi;
    const bool base = prev > 0 && isfinite(prev);
    if (base) { lo = fminf(lo, prev); hi = fmaxf(hi, prev); }
    if (hi - lo < 0.0001f) hi = lo + 0.0001f;
    const int m = 8, span = k.ph - 2 * m;
    auto yOf = [&](float v) { return (int32_t)(m + (hi - v) * span / (hi - lo)); };
    for (int j = 0; j < n; j++) { k.pts[j].x = j * (k.pw - 8) / (n - 1) + 2; k.pts[j].y = yOf(hist[j]); }
    lv_line_set_points(k.line, k.pts, n);
    if (base) {
      const int32_t by = yOf(prev);
      k.basePts[0] = {0, by}; k.basePts[1] = {k.pw - 1, by};
      lv_line_set_points(k.base, k.basePts, 2); lv_obj_set_hidden(k.base, false);
    } else lv_obj_set_hidden(k.base, true);
    const lv_point_precise_t &last = k.pts[n - 1];
    lv_obj_set_style_bg_color(k.dot, lv_color_hex(lineHex), 0);
    lv_obj_set_pos(k.dot, (int)last.x - 7, (int)last.y - 7); lv_obj_set_hidden(k.dot, false);
    if (k.fillImg) {
      drawAreaFill(k.fillBuf, k.pw, k.ph, k.pts, n, CARD_BG, lineHex, 80);
      drawGrid(k.fillBuf, k.pw, k.ph, 3, CARD_BG, 0x2A2E35);
      lv_obj_invalidate(k.fillImg);
    }
    char v[20];
    formatPrice(dhi, v, sizeof v); snprintf(text, sizeof text, T("máx %s", "high %s"), v); setLabelIfChanged(k.hiLbl, text);
    formatPrice(dlo, v, sizeof v); snprintf(text, sizeof text, T("mín %s", "low %s"), v); setLabelIfChanged(k.loLbl, text);
    setLabelIfChanged(k.t0Lbl, T("abertura → agora", "open → now"));
  } else {
    lv_line_set_points(k.line, NULL, 0);
    lv_obj_set_hidden(k.base, true); lv_obj_set_hidden(k.dot, true);
    setLabelIfChanged(k.hiLbl, ""); setLabelIfChanged(k.loLbl, ""); setLabelIfChanged(k.t0Lbl, "");
    if (k.fillImg) { drawAreaFill(k.fillBuf, k.pw, k.ph, nullptr, 0, CARD_BG, lineHex, 0); lv_obj_invalidate(k.fillImg); }
  }
}

// UI thread, active Finance screen only (500 ms tick).
static void updateFinanceScreen() {
  static float fx[FINANCE_MAX_ASSETS], delta[FINANCE_MAX_ASSETS], hist[FINANCE_MAX_ASSETS][FINANCE_HISTORY], prevClose[FINANCE_MAX_ASSETS];
  static bool fxok[FINANCE_MAX_ASSETS], deltaOk[FINANCE_MAX_ASSETS];
  static uint8_t histN[FINANCE_MAX_ASSETS];
  static uint32_t quoteEpoch[FINANCE_MAX_ASSETS];
  static FinanceAsset assets[FINANCE_MAX_ASSETS];
  static char currency[FINANCE_MAX_ASSETS][4];
  uint8_t successCount, count;
  bool refreshing;
  uint32_t lastSuccessMs, version, configVersion;
  xSemaphoreTake(finMtx, portMAX_DELAY);
  configVersion = fin.configVersion;
  xSemaphoreGive(finMtx);
  if (configVersion != builtConfigVersion) rebuildFinanceCards();

  xSemaphoreTake(finMtx, portMAX_DELAY);
  count = fin.assetCount;
  memcpy(assets, fin.assets, sizeof assets); memcpy(currency, fin.currency, sizeof currency);
  memcpy(fx, fin.price, sizeof fx); memcpy(fxok, fin.havePrice, sizeof fxok);
  memcpy(delta, fin.changePct, sizeof delta); memcpy(deltaOk, fin.haveChange, sizeof deltaOk);
  memcpy(hist, fin.history, sizeof hist); memcpy(histN, fin.historyCount, sizeof histN);
  memcpy(prevClose, fin.previousClose, sizeof prevClose);
  refreshing = fin.refreshing; successCount = fin.successCount; lastSuccessMs = fin.lastSuccessMs;
  version = fin.version;
  memcpy(quoteEpoch, fin.quoteEpoch, sizeof quoteEpoch);
  xSemaphoreGive(finMtx);
  if (count > builtCount) count = builtCount;

  bool anyOk = false;
  for (int i = 0; i < count; ++i) anyOk |= fxok[i];
  const bool changed = renderedFinanceVersion != version;
  if (changed) {
    for (int i = 0; i < count; i++)
      renderCard(i, assets[i], currency[i], fxok[i], fx[i], deltaOk[i], delta[i], hist[i], histN[i], prevClose[i]);
    renderedFinanceVersion = version;
  }
  char status[64];
  const uint32_t ageMin = lastSuccessMs ? (millis() - lastSuccessMs) / 60000UL : 0;
  const time_t nowEpoch = time(nullptr);
  if (refreshing) snprintf(status, sizeof status, T("Atualizando cotações...", "Updating quotes..."));
  else if (!anyOk) snprintf(status, sizeof status, T("Aguardando cotações da API", "Waiting for API quotes"));
  else if (successCount < count) snprintf(status, sizeof status, T("Falha parcial da API · dados mantidos", "Partial API failure · data kept"));
  else if (ageMin == 0) snprintf(status, sizeof status, T("Consulta à API: agora · segure um card para detalhes", "API checked: now · hold a card for details"));
  else snprintf(status, sizeof status, T("Consulta à API: há %lu min", "API checked: %lu min ago"), (unsigned long)ageMin);
  setLabelIfChanged(financeStatusLabel, status);
  setColorIfChanged(financeStatusLabel, LV_STYLE_TEXT_COLOR, lv_color_hex(refreshing ? 0x78D7FF : (successCount < count && anyOk ? 0xFFD477 : GREY)));
  if (lastFinanceAgeRender == 0 || millis() - lastFinanceAgeRender >= 30000UL) {
    lastFinanceAgeRender = millis();
    for (int i = 0; i < count; ++i) {
      char t[24];
      const uint32_t qe = quoteEpoch[i];
      if (!fxok[i]) snprintf(t, sizeof t, "%s", T("n/d", "n/a"));
      else if (!qe || nowEpoch < 1700000000 || nowEpoch < (time_t)qe) snprintf(t, sizeof t, T("hora n/d", "time n/a"));
      else {
        const uint32_t s = (uint32_t)(nowEpoch - (time_t)qe);
        if (s < 60) snprintf(t, sizeof t, T("agora", "now"));
        else if (s < 3600) snprintf(t, sizeof t, T("há %lum", "%lum ago"), (unsigned long)(s / 60));
        else if (s < 86400) snprintf(t, sizeof t, T("há %luh", "%luh ago"), (unsigned long)(s / 3600));
        else snprintf(t, sizeof t, T("há %lud", "%lud ago"), (unsigned long)(s / 86400));
      }
      setLabelIfChanged(cards[i].age, t);
      const uint32_t s = qe && nowEpoch > (time_t)qe ? (uint32_t)(nowEpoch - (time_t)qe) : 0;
      lv_obj_set_style_text_color(cards[i].age, lv_color_hex(s >= 900 ? 0xFFD477 : 0x9299A5), 0);
    }
  }
  detailRender(changed);
}

// ================================================================ detail
static constexpr int CH_X = 24, CH_Y = 262, CH_W = 860, CH_H = 360;     // chart area
static constexpr int AX_X = CH_X + CH_W + 10;                         // price axis labels
static constexpr int ST_X = 1010, ST_W = SCR_W - ST_X - 24;            // statistics column
static constexpr int Y_TICKS = 5, X_TICKS = 5, N_STATS = 13;
static constexpr uint32_t DETAIL_BG = 0x0A1122;
static lv_obj_t *dPanel, *dName, *dSub, *dState, *dPrice, *dChange, *dTabs, *dChartImg, *dLine, *dBase, *dBaseLbl, *dDot,
                *dLoading, *dPeriod, *dStatVal[N_STATS], *dYLbl[Y_TICKS], *dXLbl[X_TICKS], *dHiDot, *dLoDot, *dHiLbl, *dLoLbl,
                *dTouch, *dCrossV, *dCrossDot, *dTip, *dWkBar, *dWkFill, *dWkMark, *dWkLo, *dWkHi;
static uint16_t *dChartBuf;
static lv_image_dsc_t dChartDsc;
static lv_point_precise_t dPts[FIN_DETAIL_POINTS], dBasePts[2];
static int dIndex = -1;
static uint8_t dRange = 0;
static uint32_t dShownVersion = UINT32_MAX, dRequestedMs = 0, dLineHex = UP;
static float dPrev = NAN, dLo = 0, dHi = 1;
static FinanceDetail dData;
static char dCur[4];

static const char *statCaption(int i) {
  static const char *const pt[N_STATS] = {"Fech. anterior", "Abertura", "Máx. do dia", "Mín. do dia",
                                          "Máx. período", "Mín. período", "Máx. 52 sem.", "Mín. 52 sem.",
                                          "Var. período", "Amplitude", "Média período", "Oscilação média", "Pontos"};
  static const char *const en[N_STATS] = {"Prev. close", "Open", "Day high", "Day low", "Period high", "Period low",
                                          "52-wk high", "52-wk low", "Period change", "Range", "Period average",
                                          "Avg. swing", "Points"};
  return gLang == LANG_EN ? en[i] : pt[i];
}
static bool detailOpen() { return dPanel && !lv_obj_is_hidden(dPanel); }
static void closeDetail() { if (dPanel) { lv_obj_set_hidden(dPanel, true); dIndex = -1; } }

static void requestDetail() {
  if (dIndex < 0) return;
  xSemaphoreTake(finMtx, portMAX_DELAY);
  snprintf(financeDetailWant.symbol, sizeof financeDetailWant.symbol, "%s", fin.assets[dIndex].symbol);
  financeDetailWant.range = dRange;
  xSemaphoreGive(finMtx);
  dRequestedMs = millis();
  lv_label_set_text(dLoading, T("carregando...", "loading..."));
  lv_obj_set_hidden(dLoading, false);
  postScreenJob(FIN_JOB_DETAIL);
}

static void fmtTime(uint32_t epoch, uint8_t range, char *out, size_t n, bool full = false) {
  if (!epoch) { out[0] = 0; return; }
  const time_t t = (time_t)epoch;
  struct tm tm; localtime_r(&t, &tm);
  if (range == 0) strftime(out, n, full ? "%d/%m %H:%M" : "%H:%M", &tm);
  else if (range == 1) strftime(out, n, "%d/%m %H:%M", &tm);
  else strftime(out, n, "%d/%m/%y", &tm);
}
static uint32_t timeAt(int j) {               // candles evenly spread between t0 and t1 (approximate)
  const int n = dData.count;
  if (!dData.ok || n < 2 || !dData.t0 || dData.t1 <= dData.t0) return 0;
  return dData.t0 + (uint32_t)((uint64_t)(dData.t1 - dData.t0) * j / (n - 1));
}

static void placeLabelNear(lv_obj_t *l, int x, int y, bool above) {
  lv_obj_update_layout(l);
  const int w = lv_obj_get_width(l), h = lv_obj_get_height(l);
  int lx = CH_X + x - w / 2, ly = CH_Y + y + (above ? -h - 10 : 10);
  lx = LV_CLAMP(CH_X, lx, CH_X + CH_W - w);
  ly = LV_CLAMP(CH_Y, ly, CH_Y + CH_H - h);
  lv_obj_set_pos(l, lx, ly);
}

static void drawDetailChart(uint32_t lineHex) {
  dLineHex = lineHex;
  const int n = dData.ok ? dData.count : 0;
  float lo = dData.periodLow, hi = dData.periodHigh;
  const float ref = dData.range == 0 ? dPrev : dData.rangeRef;
  const bool base = n > 1 && isfinite(ref) && ref > 0;
  if (base) { lo = fminf(lo, ref); hi = fmaxf(hi, ref); }
  if (hi - lo < 0.0001f) { hi += 0.00005f; lo -= 0.00005f; }
  const float pad = (hi - lo) * 0.10f; lo -= pad; hi += pad;
  dLo = lo; dHi = hi;
  auto yOf = [&](float v) { return (int32_t)((hi - v) * (CH_H - 1) / (hi - lo)); };
  int iMin = 0, iMax = 0;
  for (int j = 0; j < n; ++j) {
    dPts[j].x = n > 1 ? j * (CH_W - 1) / (n - 1) : 0; dPts[j].y = yOf(dData.series[j]);
    if (dData.series[j] < dData.series[iMin]) iMin = j;
    if (dData.series[j] > dData.series[iMax]) iMax = j;
  }
  if (dChartBuf) {
    drawAreaFill(dChartBuf, CH_W, CH_H, dPts, n > 1 ? n : 0, DETAIL_BG, lineHex, 90);
    drawGrid(dChartBuf, CH_W, CH_H, Y_TICKS - 1, DETAIL_BG, 0x1F2A44);
    const uint16_t b = to565(DETAIL_BG), g = to565(0x1F2A44);           // vertical grid at the time ticks
    for (int t = 1; t < X_TICKS - 1; ++t) {
      const int x = t * (CH_W - 1) / (X_TICKS - 1);
      for (int y = 0; y < CH_H; y += 3) if (dChartBuf[y * CH_W + x] == b) dChartBuf[y * CH_W + x] = g;
    }
    lv_obj_invalidate(dChartImg);
  }
  char v[24];
  for (int t = 0; t < Y_TICKS; ++t) {                                    // price axis
    const float val = hi - (hi - lo) * t / (Y_TICKS - 1);
    if (n > 1) formatPrice(val, v, sizeof v); else v[0] = 0;
    setLabelIfChanged(dYLbl[t], v);
    lv_obj_set_pos(dYLbl[t], AX_X, CH_Y + t * (CH_H - 1) / (Y_TICKS - 1) - 13);
  }
  for (int t = 0; t < X_TICKS; ++t) {                                    // time axis
    fmtTime(n > 1 ? timeAt(t * (n - 1) / (X_TICKS - 1)) : 0, dData.range, v, sizeof v);
    setLabelIfChanged(dXLbl[t], v);
    lv_obj_update_layout(dXLbl[t]);
    const int w = lv_obj_get_width(dXLbl[t]);
    const int x = CH_X + t * (CH_W - 1) / (X_TICKS - 1) - (t == 0 ? 0 : t == X_TICKS - 1 ? w : w / 2);
    lv_obj_set_pos(dXLbl[t], x, CH_Y + CH_H + 8);
  }
  lv_obj_set_style_line_color(dLine, lv_color_hex(lineHex), 0);
  if (n > 1) lv_line_set_points(dLine, dPts, n); else lv_line_set_points(dLine, NULL, 0);
  if (base) {
    const int32_t by = yOf(ref);
    dBasePts[0] = {0, by}; dBasePts[1] = {CH_W - 1, by};
    lv_line_set_points(dBase, dBasePts, 2); lv_obj_set_hidden(dBase, false);
    formatPrice(ref, v, sizeof v);
    char t[40]; snprintf(t, sizeof t, "%s %s", dData.range == 0 ? T("fech. ant.", "prev. close") : T("início", "start"), v);
    setLabelIfChanged(dBaseLbl, t);
    lv_obj_set_pos(dBaseLbl, CH_X + 8, CH_Y + LV_CLAMP(0, (int)by - 32, CH_H - 30));
    lv_obj_set_hidden(dBaseLbl, false);
  } else { lv_obj_set_hidden(dBase, true); lv_obj_set_hidden(dBaseLbl, true); }
  if (n > 1) {
    lv_obj_set_style_bg_color(dDot, lv_color_hex(lineHex), 0);
    lv_obj_set_pos(dDot, CH_X + (int)dPts[n - 1].x - 8, CH_Y + (int)dPts[n - 1].y - 8);
    lv_obj_set_hidden(dDot, false);
    lv_obj_set_pos(dHiDot, CH_X + (int)dPts[iMax].x - 6, CH_Y + (int)dPts[iMax].y - 6);
    lv_obj_set_pos(dLoDot, CH_X + (int)dPts[iMin].x - 6, CH_Y + (int)dPts[iMin].y - 6);
    formatPrice(dData.series[iMax], v, sizeof v); setLabelIfChanged(dHiLbl, v);
    formatPrice(dData.series[iMin], v, sizeof v); setLabelIfChanged(dLoLbl, v);
    placeLabelNear(dHiLbl, (int)dPts[iMax].x, (int)dPts[iMax].y, true);
    placeLabelNear(dLoLbl, (int)dPts[iMin].x, (int)dPts[iMin].y, false);
    for (lv_obj_t *o : {dHiDot, dLoDot, dHiLbl, dLoLbl}) lv_obj_set_hidden(o, false);
  } else for (lv_obj_t *o : {dDot, dHiDot, dLoDot, dHiLbl, dLoLbl}) lv_obj_set_hidden(o, true);
}

static void detailHeader() {
  if (dIndex < 0) return;
  char name[24], sub[64], b[48];
  xSemaphoreTake(finMtx, portMAX_DELAY);
  const FinanceAsset a = fin.assets[dIndex];
  const float price = fin.price[dIndex], prev = fin.previousClose[dIndex], pct = fin.changePct[dIndex];
  const bool have = fin.havePrice[dIndex], haveCh = fin.haveChange[dIndex];
  memcpy(dCur, fin.currency[dIndex], sizeof dCur);
  xSemaphoreGive(finMtx);
  dPrev = prev > 0 ? prev : NAN;
  financeDisplayName(a.symbol, name, sizeof name);
  setLabelIfChanged(dName, a.label[0] ? a.label : name);
  if (dCur[0]) snprintf(sub, sizeof sub, "%s  ·  %s  ·  %s", a.symbol, name, dCur); else snprintf(sub, sizeof sub, "%s", a.symbol);
  setLabelIfChanged(dSub, sub);
  if (have) {
    formatPrice(price, b, sizeof b);
    const char *sym = currencySymbol(dCur);
    char p[56]; if (*sym) snprintf(p, sizeof p, "%s %s", sym, b); else snprintf(p, sizeof p, "%s", b);
    setLabelIfChanged(dPrice, p);
  } else setLabelIfChanged(dPrice, "--");
  if (have && haveCh && prev > 0) {
    char v[20]; const float diff = price - prev;
    formatPrice(fabsf(diff), v, sizeof v);
    snprintf(b, sizeof b, "%s %s%s  (%+.2f%%)  %s", pct >= 0 ? LV_SYMBOL_UP : LV_SYMBOL_DOWN, diff >= 0 ? "+" : "-", v, pct, T("hoje", "today"));
    setLabelIfChanged(dChange, b);
    lv_obj_set_style_text_color(dChange, lv_color_hex(pct >= 0 ? UP : DOWN), 0);
  } else setLabelIfChanged(dChange, "");
  lv_obj_align_to(dChange, dPrice, LV_ALIGN_OUT_RIGHT_BOTTOM, 24, -10);
}

static void detailFill() {
  const int n = dData.ok ? dData.count : 0;
  const bool up = n > 1 ? dData.series[n - 1] >= dData.series[0] : true;
  drawDetailChart(up ? UP : DOWN);
  char b[48];
  const char *const kState[] = {"", T("Mercado aberto", "Market open"), T("Fechado", "Closed"), T("Pré-mercado", "Pre-market"),
                                T("Pós-mercado", "After hours"), T("24 horas", "24 hours")};
  static const uint32_t kStateCol[] = {0, UP, 0x9299A5, 0xFFD477, 0xFFD477, 0x38D6F5};
  const uint8_t ms = dData.ok && dData.market <= FIN_MKT_24H ? dData.market : FIN_MKT_UNKNOWN;
  setLabelIfChanged(dState, kState[ms]);
  lv_obj_set_style_text_color(dState, lv_color_hex(kStateCol[ms]), 0);
  lv_obj_set_style_border_color(dState, lv_color_hex(kStateCol[ms]), 0);
  lv_obj_set_hidden(dState, ms == FIN_MKT_UNKNOWN);
  const float ref = dData.range == 0 ? dPrev : dData.rangeRef;
  const char *const kRangeName[FIN_RANGES] = {T("hoje", "today"), T("5 dias", "5 days"), T("1 mês", "1 month"),
                                              T("6 meses", "6 months"), T("1 ano", "1 year")};
  float pc = NAN, avg = NAN, swing = NAN;
  if (n) {
    double s = 0; for (int j = 0; j < n; ++j) s += dData.series[j];
    avg = (float)(s / n);
  }
  if (n > 1) {
    double s = 0; int c = 0;
    for (int j = 1; j < n; ++j) if (dData.series[j - 1] > 0) { s += fabs(dData.series[j] / dData.series[j - 1] - 1.0); ++c; }
    if (c) swing = (float)(s / c * 100.0);
  }
  if (n && isfinite(ref) && ref > 0) {
    pc = (dData.series[n - 1] - ref) * 100.0f / ref;
    char v[20]; formatPrice(fabsf(dData.series[n - 1] - ref), v, sizeof v);
    snprintf(b, sizeof b, T("Variação em %s: %s%s (%+.2f%%)", "Change over %s: %s%s (%+.2f%%)"), kRangeName[dData.range],
             pc >= 0 ? "+" : "-", v, pc);
    setLabelIfChanged(dPeriod, b);
    lv_obj_set_style_text_color(dPeriod, lv_color_hex(pc >= 0 ? UP : DOWN), 0);
  } else setLabelIfChanged(dPeriod, "");
  const float vals[8] = {dPrev, dData.open, dData.dayHigh, dData.dayLow,
                         dData.ok ? dData.periodHigh : NAN, dData.ok ? dData.periodLow : NAN, dData.wk52High, dData.wk52Low};
  for (int k = 0; k < 8; ++k) {
    if (!isfinite(vals[k]) || vals[k] <= 0) snprintf(b, sizeof b, "-"); else formatPrice(vals[k], b, sizeof b);
    setLabelIfChanged(dStatVal[k], b);
  }
  if (isfinite(pc)) snprintf(b, sizeof b, "%+.2f%%", pc); else snprintf(b, sizeof b, "-");
  setLabelIfChanged(dStatVal[8], b);
  lv_obj_set_style_text_color(dStatVal[8], lv_color_hex(!isfinite(pc) ? 0xEAF2FF : pc >= 0 ? UP : DOWN), 0);
  if (dData.ok && dData.periodLow > 0) snprintf(b, sizeof b, "%.2f%%", (dData.periodHigh - dData.periodLow) * 100.0f / dData.periodLow);
  else snprintf(b, sizeof b, "-");
  setLabelIfChanged(dStatVal[9], b);
  if (isfinite(avg)) formatPrice(avg, b, sizeof b); else snprintf(b, sizeof b, "-");
  setLabelIfChanged(dStatVal[10], b);
  if (isfinite(swing)) snprintf(b, sizeof b, "%.3f%%", swing); else snprintf(b, sizeof b, "-");
  setLabelIfChanged(dStatVal[11], b);
  snprintf(b, sizeof b, "%d", n); setLabelIfChanged(dStatVal[12], b);
  // 52-week position bar
  const float wl = dData.wk52Low, wh = dData.wk52High, p = n ? dData.series[n - 1] : NAN;
  if (isfinite(wl) && isfinite(wh) && wh > wl && isfinite(p)) {
    const float f = LV_CLAMP(0.0f, (p - wl) / (wh - wl), 1.0f);
    lv_obj_set_width(dWkFill, (int)(f * ST_W));
    lv_obj_set_x(dWkMark, (int)(f * (ST_W - 16)));
    char v[20];
    formatPrice(wl, v, sizeof v); setLabelIfChanged(dWkLo, v);
    formatPrice(wh, v, sizeof v); setLabelIfChanged(dWkHi, v);
    lv_obj_set_hidden(dWkBar, false);
  } else lv_obj_set_hidden(dWkBar, true);
  if (dData.ok) lv_obj_set_hidden(dLoading, true);
  else { lv_label_set_text(dLoading, T("sem dados para este período", "no data for this period")); lv_obj_set_hidden(dLoading, false); }
}

static void detailRender(bool financeChanged) {
  if (!detailOpen()) return;
  if (financeChanged) detailHeader();
  bool fresh = false;
  xSemaphoreTake(finMtx, portMAX_DELAY);
  if (financeDetail.version != dShownVersion &&
      !strcmp(financeDetail.symbol, financeDetailWant.symbol) && financeDetail.range == financeDetailWant.range) {
    dData = financeDetail; dShownVersion = financeDetail.version; fresh = true;
  }
  const bool answered = !strcmp(financeDetail.symbol, financeDetailWant.symbol) && financeDetail.range == financeDetailWant.range &&
                        financeDetail.version == dShownVersion;
  xSemaphoreGive(finMtx);
  if (fresh) detailFill();
  else if (!answered && millis() - dRequestedMs > 2000) { dRequestedMs = millis(); postScreenJob(FIN_JOB_DETAIL); }
}

static void openDetail(int index) {
  if (index < 0 || index >= builtCount || !dPanel) return;
  dIndex = index; dRange = 0;
  lv_buttonmatrix_clear_button_ctrl_all(dTabs, LV_BUTTONMATRIX_CTRL_CHECKED);
  lv_buttonmatrix_set_button_ctrl(dTabs, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
  dData = FinanceDetail();
  lv_obj_set_hidden(dState, true);
  setLabelIfChanged(dPeriod, "");
  drawDetailChart(UP);
  for (int k = 0; k < N_STATS; ++k) setLabelIfChanged(dStatVal[k], "-");
  lv_obj_set_hidden(dWkBar, true);
  detailHeader();
  lv_obj_set_hidden(dPanel, false);
  lv_obj_move_foreground(dPanel);
  xSemaphoreTake(finMtx, portMAX_DELAY); dShownVersion = financeDetail.version; xSemaphoreGive(finMtx);
  requestDetail();
}

static void tabEvent(lv_event_t *e) {
  const uint32_t i = lv_buttonmatrix_get_selected_button((lv_obj_t *)lv_event_get_target(e));
  if (i >= FIN_RANGES || i == dRange) return;
  dRange = (uint8_t)i;
  requestDetail();
}

// Crosshair: finger on the chart shows the nearest point's price, time and change.
static void touchEvent(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  const int n = dData.ok ? dData.count : 0;
  if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST || n < 2) {
    for (lv_obj_t *o : {dCrossV, dCrossDot, dTip}) lv_obj_set_hidden(o, true);
    return;
  }
  lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
  const int x = LV_CLAMP(0, (int)p.x - CH_X, CH_W - 1);
  const int j = LV_CLAMP(0, (x * (n - 1) + (CH_W - 1) / 2) / (CH_W - 1), n - 1);
  const int px = (int)dPts[j].x, py = (int)dPts[j].y;
  lv_obj_set_pos(dCrossV, CH_X + px - 1, CH_Y);
  lv_obj_set_style_bg_color(dCrossDot, lv_color_hex(dLineHex), 0);
  lv_obj_set_pos(dCrossDot, CH_X + px - 10, CH_Y + py - 10);
  char v[20], t[24], b[80];
  formatPrice(dData.series[j], v, sizeof v);
  fmtTime(timeAt(j), dData.range, t, sizeof t, true);
  const float ref = dData.range == 0 ? dPrev : dData.rangeRef;
  if (isfinite(ref) && ref > 0) snprintf(b, sizeof b, "%s\n%s  %+.2f%%", t, v, (dData.series[j] - ref) * 100.0f / ref);
  else snprintf(b, sizeof b, "%s\n%s", t, v);
  setLabelIfChanged(dTip, b);
  lv_obj_update_layout(dTip);
  const int w = lv_obj_get_width(dTip);
  int tx = CH_X + px + 20; if (tx + w > CH_X + CH_W) tx = CH_X + px - 20 - w;
  lv_obj_set_pos(dTip, tx, CH_Y + 8);
  for (lv_obj_t *o : {dCrossV, dCrossDot, dTip}) { lv_obj_set_hidden(o, false); lv_obj_move_foreground(o); }
}

static void buildDetailPanel() {
  dPanel = lv_obj_create(financeView);
  lv_obj_set_size(dPanel, SCR_W, SCR_H); lv_obj_set_pos(dPanel, 0, 0);
  lv_obj_set_style_bg_color(dPanel, lv_color_hex(DETAIL_BG), 0); lv_obj_set_style_bg_opa(dPanel, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(dPanel, 0, 0); lv_obj_set_style_radius(dPanel, 0, 0); lv_obj_set_style_pad_all(dPanel, 0, 0);
  lv_obj_set_scrollable(dPanel, false); lv_obj_set_clickable(dPanel, true);

  lv_obj_t *back = lv_button_create(dPanel);                 // same look as the app's back button; closes the detail
  lv_obj_set_size(back, dp(40), dp(34)); lv_obj_set_pos(back, dp(4), dp(4));
  lv_obj_set_style_bg_color(back, lv_color_hex(0x0A1220), 0); lv_obj_set_style_bg_grad_dir(back, LV_GRAD_DIR_NONE, 0);
  lv_obj_set_style_bg_opa(back, LV_OPA_40, 0); lv_obj_set_style_bg_opa(back, LV_OPA_70, LV_STATE_PRESSED);
  lv_obj_set_style_border_color(back, lv_color_hex(0xFFFFFF), 0); lv_obj_set_style_border_opa(back, LV_OPA_30, 0);
  lv_obj_set_style_border_width(back, 1, 0); lv_obj_set_style_radius(back, dp(12), 0);
  lv_obj_set_style_shadow_width(back, 0, 0); lv_obj_set_style_pad_all(back, 0, 0);
  lv_obj_add_event_cb(back, [](lv_event_t *) { closeDetail(); }, LV_EVENT_CLICKED, NULL);
  lv_obj_center(makeLabel(back, LV_SYMBOL_LEFT, &lv_font_montserrat_24, 0xFFFFFF));

  dName = makeLabel(dPanel, "", fontP4(40), 0xFFFFFF);
  lv_obj_set_pos(dName, dp(54), 8); lv_obj_set_width(dName, 760); lv_label_set_long_mode(dName, LV_LABEL_LONG_DOT);
  dSub = makeLabel(dPanel, "", fontP4(24), 0x8FA3C4); lv_obj_set_pos(dSub, dp(54), 58);
  dState = makeLabel(dPanel, "", fontP4(24), 0x9299A5);
  lv_obj_set_style_border_width(dState, 2, 0); lv_obj_set_style_radius(dState, 18, 0);
  lv_obj_set_style_pad_hor(dState, 16, 0); lv_obj_set_style_pad_ver(dState, 6, 0);
  lv_obj_align(dState, LV_ALIGN_TOP_RIGHT, -24, 18);
  dPrice = makeLabel(dPanel, "--", fontP4(76), 0xEEEEEE); lv_obj_set_pos(dPrice, 24, 96);
  dChange = makeLabel(dPanel, "", fontP4(32), UP);

  static const char *kTabs[] = {"1D", "5D", "1M", "6M", "1A", ""};
  dTabs = lv_buttonmatrix_create(dPanel);
  lv_buttonmatrix_set_map(dTabs, kTabs);
  lv_buttonmatrix_set_button_ctrl_all(dTabs, LV_BUTTONMATRIX_CTRL_CHECKABLE);
  lv_buttonmatrix_set_one_checked(dTabs, true);
  lv_buttonmatrix_set_button_ctrl(dTabs, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
  lv_obj_set_size(dTabs, 560, 56); lv_obj_set_pos(dTabs, CH_X, 192);
  lv_obj_set_style_bg_opa(dTabs, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(dTabs, 0, 0);
  lv_obj_set_style_pad_all(dTabs, 0, 0); lv_obj_set_style_pad_column(dTabs, 12, 0);
  lv_obj_set_style_bg_color(dTabs, lv_color_hex(0x13203D), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(dTabs, lv_color_hex(0x1E6BFF), (lv_style_selector_t)LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_border_width(dTabs, 0, LV_PART_ITEMS); lv_obj_set_style_shadow_width(dTabs, 0, LV_PART_ITEMS);
  lv_obj_set_style_radius(dTabs, 14, LV_PART_ITEMS);
  lv_obj_set_style_text_font(dTabs, fontP4(26), LV_PART_ITEMS);
  lv_obj_set_style_text_color(dTabs, lv_color_hex(0xDCEBFF), LV_PART_ITEMS);
  lv_obj_add_event_cb(dTabs, tabEvent, LV_EVENT_VALUE_CHANGED, NULL);
  lv_obj_t *hint = makeLabel(dPanel, T("toque e arraste no gráfico", "touch and drag the chart"), fontP4(22), 0x5F6E8C);
  lv_obj_set_width(hint, CH_W - 580); lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(hint, CH_X + 580, 208);

  dChartBuf = (uint16_t *)psramMalloc(CH_W * CH_H * 2);
  dChartImg = lv_image_create(dPanel);
  lv_obj_set_pos(dChartImg, CH_X, CH_Y); lv_obj_set_size(dChartImg, CH_W, CH_H);
  if (dChartBuf) {
    dChartDsc = {};
    dChartDsc.header.magic = LV_IMAGE_HEADER_MAGIC; dChartDsc.header.cf = LV_COLOR_FORMAT_RGB565;
    dChartDsc.header.w = CH_W; dChartDsc.header.h = CH_H; dChartDsc.header.stride = CH_W * 2;
    dChartDsc.data_size = CH_W * CH_H * 2; dChartDsc.data = (const uint8_t *)dChartBuf;
    drawAreaFill(dChartBuf, CH_W, CH_H, nullptr, 0, DETAIL_BG, UP, 0);
    lv_image_set_src(dChartImg, &dChartDsc);
  }
  dBase = dashedLine(dPanel, CH_W, CH_H); lv_obj_set_pos(dBase, CH_X, CH_Y);
  dBaseLbl = makeLabel(dPanel, "", fontP4(20), 0x8A909C); lv_obj_set_hidden(dBaseLbl, true);
  dLine = lv_line_create(dPanel);
  lv_obj_set_pos(dLine, CH_X, CH_Y); lv_obj_set_size(dLine, CH_W, CH_H);
  lv_obj_set_style_line_width(dLine, 4, 0); lv_obj_set_style_line_rounded(dLine, true, 0);
  dDot = dotObj(dPanel, 16);
  dHiDot = dotObj(dPanel, 12); lv_obj_set_style_bg_color(dHiDot, lv_color_hex(0xFFFFFF), 0);
  dLoDot = dotObj(dPanel, 12); lv_obj_set_style_bg_color(dLoDot, lv_color_hex(0xFFFFFF), 0);
  dHiLbl = makeLabel(dPanel, "", fontP4(22), 0xEAF2FF); lv_obj_set_hidden(dHiLbl, true);
  dLoLbl = makeLabel(dPanel, "", fontP4(22), 0xEAF2FF); lv_obj_set_hidden(dLoLbl, true);
  for (int t = 0; t < Y_TICKS; ++t) dYLbl[t] = makeLabel(dPanel, "", fontP4(22), 0x6F7F9C);
  for (int t = 0; t < X_TICKS; ++t) dXLbl[t] = makeLabel(dPanel, "", fontP4(22), 0x6F7F9C);
  dLoading = makeLabel(dPanel, "", fontP4(26), 0x8FA3C4);
  lv_obj_set_style_text_align(dLoading, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_width(dLoading, CH_W); lv_obj_set_pos(dLoading, CH_X, CH_Y + CH_H / 2 - 16);
  dPeriod = makeLabel(dPanel, "", fontP4(28), UP); lv_obj_set_pos(dPeriod, CH_X, CH_Y + CH_H + 44);

  // crosshair layer (transparent, takes the touches over the chart)
  dCrossV = lv_obj_create(dPanel);
  lv_obj_set_size(dCrossV, 2, CH_H); lv_obj_set_style_bg_color(dCrossV, lv_color_hex(0xDCEBFF), 0);
  lv_obj_set_style_bg_opa(dCrossV, LV_OPA_60, 0); lv_obj_set_style_border_width(dCrossV, 0, 0);
  lv_obj_set_style_radius(dCrossV, 0, 0); lv_obj_set_clickable(dCrossV, false); lv_obj_set_hidden(dCrossV, true);
  dCrossDot = dotObj(dPanel, 20);
  lv_obj_set_style_border_width(dCrossDot, 3, 0); lv_obj_set_style_border_color(dCrossDot, lv_color_hex(0xFFFFFF), 0);
  dTip = makeLabel(dPanel, "", fontP4(26), 0xFFFFFF);
  lv_obj_set_style_bg_color(dTip, lv_color_hex(0x1B2A4A), 0); lv_obj_set_style_bg_opa(dTip, LV_OPA_90, 0);
  lv_obj_set_style_radius(dTip, 12, 0); lv_obj_set_style_pad_hor(dTip, 14, 0); lv_obj_set_style_pad_ver(dTip, 8, 0);
  lv_obj_set_hidden(dTip, true);
  dTouch = plainBox(dPanel);
  lv_obj_set_pos(dTouch, CH_X, CH_Y - 20); lv_obj_set_size(dTouch, CH_W, CH_H + 40);
  lv_obj_set_clickable(dTouch, true);
  lv_obj_remove_flag(dTouch, LV_OBJ_FLAG_GESTURE_BUBBLE);
  for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
    lv_obj_add_event_cb(dTouch, touchEvent, c, NULL);

  // statistics column
  lv_obj_t *sep = lv_obj_create(dPanel);
  lv_obj_set_size(sep, 2, SCR_H - 200); lv_obj_set_pos(sep, ST_X - 20, 180);
  lv_obj_set_style_bg_color(sep, lv_color_hex(0x1F2A44), 0); lv_obj_set_style_border_width(sep, 0, 0); lv_obj_set_style_radius(sep, 0, 0);
  for (int k = 0; k < N_STATS; ++k) {
    const int y = 184 + k * 33 + (k >= 8 ? 12 : 0);
    lv_obj_t *cap = makeLabel(dPanel, statCaption(k), fontP4(23), 0x6F7F9C);
    lv_obj_set_pos(cap, ST_X, y);
    dStatVal[k] = makeLabel(dPanel, "-", fontP4(23), 0xEAF2FF);
    lv_obj_set_width(dStatVal[k], ST_W); lv_obj_set_style_text_align(dStatVal[k], LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(dStatVal[k], ST_X, y);
  }
  dWkBar = plainBox(dPanel);
  lv_obj_set_pos(dWkBar, ST_X, 184 + N_STATS * 33 + 22); lv_obj_set_size(dWkBar, ST_W, 80);
  lv_obj_t *wcap = makeLabel(dWkBar, T("Posição na faixa de 52 sem.", "52-week range position"), fontP4(21), 0x6F7F9C);
  lv_obj_set_pos(wcap, 0, 0);
  lv_obj_t *track = lv_obj_create(dWkBar);
  lv_obj_set_size(track, ST_W, 10); lv_obj_set_pos(track, 0, 36);
  lv_obj_set_style_bg_color(track, lv_color_hex(0x1F2A44), 0); lv_obj_set_style_border_width(track, 0, 0);
  lv_obj_set_style_radius(track, 5, 0); lv_obj_set_style_pad_all(track, 0, 0); lv_obj_set_scrollable(track, false);
  dWkFill = lv_obj_create(track);
  lv_obj_set_size(dWkFill, 0, 10); lv_obj_set_pos(dWkFill, 0, 0);
  lv_obj_set_style_bg_color(dWkFill, lv_color_hex(0x1E6BFF), 0); lv_obj_set_style_border_width(dWkFill, 0, 0); lv_obj_set_style_radius(dWkFill, 5, 0);
  dWkMark = dotObj(dWkBar, 16); lv_obj_set_y(dWkMark, 33);
  lv_obj_set_style_bg_color(dWkMark, lv_color_hex(0xFFFFFF), 0); lv_obj_set_hidden(dWkMark, false);
  dWkLo = makeLabel(dWkBar, "", fontP4(20), 0x8A909C); lv_obj_set_pos(dWkLo, 0, 52);
  dWkHi = makeLabel(dWkBar, "", fontP4(20), 0x8A909C);
  lv_obj_set_width(dWkHi, ST_W); lv_obj_set_style_text_align(dWkHi, LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(dWkHi, 0, 52);
  lv_obj_set_hidden(dPanel, true);
}

static void financeOnExit() { closeDetail(); }

static const NetJobDef kFinanceJobs[] = {
  {"finance", financeFetchAll, true},
  {"finance-one", financeFetchOne, true},
  {"finance-detail", financeFetchDetail, false},
};
const ScreenLifecycle kFinanceScreen = {
  SCREEN_FINANCE, "finance", &financeView, buildFinanceScreen, financeOnEnter, financeOnExit, updateFinanceScreen,
  nullptr, FINANCE_UPDATE_INTERVAL_MS, FINANCE_RETRY_INTERVAL_MS, kFinanceJobs, 3, financeReleaseConnection,
};
