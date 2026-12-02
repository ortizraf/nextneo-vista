// Airport screen, P4 5" (1280x720; the S3 layout scaled by u(), map drawn at full resolution).
// Airport screen (UI thread): vector map of the selected airport (OpenStreetMap via the public
// Overpass API) with the aircraft on/around it (ADSB.lol, same provider as the radar).
// Same architecture as the other screens:
//   * network task: airportFetch() -> map once per airport, traffic every poll
//   * UI thread:    airportOnEnter/OnExit/Render, map rendered once into a canvas,
//                   aircraft are small vector markers moved on top of it.
// Dark "night aviation" palette, text only where needed. Nothing is invented:
// fields the source does not send are shown as "—".
#include "app_screens.h"
#include "core/screen_registry.h"
#include "modules/flight_airport/airport_internal.h"
static void airportRender();
#include "core/display_touch.h"
#include "modules/flight_airport/flight_airport.h"
#include "modules/flight_radar/flight_radar.h"
#include "services/aircraft_data_provider.h"
#include "services/psram_alloc.h"
#include "services/app_log.h"
#include "services/radar_map_provider.h"
#include "modules/flight_radar/flight_parser.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <math.h>
#include "core/fonts_p4.h"

static constexpr float U = 2.25f;                     // S3 layout (480x320) -> 1280x720
static inline int u(float v) { return (int)lroundf(v * U); }
#include <LittleFS.h>
#include <time.h>
#include <algorithm>


using namespace airport;

// ---------------------------------------------------------------- palette (spec §6)
static constexpr uint32_t C_BG = 0x050D18, C_BG2 = 0x091626, C_RUNWAY = 0x182B3D, C_RUNWAY_EDGE = 0x29445B,
                          C_TAXI = 0x24435D, C_APRON = 0x101F30, C_TERMINAL = 0x14283B, C_TEXT = 0xB7C8D8,
                          C_TEXT2 = 0x637D95, C_AIRCRAFT = 0x43BFE8, C_SELECTED = 0xD5A84B, C_GATE = 0x8A9BAA,
                          C_ALERT = 0xC87965;


// ---------------------------------------------------------------- UI
static lv_obj_t *airportView;
static lv_obj_t *canvas, *title, *statusDot, *statusLbl, *footLbl, *attribLbl, *msgLbl;
static lv_obj_t *statNum[3], *srcLbl;   // footer: 3 stats (number + caption) and the sources
static lv_obj_t *info, *infoCall, *infoState, *infoLine1, *infoLine2, *infoRoute, *infoModel;
static lv_obj_t *marker[MAX_AC];          // edge chevrons (aircraft outside the view)
static lv_obj_t *planeImg[MAX_AC];        // aircraft icons, same images/colours as the Flight Radar
extern const lv_image_dsc_t radar_icon_jet, radar_icon_light, radar_icon_heli;
static constexpr int ICON_PX = 64;                     // radar_icons.c (64 px)
static lv_obj_t *northArrow, *northLbl;
static lv_point_precise_t northPts[5];
static lv_point_precise_t markerPts[MAX_AC][10];
static uint16_t *canvasBuf;
static constexpr int MAP_Y = 77, MAP_H = 720 - 77 - 68; // u(34), u(256)         // map area under the header, above the footer
static float viewX = 0, viewY = 0, scale = 0.1f;       // view centre (m) and px per metre
static bool mapDrawn = false;
static bool viewFitted = false;                        // view = fitView() (no pan / zoom since)
static uint32_t renderedTrafficVersion = UINT32_MAX;
static char selectedHex[7] = "";
static lv_point_t dragStart; static float dragViewX, dragViewY; static bool dragging = false;
static lv_point_t dragBase[2][24];        // icon/chevron positions when the drag started


static inline float sx(float x) { return SCR_W / 2.0f + (x - viewX) * scale; }
static inline float sy(float y) { return MAP_H / 2.0f - (y - viewY) * scale; }

// ---------------------------------------------------------------- map rendering (canvas, once per view)
static void fillPolygon(const Feature &ft, uint16_t color) {
  // even-odd scanline fill straight into the RGB565 canvas buffer
  static float xs[64];
  for (int y = 0; y < MAP_H; ++y) {
    int nx = 0;
    const float fy = y + 0.5f;
    for (uint32_t k = 0; k + 1 < ft.count; ++k) {
      const float y1 = sy(pts[(ft.first + k) * 2 + 1]), y2 = sy(pts[(ft.first + k + 1) * 2 + 1]);
      if ((y1 <= fy && y2 > fy) || (y2 <= fy && y1 > fy)) {
        const float x1 = sx(pts[(ft.first + k) * 2]), x2 = sx(pts[(ft.first + k + 1) * 2]);
        if (nx < 64) xs[nx++] = x1 + (fy - y1) * (x2 - x1) / (y2 - y1);
      }
    }
    if (nx < 2) continue;
    std::sort(xs, xs + nx);
    uint16_t *row = canvasBuf + y * SCR_W;
    for (int i = 0; i + 1 < nx; i += 2) {
      int a = max(0, (int)ceilf(xs[i])), b = min(SCR_W - 1, (int)floorf(xs[i + 1]));
      for (int x = a; x <= b; ++x) row[x] = color;
    }
  }
}

static void strokeFeature(lv_layer_t *layer, const Feature &ft, uint32_t color, int width, lv_opa_t opa = LV_OPA_COVER) {
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
  d.color = lv_color_hex(color); d.width = width; d.opa = opa; d.round_start = d.round_end = 1;
  for (uint32_t k = 0; k + 1 < ft.count; ++k) {
    d.p1.x = (lv_value_precise_t)sx(pts[(ft.first + k) * 2]);     d.p1.y = (lv_value_precise_t)sy(pts[(ft.first + k) * 2 + 1]);
    d.p2.x = (lv_value_precise_t)sx(pts[(ft.first + k + 1) * 2]); d.p2.y = (lv_value_precise_t)sy(pts[(ft.first + k + 1) * 2 + 1]);
    if ((d.p1.x < -50 && d.p2.x < -50) || (d.p1.x > SCR_W + 50 && d.p2.x > SCR_W + 50) ||
        (d.p1.y < -50 && d.p2.y < -50) || (d.p1.y > MAP_H + 50 && d.p2.y > MAP_H + 50)) continue;
    lv_draw_line(layer, &d);
  }
}

// Inverse mapping: each canvas pixel -> local metres -> un-rotate -> basemap pixel.
// The radar provider tints teal; re-map its luminance to a dim navy ramp so the city
// stays in the background and runways/taxiways remain the main element.
static void drawBasemap() {
  static uint16_t lut[64]; static bool lutReady = false;
  if (!lutReady) {
    const float a[3] = {0x05, 0x0D, 0x18}, b[3] = {0x2C, 0x45, 0x60};    // C_BG -> muted steel blue
    for (int i = 0; i < 64; ++i) {
      const float v = powf(i / 63.0f, 1.2f) * 0.85f;
      lut[i] = lv_color_to_u16(lv_color_make((uint8_t)(a[0] + (b[0] - a[0]) * v), (uint8_t)(a[1] + (b[1] - a[1]) * v),
                                             (uint8_t)(a[2] + (b[2] - a[2]) * v)));
    }
    lutReady = true;
  }
  const float mPerPx = BASE_RADIUS_KM * 2000.0f / BASE_PX;
  const float inv = 1.0f / scale, half = BASE_PX / 2.0f;
  const uint16_t bg = lv_color_to_u16(lv_color_hex(C_BG));
  // (u,v) is affine in (px,py): step it in 16.16 fixed point instead of 4 float ops per pixel
  const float k = inv / mPerPx;
  const int32_t duX = (int32_t)lroundf(rotC * k * 65536), dvX = (int32_t)lroundf(-rotS * k * 65536);   // per +1 px
  const int32_t duY = (int32_t)lroundf(rotS * k * 65536), dvY = (int32_t)lroundf(rotC * k * 65536);    // per +1 row (y down)
  for (int py = 0; py < MAP_H; ++py) {
    uint16_t *row = canvasBuf + py * SCR_W;
    const float y = viewY - (py - MAP_H / 2.0f) * inv, x0 = viewX - (SCR_W / 2.0f) * inv;
    const float e0 = x0 * rotC - y * rotS, n0 = x0 * rotS + y * rotC;  // undo the clockwise turn
    int32_t uf = (int32_t)((half + e0 / mPerPx) * 65536), vf = (int32_t)((half - n0 / mPerPx) * 65536);
    (void)duY; (void)dvY;
    for (int px = 0; px < SCR_W; ++px, uf += duX, vf += dvX) {
      const int u = uf >> 16, v = vf >> 16;
      if (u < 0 || v < 0 || u >= BASE_PX || v >= BASE_PX) { row[px] = bg; continue; }
      const uint16_t p = basemap[v * BASE_PX + u];
      if (!p) { row[px] = bg; continue; }                            // outside the provider's circle
      const uint32_t r = (p >> 11) << 1, g = (p >> 5) & 0x3F, b = (p & 0x1F) << 1;
      row[px] = lut[(r * 77 + g * 150 + b * 29) >> 8];
    }
  }
}

static void drawMap() {
  const uint32_t t0 = millis();
  if (!canvasBuf) return;
  lv_canvas_fill_bg(canvas, lv_color_hex(C_BG), LV_OPA_COVER);
  if (!mapReady) { lv_obj_invalidate(canvas); return; }
  if (baseReady && !strcmp(baseCode, mapCode)) drawBasemap();
  const uint16_t apron = lv_color_to_u16(lv_color_hex(C_APRON)), term = lv_color_to_u16(lv_color_hex(C_TERMINAL));
  for (int i = 0; i < featCount; ++i) if (feats[i].type == F_APRON && feats[i].closed) fillPolygon(feats[i], apron);
  for (int i = 0; i < featCount; ++i) if (feats[i].type == F_TERMINAL && feats[i].closed) fillPolygon(feats[i], term);

  // lines in small batches: each segment is an LVGL draw task
  lv_layer_t layer;
  int batch = 0;
  lv_canvas_init_layer(canvas, &layer);
  auto flushBatch = [&](int add) {
    batch += add;
    if (batch > 120) { lv_canvas_finish_layer(canvas, &layer); lv_canvas_init_layer(canvas, &layer); batch = 0; }
  };
  for (int i = 0; i < featCount; ++i) if (feats[i].type == F_TERMINAL) { strokeFeature(&layer, feats[i], C_RUNWAY_EDGE, u(1)); flushBatch(feats[i].count); }
  for (int i = 0; i < featCount; ++i) if (feats[i].type == F_TAXIWAY) {
    const float wm = feats[i].widthM > 0 ? feats[i].widthM : 18;
    strokeFeature(&layer, feats[i], C_TAXI, max(u(2), (int)lroundf(wm * scale))); flushBatch(feats[i].count);
  }
  for (int i = 0; i < featCount; ++i) if (feats[i].type == F_RUNWAY) {
    const Feature &ft = feats[i];
    const float wm = ft.widthM > 0 ? ft.widthM : 45;
    const int w = max(u(4), (int)lroundf(wm * scale));
    if (ft.closed) fillPolygon(ft, lv_color_to_u16(lv_color_hex(C_RUNWAY)));          // runway mapped as area
    else { strokeFeature(&layer, ft, C_RUNWAY_EDGE, w + u(2)); strokeFeature(&layer, ft, C_RUNWAY, w); }
    flushBatch(ft.count * 2);
  }
  // parking positions / gates and holding points: small, discreet
  for (int i = 0; i < featCount; ++i) {
    const Feature &ft = feats[i];
    if (ft.type != F_PARKING && ft.type != F_HOLDING) continue;
    if (ft.count >= 2 && ft.type == F_PARKING) { strokeFeature(&layer, ft, C_GATE, u(1), LV_OPA_50); flushBatch(ft.count); continue; }
    lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_color_hex(ft.type == F_PARKING ? C_GATE : C_ALERT); r.bg_opa = ft.type == F_PARKING ? LV_OPA_70 : LV_OPA_50;
    r.radius = LV_RADIUS_CIRCLE;
    const int x = (int)sx(pts[ft.first * 2]), y = (int)sy(pts[ft.first * 2 + 1]);
    lv_area_t a = {x - u(1), y - u(1), x + u(1), y + u(1)};
    lv_draw_rect(&layer, &r, &a); flushBatch(1);
  }
  // labels: runway designators, and gate refs only when zoomed in
  lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld);
  ld.font = fontP4(u(14)); ld.color = lv_color_hex(C_TEXT2);
  char done[6][8] = {};                             // OSM splits runways in several ways: label each ref once
  int nDone = 0;
  for (int i = 0; i < featCount; ++i) {
    const Feature &ft = feats[i];
    if (!ft.ref[0]) continue;
    if (ft.type == F_RUNWAY) {
      bool seen = false;
      for (int k = 0; k < nDone; ++k) if (!strcmp(done[k], ft.ref)) seen = true;
      if (seen) continue;
      if (nDone < 6) snprintf(done[nDone++], 8, "%s", ft.ref);
      const int mid = ft.first + ft.count / 2;
      const int x = (int)sx(pts[mid * 2]), y = (int)sy(pts[mid * 2 + 1]);
      ld.text = ft.ref; ld.color = lv_color_hex(C_TEXT2);
      lv_area_t a = {x + u(8), y - u(8), x + u(70), y + u(10)}; lv_draw_label(&layer, &ld, &a); flushBatch(4);
    } else if (ft.type == F_PARKING && scale > 0.45f * U) {
      const int x = (int)sx(pts[ft.first * 2]), y = (int)sy(pts[ft.first * 2 + 1]);
      ld.text = ft.ref; ld.color = lv_color_hex(0x4E6378);
      lv_area_t a = {x + u(3), y - u(7), x + u(40), y + u(9)}; lv_draw_label(&layer, &ld, &a); flushBatch(4);
    }
  }
  lv_canvas_finish_layer(canvas, &layer);
  lv_obj_invalidate(canvas);
  mapDrawn = true;
  LogV.printf("Airport: mapa desenhado em %lums (escala %.2f px/m)\n", (unsigned long)(millis() - t0), scale);
}

static void fitView() {
  const float w = max(200.0f, maxX - minX), h = max(200.0f, maxY - minY);
  viewX = (minX + maxX) / 2; viewY = (minY + maxY) / 2;
  scale = min((SCR_W - u(20)) / w, (MAP_H - u(20)) / h) * 1.22f;   // a bit closer: runway ends may touch the edges
  viewFitted = true;
}

// ---------------------------------------------------------------- aircraft markers
// ---- same look as the Flight Radar: icon by type/category, colour by altitude
static bool typeIn(const char *type, const char *const *list, size_t n) {
  for (size_t i = 0; i < n; ++i) if (!strncmp(type, list[i], strlen(list[i]))) return true;
  return false;
}
static const lv_image_dsc_t *iconFor(const Aircraft &a) {
  static const char *const helis[] = {"R22", "R44", "R66", "EC", "AS3", "AS5", "B06", "B407", "B412",
                                      "S76", "S92", "A109", "A119", "A139", "H1", "H2"};
  static const char *const lights[] = {"C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "PA",
                                       "BE", "SR2", "TBM", "PC12", "P28", "DA4", "M20", "BL8"};
  if (!strcmp(a.category, "A7") || typeIn(a.type, helis, sizeof helis / sizeof *helis)) return &radar_icon_heli;
  const bool bigCategory = a.category[0] == 'A' && a.category[1] >= '3' && a.category[1] <= '6';
  if (!strcmp(a.category, "A1") || (!bigCategory && typeIn(a.type, lights, sizeof lights / sizeof *lights))) return &radar_icon_light;
  return &radar_icon_jet;
}
static uint32_t iconScale(const Aircraft &a) {
  static const char *const heavy[] = {"A30", "A31", "A33", "A34", "A35", "A38", "B74", "B76", "B77",
                                      "B78", "IL96", "MD11", "B2", "C5", "A124", "A400"};
  if (!strcmp(a.category, "A5") || typeIn(a.type, heavy, sizeof heavy / sizeof *heavy)) return 256;
  if (!strcmp(a.category, "A1") || !strcmp(a.category, "A7")) return 180;
  if (!strcmp(a.category, "A2")) return 196;
  return 216;
}
static uint32_t altitudeColor(const Aircraft &a) {
  if (a.emergency) return 0xFF5A5A;
  if (a.onGround) return 0xF2B66D;                 // ground: same amber as the radar
  if (!a.hasAltitude) return 0xB8C7C4;
  if (a.altitudeFeet < 2000) return 0x4ADE80;
  if (a.altitudeFeet < 10000) return 0x6DE8FF;
  if (a.altitudeFeet < 25000) return 0x7AA2FF;
  return 0xC79BFF;
}

// Between polls, moving aircraft are advanced along their track with their ground
// speed (max 6 s, only above 3 kt) so they glide instead of jumping. Never for memory.
static bool pinching = false;            // pinch-zoom in progress (canvasEvent)
// No prediction: the icon only ever shows positions the networks actually reported.
// A new report is reached with a slide lasting as long as the gap between reports, and an
// aircraft never goes backwards: a report behind the icon (repeated or older data from
// a slower network) is ignored. State is in map metres keyed by hex, so pan/zoom keeps it.
static const float GLIDE_S = 10.0f;     // default slide = poll interval (continuous motion)
// Moving aircraft (>= 30 kt with a heading) are PREDICTED like on the Flight Radar: the
// icon shows where the aircraft is now (last report + speed x time, at most 15 s ahead),
// so landings and take-offs look live. A new report is joined smoothly in 0.8 s.
// Slow / ground-taxiing aircraft keep the "only reported positions" slide.
struct Glide { bool on; char hex[8]; float fx, fy, tx, ty, hx, hy; uint32_t t0, durMs;
               bool pred; float vx, vy, ox, oy; uint32_t tBase, tc; float rx, ry; };   // rx,ry: raw report
static constexpr float PRED_MIN_KT = 30.0f, PRED_MAX_S = 20.0f;
static constexpr uint32_t PRED_JOIN_MS = 800;
static Glide glide[MAX_AC];
static lv_timer_t *glideTimer;
static void glidePos(const Glide &g, float &mx, float &my) {
  if (g.pred) {
    const float dt = min(PRED_MAX_S, lv_tick_elaps(g.tBase) / 1000.0f);
    mx = g.tx + g.vx * dt; my = g.ty + g.vy * dt;
    const float k = min(1.0f, lv_tick_elaps(g.tc) / (float)PRED_JOIN_MS);
    mx += g.ox * (1 - k); my += g.oy * (1 - k);
    return;
  }
  const float k = min(1.0f, lv_tick_elaps(g.t0) / (float)(g.durMs ? g.durMs : 1));
  mx = g.fx + (g.tx - g.fx) * k; my = g.fy + (g.ty - g.fy) * k;
}
static void glideCb(lv_timer_t *) {
  if (pinching || dragging) return;
  for (int i = 0; i < MAX_AC; ++i) {
    if (!glide[i].on || lv_obj_is_hidden(planeImg[i])) continue;
    if (glide[i].pred ? lv_tick_elaps(glide[i].tBase) > PRED_MAX_S * 1000 + 150
                      : lv_tick_elaps(glide[i].t0) > glide[i].durMs + 150) continue;   // arrived / prediction over
    float mx, my; glidePos(glide[i], mx, my);
    const int x = (int)sx(mx) - ICON_PX / 2, y = MAP_Y + (int)sy(my) - ICON_PX / 2;
    if (x != lv_obj_get_x(planeImg[i]) || y != lv_obj_get_y(planeImg[i])) lv_obj_set_pos(planeImg[i], x, y);
  }
}

static void placeMarker(int i, const Aircraft &a, bool selected, bool stale) {
  lv_obj_t *img = planeImg[i];
  const lv_image_dsc_t *icon = iconFor(a);
  if (lv_image_get_src(img) != icon) lv_image_set_src(img, icon);
  const bool parked = a.icao24[0] == '~';                  // Aena stand, no ADS-B signal
  lv_obj_set_style_image_recolor(img, lv_color_hex(selected ? 0xFFD54A : parked ? 0x9FB0C2 : altitudeColor(a)), 0);
  lv_obj_set_style_image_opa(img, stale ? LV_OPA_40 : parked ? LV_OPA_70 : LV_OPA_COVER, 0);
  lv_image_set_scale(img, iconScale(a) + (selected ? 40 : 0));
  // the map is turned by mapRotDeg, so the heading is too
  lv_image_set_rotation(img, (int32_t)lroundf(((a.hasHeading ? a.headingDegrees : 0) + mapRotDeg) * 10.0f));
  float mx, my; proj(a.latitude, a.longitude, mx, my);

  Glide prev = {}; bool havePrev = false;               // this aircraft's previous state (any slot)
  for (int k = 0; k < MAX_AC; ++k)
    if (glide[k].on && !strcmp(glide[k].hex, a.icao24)) { prev = glide[k]; havePrev = true; break; }

  Glide &g = glide[i];
  g.on = true;
  snprintf(g.hex, sizeof g.hex, "%s", a.icao24);
  if (a.hasHeading) {
    const float hr = (a.headingDegrees + mapRotDeg) * (float)M_PI / 180.0f;
    g.hx = sinf(hr); g.hy = cosf(hr);                    // unit heading in map metres (y up)
  } else { g.hx = g.hy = 0; }
  // Prediction only with a recent position (<= 15 s old: at low altitude the networks often
  // deliver positions 5-15 s old, e.g. right after take-off). Without this, an aircraft whose
  // position stopped updating (but still sends speed) was pushed forward, then pulled back
  // by the next identical report: it looked stuck, going back and forth.
  const bool fresh = !a.hasPositionAge || a.positionAgeSeconds <= 15.0f;
  const bool predict = !stale && fresh && a.hasSpeed && a.hasHeading && a.speedKnots >= PRED_MIN_KT;
  float cx = 0, cy = 0;
  if (havePrev) glidePos(prev, cx, cy);                  // where the icon is drawn right now
  const bool sameReport = havePrev && (mx - prev.rx) * (mx - prev.rx) + (my - prev.ry) * (my - prev.ry) < 9.0f;
  if (predict && sameReport && prev.pred) {
    g = prev;                                            // same data again: keep the running track, never rewind
  } else if (predict) {
    const float v = a.speedKnots * 0.514444f;            // m/s
    const float age = a.hasPositionAge ? constrain(a.positionAgeSeconds, 0.0f, 15.0f) : 0.0f;
    g.pred = true; g.rx = mx; g.ry = my;
    g.tx = mx; g.ty = my; g.vx = g.hx * v; g.vy = g.hy * v;
    g.tBase = lv_tick_get() - (uint32_t)(age * 1000);
    g.tc = lv_tick_get();
    g.fx = g.tx; g.fy = g.ty; g.t0 = g.tc; g.durMs = 1;
    float px, py; g.ox = g.oy = 0; glidePos(g, px, py);  // predicted "now" on the new track
    // New track's "now" is behind the icon (aircraft slowed down / older data): hold the
    // icon still until the track catches up, instead of sliding backwards.
    if (havePrev && ((cx - px) * g.hx + (cy - py) * g.hy) > 3.0f) {
      g.pred = false;
      g.fx = g.tx = cx; g.fy = g.ty = cy; g.durMs = 1; g.t0 = lv_tick_get() - 1000;
    } else if (havePrev) { g.ox = cx - px; g.oy = cy - py; }   // start from the drawn icon: no jump
    glidePos(g, mx, my);
  } else if (!havePrev) {
    g.pred = false; g.rx = mx; g.ry = my;
    g.fx = g.tx = mx; g.fy = g.ty = my; g.durMs = 1; g.t0 = lv_tick_get() - 1000;
  } else {
    g.pred = false; g.rx = mx; g.ry = my;
    if (prev.pred) { prev.tx = cx; prev.ty = cy; prev.fx = cx; prev.fy = cy; prev.t0 = lv_tick_get(); prev.durMs = 1; }
    const float dx = mx - prev.tx, dy = my - prev.ty;
    const bool same = dx * dx + dy * dy < 4.0f;          // nothing new (< 2 m)
    const bool behind = (dx * prev.hx + dy * prev.hy) < 0 && dx * dx + dy * dy < 1500.0f * 1500.0f;
    if (same || (behind && !stale)) {                     // keep going to the old target
      g.fx = prev.fx; g.fy = prev.fy; g.tx = prev.tx; g.ty = prev.ty; g.t0 = prev.t0; g.durMs = prev.durMs;
    } else {                                              // real new report: slide there
      // take as long as the gap between reports, so it keeps moving until the next one
      // arrives instead of jumping and waiting (shown ~one poll behind, never backwards)
      const uint32_t gap = lv_tick_elaps(prev.t0);
      g.durMs = (uint32_t)constrain((float)gap, 3000.0f, 12000.0f);
      if (prev.durMs <= 1) g.durMs = (uint32_t)(GLIDE_S * 1000);
      g.fx = cx; g.fy = cy; g.tx = mx; g.ty = my; g.t0 = lv_tick_get();
    }
    glidePos(g, mx, my);
  }
  lv_obj_set_pos(img, (int)sx(mx) - ICON_PX / 2, MAP_Y + (int)sy(my) - ICON_PX / 2);
  lv_obj_set_hidden(img, false);
  lv_obj_set_hidden(marker[i], true);
}

// Aircraft outside the view (approach/departure): small chevron on the map edge
// pointing to where it is, dimmer than a real marker.
static void placeEdgeMarker(int i, float x, float y, bool selected, bool stale) {
  const float cx = SCR_W / 2.0f, cy = MAP_H / 2.0f, dx = x - cx, dy = y - cy;
  const float k = min(fabsf((SCR_W / 2.0f - u(14)) / (dx ? dx : 1e-3f)), fabsf((MAP_H / 2.0f - u(14)) / (dy ? dy : 1e-3f)));
  const float ex = cx + dx * k, ey = cy + dy * k, a = atan2f(dy, dx);
  static const float sh[4][2] = {{-4, -5}, {4, 0}, {-4, 5}, {-4, -5}};
  for (int j = 0; j < 4; ++j) {
    markerPts[i][j].x = (lv_value_precise_t)lroundf(U * (10 + sh[j][0] * cosf(a) - sh[j][1] * sinf(a)));
    markerPts[i][j].y = (lv_value_precise_t)lroundf(U * (10 + sh[j][0] * sinf(a) + sh[j][1] * cosf(a)));
  }
  lv_line_set_points(marker[i], markerPts[i], 4);
  lv_obj_set_style_line_color(marker[i], lv_color_hex(selected ? C_SELECTED : C_AIRCRAFT), 0);
  lv_obj_set_style_line_opa(marker[i], stale ? LV_OPA_30 : LV_OPA_60, 0);
  lv_obj_set_pos(marker[i], (int)ex - u(10), MAP_Y + (int)ey - u(10));
  lv_obj_set_hidden(marker[i], false);
  lv_obj_set_hidden(planeImg[i], true);
  glide[i].on = false; glide[i].hex[0] = 0;
}

// "N" arrow: the map is turned so the main runway is horizontal, so show where north is
static void updateNorthArrow() {
  const float a = -mapRotDeg * (float)M_PI / 180.0f;          // north on screen, measured from "up"
  const float ux = sinf(-a), uy = -cosf(-a);
  northPts[0].x = (lv_value_precise_t)lroundf(U * (14 - ux * 9)); northPts[0].y = (lv_value_precise_t)lroundf(U * (14 - uy * 9));
  northPts[1].x = (lv_value_precise_t)lroundf(U * (14 + ux * 9)); northPts[1].y = (lv_value_precise_t)lroundf(U * (14 + uy * 9));
  // arrow head
  const float px = -uy, py = ux;
  northPts[2].x = (lv_value_precise_t)lroundf(U * (14 + ux * 3 + px * 4)); northPts[2].y = (lv_value_precise_t)lroundf(U * (14 + uy * 3 + py * 4));
  northPts[3] = northPts[1];
  northPts[4].x = (lv_value_precise_t)lroundf(U * (14 + ux * 3 - px * 4)); northPts[4].y = (lv_value_precise_t)lroundf(U * (14 + uy * 3 - py * 4));
  lv_line_set_points(northArrow, northPts, 5);
  lv_obj_align(northLbl, LV_ALIGN_TOP_LEFT, u(10) + (int)lroundf(u(14) + ux * u(17)) - u(4), MAP_Y + MAP_H - u(44) + (int)lroundf(u(14) + uy * u(17)) - u(8));
}

static void fmtOr(char *b, size_t n, bool has, const char *fmt, float v) {
  if (has) snprintf(b, n, fmt, v); else snprintf(b, n, "\xE2\x80\x94");
}

static void renderInfo(const AirportTraffic &t) {
  int sel = -1;
  for (int i = 0; i < t.count; ++i) if (selectedHex[0] && !strcmp(t.ac[i].icao24, selectedHex)) sel = i;
  if (sel < 0) { lv_obj_set_hidden(info, true); selectedHex[0] = 0; return; }
  const Aircraft &a = t.ac[sel];
  setLabelIfChanged(infoCall, a.callsign[0] ? a.callsign : (a.registration[0] ? a.registration : a.icao24));
  setLabelIfChanged(infoState, a.onGround ? T("EM SOLO", "ON GROUND") : a.hasAltitude ? T("NO AR", "AIRBORNE") : T("DESCONHECIDO", "UNKNOWN"));
  char spd[16], hdg[16], alt[20], age[16], b[96];
  fmtOr(spd, sizeof spd, a.hasSpeed, "%.0f kt", a.speedKnots);
  fmtOr(hdg, sizeof hdg, a.hasHeading, "%03.0f\xC2\xB0", a.headingDegrees);
  char code[5]; double la, lo; currentAirport(code, la, lo);
  const float agl = aglM(a, t.geomFt[sel], fieldElevM(code));
  if (a.onGround) snprintf(alt, sizeof alt, T("solo", "ground"));
  else if (!isnan(agl)) snprintf(alt, sizeof alt, T("%.0f m acima", "%.0f m above"), agl);
  else fmtOr(alt, sizeof alt, a.hasAltitude, "%.0f m", a.altitudeFeet * 0.3048f);
  const float ageS = (millis() - t.okMs) / 1000.0f + (a.hasPositionAge ? a.positionAgeSeconds : 0) + t.memoS[sel];
  snprintf(age, sizeof age, "%.0f s", ageS);
  if (t.memoS[sel]) setLabelIfChanged(infoState, T("SEM SINAL (\xC3\xBAltima posi\xC3\xA7\xC3\xA3o)", "NO SIGNAL (last position)"));
  snprintf(b, sizeof b, T("VEL %s    RUMO %s    ALT %s", "SPD %s    HDG %s    ALT %s"), spd, hdg, alt); setLabelIfChanged(infoLine1, b);
  AptDetails d;
  xSemaphoreTake(aptMtx, portMAX_DELAY); d = det; xSemaphoreGive(aptMtx);
  char rb[120], mb[120];
  const bool mine = !strcmp(d.hex, a.icao24);
  // Details panel: open for 5 s once the details are in, then it closes by itself and the
  // screen goes back to positions only (tap again to see it again: cached, instant).
  { static char shownHex[7] = ""; static uint32_t shownAt = 0;
    if (mine && d.state != DET_PENDING) {
      if (strcmp(shownHex, d.hex)) { snprintf(shownHex, sizeof shownHex, "%s", d.hex); shownAt = lv_tick_get(); }
      else if (lv_tick_elaps(shownAt) > 5000) {
        selectedHex[0] = 0; shownHex[0] = 0;
        xSemaphoreTake(aptMtx, portMAX_DELAY); det.hex[0] = 0; xSemaphoreGive(aptMtx);
        lv_obj_set_hidden(info, true);
        renderedTrafficVersion = UINT32_MAX;                       // icon back to its normal colour
        return;
      }
    } }
  if (!mine || d.state == DET_PENDING) { snprintf(rb, sizeof rb, T("buscando rota e modelo...", "searching route and model...")); mb[0] = 0; }
  else if (d.state == DET_READY) {
    if (d.org[0] || d.dst[0]) snprintf(rb, sizeof rb, "%s %s  " LV_SYMBOL_RIGHT "  %s %s%s%s", d.org[0] ? d.org : "?", d.orgCity,
                                       d.dst[0] ? d.dst : "?", d.dstCity, d.airline[0] ? "  \xC2\xB7  " : "", d.airline);
    else snprintf(rb, sizeof rb, T("rota n\xC3\xA3o informada%s%s", "route not reported%s%s"), d.airline[0] ? "  \xC2\xB7  " : "", d.airline);
    snprintf(mb, sizeof mb, "%s%s%s%s%s", d.model[0] ? d.model : a.type, a.registration[0] ? "  \xC2\xB7  " : "", a.registration,
             d.owner[0] ? "  \xC2\xB7  " : "", d.owner);
  } else {
    snprintf(rb, sizeof rb, d.state == DET_FAILED ? T("detalhes indispon\xC3\xADveis", "details unavailable") : T("rota n\xC3\xA3o encontrada", "route not found"));
    snprintf(mb, sizeof mb, "%s%s%s", a.type, a.registration[0] ? "  \xC2\xB7  " : "", a.registration);
  }
  setLabelIfChanged(infoRoute, rb); setLabelIfChanged(infoModel, mb);
  if (a.icao24[0] == '~') {                                 // parked at a stand (Aena board, no ADS-B)
    AenaStand st = {}; bool found = false;
    xSemaphoreTake(aptMtx, portMAX_DELAY);
    for (int k = 0; k < aenaN; ++k) if (!strcmp(aenaStands[k].hex, a.icao24)) { st = aenaStands[k]; found = true; break; }
    xSemaphoreGive(aptMtx);
    if (found) {
      setLabelIfChanged(infoState, st.status);
      snprintf(b, sizeof b, T("POSI\xC3\x87\xC3\x83O %s    PORT\xC3\x83O %s    %s %s %s", "STAND %s    GATE %s    %s %s %s"), st.box,
               st.gate[0] && strcmp(st.gate, "-") ? st.gate : "\xE2\x80\x94", st.dep ? T("SA\xC3\x8D" "DA", "DEPARTED") : T("CHEGOU", "ARRIVED"), st.when,
               st.other);
      setLabelIfChanged(infoLine1, b);
      setLabelIfChanged(infoLine2, T("Aena (painel de voos)  \xC2\xB7  sem sinal ADS-B no p\xC3\xA1tio", "Aena (flight board)  \xC2\xB7  no ADS-B signal on the apron"));
      lv_obj_set_hidden(info, false);
      return;
    }
  }
  const uint8_t sm = t.src[sel];
  char srcs[40];
  snprintf(srcs, sizeof srcs, "%s%s%s%s", sm & SRC_ADSBLOL ? "ADSB.lol " : "", sm & SRC_AIRPLANES ? "airplanes.live " : "",
           sm & SRC_ADSBFI ? "adsb.fi " : "", sm & SRC_ADSBONE ? "adsb.one" : "");
  snprintf(b, sizeof b, T("POSI\xC3\x87\xC3\x83O h\xC3\xA1 %s  \xC2\xB7  %s  \xC2\xB7  %s", "POSITION %s ago  \xC2\xB7  %s  \xC2\xB7  %s"), age, a.icao24, srcs);
  setLabelIfChanged(infoLine2, b);
  lv_obj_set_hidden(info, false);
}

// ---------------------------------------------------------------- touch: select / pan
static void recenter(lv_event_t *);
// pinch state (second finger comes from the touch driver: gTouchCount / gTouch2X / gTouch2Y)
static float pinchD0 = 1, pinchRatio = 1;
static lv_point_t pinchMid;
static uint32_t lastTapMs = 0;
static void hideAircraft(bool hide) {
  for (int i = 0; i < MAX_AC; ++i) if (hide) { lv_obj_set_hidden(planeImg[i], true); lv_obj_set_hidden(marker[i], true); }
}
// No transformed preview (scaling the canvas layer broke when zooming out): the real
// map is redrawn at the new scale, at most every 200 ms while the fingers move.
static constexpr float MIN_SCALE = 0.09f * U, MAX_SCALE = 2.5f * U;   // min ~ keeps the view inside the street map
static float pinchScale0 = 0.1f, pinchViewX0, pinchViewY0;
static uint32_t pinchDrawMs = 0;
static void applyPinch() {
  // keep the world point under the fingers' midpoint fixed while changing the scale
  const float newScale = constrain(pinchScale0 * pinchRatio, MIN_SCALE, MAX_SCALE);
  const float mx = pinchMid.x - SCR_W / 2.0f, my = (pinchMid.y - MAP_Y) - MAP_H / 2.0f;
  viewX = pinchViewX0 + mx / pinchScale0 - mx / newScale;
  viewY = pinchViewY0 - (my / pinchScale0 - my / newScale);
  scale = newScale; viewFitted = false;
  drawMap();
  renderedTrafficVersion = UINT32_MAX;                            // aircraft follow every pinch step
  airportRender();
  pinchDrawMs = lv_tick_get();
}
static void endPinch() {
  applyPinch();
  pinching = false; pinchRatio = 1;
  renderedTrafficVersion = UINT32_MAX;
  airportRender();
}

static void canvasEvent(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  // Registered with LV_EVENT_ALL: ignore drawing/style events. Handling them re-entered
  // this function from inside LVGL (infinite recursion -> stack overflow while pinching).
  if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED &&
      code != LV_EVENT_PRESS_LOST && code != LV_EVENT_SHORT_CLICKED) return;
  static bool busy = false;                                       // never re-enter
  if (busy) return;
  struct Guard { Guard() { busy = true; } ~Guard() { busy = false; } } guard;
  lv_point_t p; lv_indev_get_point(lv_indev_active(), &p);
  if ((code == LV_EVENT_PRESSING || code == LV_EVENT_PRESSED) && gTouchCount >= 2) {
    const float dx = gTouch2X - p.x, dy = gTouch2Y - p.y, d = sqrtf(dx * dx + dy * dy);
    if (!pinching) {                                              // start: remember distance + midpoint
      if (dragging) { viewX = dragViewX; viewY = dragViewY; }    // a pan had started: undo it
      pinching = true; dragging = false; pinchD0 = max((float)u(20), d); pinchRatio = 1;
      pinchMid = {(int32_t)((p.x + gTouch2X) / 2), (int32_t)((p.y + gTouch2Y) / 2)};
      pinchScale0 = scale; pinchViewX0 = viewX; pinchViewY0 = viewY;
      lv_obj_set_pos(canvas, 0, MAP_Y);
      // aircraft stay visible: they are re-placed together with every redraw (applyPinch)
    }
    pinchRatio = constrain(d / pinchD0, 0.25f, 4.0f);
    if (lv_tick_elaps(pinchDrawMs) > 200) applyPinch();                    // live, throttled
    return;
  }
  if (pinching && (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST || gTouchCount < 2)) {
    if (code == LV_EVENT_PRESSING && gTouchCount == 1) return;    // wait for both fingers to lift
    endPinch();
    return;
  }
  if (pinching) return;
  if (code == LV_EVENT_PRESSED) {
    dragStart = p; dragViewX = viewX; dragViewY = viewY; dragging = false;
    for (int i = 0; i < MAX_AC; ++i) {
      dragBase[0][i] = {lv_obj_get_x(planeImg[i]), lv_obj_get_y(planeImg[i])};
      dragBase[1][i] = {lv_obj_get_x(marker[i]), lv_obj_get_y(marker[i])};
    }
    return;
  }
  if (code == LV_EVENT_PRESSING) {
    const int dx = p.x - dragStart.x, dy = p.y - dragStart.y;
    if (!dragging && abs(dx) + abs(dy) > u(10)) dragging = true;
    if (dragging) {                                               // instant feedback, re-render on release
      lv_obj_set_pos(canvas, dx, MAP_Y + dy);
      for (int i = 0; i < MAX_AC; ++i) {                          // aircraft move with the map
        if (!lv_obj_is_hidden(planeImg[i])) lv_obj_set_pos(planeImg[i], dragBase[0][i].x + dx, dragBase[0][i].y + dy);
        if (!lv_obj_is_hidden(marker[i])) lv_obj_set_pos(marker[i], dragBase[u(1)][i].x + dx, dragBase[u(1)][i].y + dy);
      }
    }
    return;
  }
  if (code == LV_EVENT_RELEASED && dragging) {
    viewX = dragViewX - (p.x - dragStart.x) / scale; viewY = dragViewY + (p.y - dragStart.y) / scale; viewFitted = false;
    lv_obj_set_pos(canvas, 0, MAP_Y);
    drawMap(); renderedTrafficVersion = UINT32_MAX; dragging = false;
    airportRender();                                              // re-anchor aircraft in the same frame
    return;
  }
  if (code == LV_EVENT_SHORT_CLICKED) {                            // nearest aircraft within 22 px
    if (!traffic) return;
    // Hit-test the icons where they are DRAWN. They glide up to one poll behind the
    // last report, so testing the raw report position missed moving aircraft, and it
    // could also pick aircraft that are not shown (higher traffic belongs to the radar).
    char hitHex[8] = "";
    { float hitD = u(30) * u(30);                                        // ~finger size
      for (int i = 0; i < MAX_AC; ++i) {
        if (lv_obj_is_hidden(planeImg[i]) || !glide[i].on) continue;
        const float x = lv_obj_get_x(planeImg[i]) + ICON_PX / 2.0f, y = lv_obj_get_y(planeImg[i]) + ICON_PX / 2.0f;
        const float d = (x - p.x) * (x - p.x) + (y - p.y) * (y - p.y);
        if (d < hitD) { hitD = d; snprintf(hitHex, sizeof hitHex, "%s", glide[i].hex); }
      } }
    xSemaphoreTake(aptMtx, portMAX_DELAY);
    int best = -1;
    if (hitHex[0]) for (int i = 0; i < traffic->count; ++i) if (!strcmp(traffic->ac[i].icao24, hitHex)) { best = i; break; }
    Log.printf("Airport: toque em %d,%d -> %s\n", (int)p.x, (int)p.y, best >= 0 ? hitHex : "nenhum avião");
    if (best < 0 && lv_tick_elaps(lastTapMs) < 400) {                // double tap on the map: recenter
      xSemaphoreGive(aptMtx); lastTapMs = 0; recenter(nullptr); return;
    }
    lastTapMs = lv_tick_get();
    if (best >= 0) snprintf(selectedHex, sizeof selectedHex, "%s", traffic->ac[best].icao24); else selectedHex[0] = 0;
    const bool newSel = best >= 0 && strcmp(det.hex, selectedHex);
    if (newSel) {
      const int k = detFind(selectedHex);                         // already fetched in the background?
      if (k >= 0 && (detCache[k].state == DET_READY || detCache[k].state == DET_NOTFOUND)) det = detCache[k];
      else {
        memset(&det, 0, sizeof det);
        snprintf(det.hex, sizeof det.hex, "%s", selectedHex);
        snprintf(det.cs, sizeof det.cs, "%s", traffic->ac[best].callsign);
        det.state = DET_PENDING;                                  // fetched at the start of the next cycle
      }
    }
    xSemaphoreGive(aptMtx);
    if (newSel && det.state == DET_PENDING) postScreenJob(JOB_UPDATE);   // start it now (positions keep their 2.5 s guard)
    renderedTrafficVersion = UINT32_MAX;
  }
}

static void airportRender();
static void zoomBy(float f) {
  scale = constrain(scale * f, MIN_SCALE, MAX_SCALE); viewFitted = false;
  drawMap(); renderedTrafficVersion = UINT32_MAX;
  airportRender();                                                // aircraft follow the zoom at once
}
static void zoomIn(lv_event_t *) { zoomBy(1.5f); }
static void zoomOut(lv_event_t *) { zoomBy(1 / 1.5f); }
static void recenter(lv_event_t *) { fitView(); drawMap(); renderedTrafficVersion = UINT32_MAX; airportRender(); }

static lv_obj_t *roundBtn(lv_obj_t *p, const char *sym, lv_event_cb_t cb, int y) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_set_size(b, u(36), u(36));
  lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -u(8), y);
  lv_obj_set_style_radius(b, u(10), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(C_BG2), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_90, 0);
  lv_obj_set_style_border_width(b, u(1), 0);
  lv_obj_set_style_border_color(b, lv_color_hex(C_RUNWAY_EDGE), 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_t *l = makeLabel(b, sym, fontP4(u(20)), C_TEXT); lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
  return b;
}

// ---------------------------------------------------------------- build
static void buildAirportScreen(lv_obj_t *scr) {
  airportView = lv_obj_create(scr);
  lv_obj_set_size(airportView, SCR_W, SCR_H); lv_obj_set_pos(airportView, 0, 0);
  lv_obj_set_style_radius(airportView, 0, 0);
  lv_obj_set_style_border_width(airportView, 0, 0); lv_obj_set_style_pad_all(airportView, 0, 0);
  lv_obj_set_style_bg_color(airportView, lv_color_hex(C_BG), 0); lv_obj_set_style_bg_opa(airportView, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(airportView, false);
  lv_obj_set_hidden(airportView, true);

  canvas = lv_canvas_create(airportView);
  canvasBuf = (uint16_t *)psramMalloc(SCR_W * MAP_H * 2);
  if (canvasBuf) lv_canvas_set_buffer(canvas, canvasBuf, SCR_W, MAP_H, LV_COLOR_FORMAT_RGB565);
  lv_obj_set_pos(canvas, 0, MAP_Y);
  lv_obj_set_clickable(canvas, true);
  lv_obj_add_event_cb(canvas, canvasEvent, LV_EVENT_ALL, NULL);
  if (canvasBuf) lv_canvas_fill_bg(canvas, lv_color_hex(C_BG), LV_OPA_COVER);

  for (int i = 0; i < MAX_AC; ++i) {
    marker[i] = lv_line_create(airportView);
    lv_obj_set_size(marker[i], u(20), u(20));
    lv_obj_set_style_line_width(marker[i], u(3), 0);
    lv_obj_set_style_line_rounded(marker[i], true, 0);
    lv_obj_set_clickable(marker[i], false);
    lv_obj_set_hidden(marker[i], true);
  }
  for (int i = 0; i < MAX_AC; ++i) {
    lv_obj_t *img = planeImg[i] = lv_image_create(airportView);
    lv_image_set_src(img, &radar_icon_jet);
    lv_obj_set_size(img, ICON_PX, ICON_PX);
    lv_image_set_pivot(img, ICON_PX / 2, ICON_PX / 2);
    lv_image_set_antialias(img, true);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_clickable(img, false);       // taps go to the map (nearest aircraft)
    lv_obj_set_hidden(img, true);
  }
  northArrow = lv_line_create(airportView);
  lv_obj_set_size(northArrow, u(28), u(28)); lv_obj_set_pos(northArrow, u(10), MAP_Y + MAP_H - u(44));
  lv_obj_set_style_line_width(northArrow, u(2), 0); lv_obj_set_style_line_rounded(northArrow, true, 0);
  lv_obj_set_style_line_color(northArrow, lv_color_hex(C_TEXT2), 0);
  lv_obj_set_clickable(northArrow, false);
  northLbl = makeLabel(airportView, "N", fontP4(u(14)), C_TEXT2);
  msgLbl = makeLabel(airportView, "", fontP4(u(14)), C_TEXT2);
  lv_obj_align(msgLbl, LV_ALIGN_CENTER, 0, 0);

  // header
  lv_obj_t *hdr = lv_obj_create(airportView);
  lv_obj_set_size(hdr, SCR_W, MAP_Y); lv_obj_set_pos(hdr, 0, 0);
  lv_obj_set_style_radius(hdr, 0, 0); lv_obj_set_style_border_width(hdr, 0, 0); lv_obj_set_style_pad_all(hdr, 0, 0);
  lv_obj_set_style_bg_color(hdr, lv_color_hex(C_BG2), 0); lv_obj_set_scrollable(hdr, false);
  lv_obj_set_clickable(hdr, false);
  addBackButton(airportView);                           // standard back button (main.cpp)
  title = makeLabel(airportView, T("Aeroporto", "Airport"), fontP4(u(14)), C_TEXT);
  lv_obj_set_pos(title, u(50), u(9));
  statusDot = lv_obj_create(airportView);
  lv_obj_set_size(statusDot, u(8), u(8)); lv_obj_set_style_radius(statusDot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(statusDot, 0, 0); lv_obj_set_style_bg_color(statusDot, lv_color_hex(C_TEXT2), 0);
  lv_obj_set_clickable(statusDot, false);
  statusLbl = makeLabel(airportView, T("conectando", "connecting"), fontP4(u(14)), C_TEXT2);
  lv_obj_set_width(statusLbl, u(150)); lv_obj_set_style_text_align(statusLbl, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_pos(statusLbl, SCR_W - u(160), u(9));
  lv_obj_set_pos(statusDot, SCR_W - u(170), u(14));

  // footer
  lv_obj_t *ftr = lv_obj_create(airportView);
  lv_obj_set_size(ftr, SCR_W, SCR_H - MAP_Y - MAP_H); lv_obj_set_pos(ftr, 0, MAP_Y + MAP_H);
  lv_obj_set_style_radius(ftr, 0, 0); lv_obj_set_style_border_width(ftr, 0, 0); lv_obj_set_style_pad_all(ftr, 0, 0);
  lv_obj_set_style_bg_color(ftr, lv_color_hex(C_BG2), 0); lv_obj_set_scrollable(ftr, false);
  lv_obj_set_clickable(ftr, false);
  footLbl = makeLabel(ftr, "", fontP4(u(14)), C_TEXT);      // kept for messages only
  lv_obj_set_hidden(footLbl, true);
  // three clear stats: big number + small caption, separated by thin lines
  const char *const caps[3] = {T("em solo", "on ground"), T("at\xC3\xA9 200 m", "up to 200 m"), T("na regi\xC3\xA3o", "in the area")};
  static const uint32_t col[3] = {0xF2B66D, 0x4ADE80, C_TEXT};      // same colours as the aircraft icons
  int x = 12;
  for (int k = 0; k < 3; ++k) {
    statNum[k] = makeLabel(ftr, "0", fontP4(u(20)), col[k]);
    lv_obj_set_pos(statNum[k], x, u(2));
    lv_obj_t *c = makeLabel(ftr, caps[k], fontP4(u(14)), C_TEXT2);
    lv_obj_set_pos(c, x + u(22), u(7));
    lv_obj_update_layout(c);                                       // measure the caption
    x += 22 + lv_obj_get_width(c) + 18;
    if (k < 2) {
      lv_obj_t *sep = lv_obj_create(ftr);
      lv_obj_set_size(sep, u(1), u(16)); lv_obj_set_pos(sep, x - u(10), u(7));
      lv_obj_set_style_bg_color(sep, lv_color_hex(C_RUNWAY_EDGE), 0); lv_obj_set_style_border_width(sep, 0, 0);
      lv_obj_set_clickable(sep, false);
    }
  }
  srcLbl = makeLabel(ftr, "", fontP4(u(14)), 0x3C5266);
  lv_obj_align(srcLbl, LV_ALIGN_TOP_RIGHT, -u(10), u(7));
  // ODbL attribution: bottom-right corner of the map (the footer is full of stats)
  attribLbl = makeLabel(airportView, "\xC2\xA9 OpenStreetMap contributors", fontP4(u(14)), 0x2E4257);
  lv_obj_align(attribLbl, LV_ALIGN_TOP_RIGHT, -u(8), MAP_Y + MAP_H - u(20));

  // no zoom buttons: pinch to zoom, drag to pan, double tap to recenter
  (void)zoomIn; (void)zoomOut; (void)roundBtn;

  // aircraft card (bottom of the map, only when selected)
  info = lv_obj_create(airportView);
  lv_obj_set_size(info, SCR_W - u(16), u(108)); lv_obj_set_pos(info, u(8), MAP_Y + MAP_H - u(114));
  lv_obj_set_style_radius(info, u(12), 0);
  lv_obj_set_style_bg_color(info, lv_color_hex(C_BG2), 0); lv_obj_set_style_bg_opa(info, LV_OPA_90, 0);
  lv_obj_set_style_border_width(info, u(1), 0); lv_obj_set_style_border_color(info, lv_color_hex(C_RUNWAY_EDGE), 0);
  lv_obj_set_style_pad_all(info, 0, 0); lv_obj_set_scrollable(info, false);
  lv_obj_set_clickable(info, false);
  infoCall = makeLabel(info, "", fontP4(u(20)), C_SELECTED); lv_obj_set_pos(infoCall, u(12), u(6));
  infoState = makeLabel(info, "", fontP4(u(14)), C_TEXT); lv_obj_align(infoState, LV_ALIGN_TOP_RIGHT, -u(12), u(10));
  infoRoute = makeLabel(info, "", fontP4(u(14)), C_TEXT); lv_obj_set_pos(infoRoute, u(12), u(32));
  lv_obj_set_width(infoRoute, SCR_W - u(40)); lv_label_set_long_mode(infoRoute, LV_LABEL_LONG_DOT);
  lv_obj_set_height(infoRoute, lv_font_get_line_height(fontP4(u(14))));   // one line, cut with "..."
  infoModel = makeLabel(info, "", fontP4(u(14)), C_TEXT2); lv_obj_set_pos(infoModel, u(12), u(50));
  lv_obj_set_width(infoModel, SCR_W - u(40)); lv_label_set_long_mode(infoModel, LV_LABEL_LONG_DOT);
  lv_obj_set_height(infoModel, lv_font_get_line_height(fontP4(u(14))));   // one line, cut with "..."
  infoLine1 = makeLabel(info, "", fontP4(u(14)), C_TEXT); lv_obj_set_pos(infoLine1, u(12), u(68));
  infoLine2 = makeLabel(info, "", fontP4(u(14)), C_TEXT2); lv_obj_set_pos(infoLine2, u(12), u(86));
  lv_obj_set_width(infoLine2, SCR_W - u(40)); lv_label_set_long_mode(infoLine2, LV_LABEL_LONG_DOT);
  lv_obj_set_height(infoLine2, lv_font_get_line_height(fontP4(u(14))));   // one line, cut with "..."
  lv_obj_set_hidden(info, true);
}

// ---------------------------------------------------------------- lifecycle (UI thread)
static void airportOnEnter() {
  xSemaphoreTake(aptMtx, portMAX_DELAY);
  detCacheN = 0; memset(&det, 0, sizeof det);                     // details are per visit
  xSemaphoreGive(aptMtx);

  if (!glideTimer) glideTimer = lv_timer_create(glideCb, 60, NULL);    // ~16 fps (same as the radar sweep), only small icons move
  lv_timer_resume(glideTimer);
  // Each visit starts on the fitted view. The map canvas is kept between visits: redraw it
  // only if the user had panned / zoomed (~200 ms saved otherwise).
  if (!viewFitted) mapDrawn = false;
  renderedTrafficVersion = UINT32_MAX;
  selectedHex[0] = 0;
  lv_obj_set_hidden(info, true);
}

static void airportOnExit() {
  if (dragging || pinching) viewFitted = false;             // left mid-gesture: redraw next time
  dragging = false; pinching = false;
  lv_obj_set_pos(canvas, 0, MAP_Y);
  if (glideTimer) lv_timer_pause(glideTimer);
}

static void airportRender() {
  char code[5]; double lat, lon;
  currentAirport(code, lat, lon);
  char iata[5], icao[5], b[96];
  codePair(code, iata, icao);
  snprintf(b, sizeof b, T("Aeroporto   %s / %s", "Airport   %s / %s"), iata, icao);
  setLabelIfChanged(title, b);

  const bool ready = mapReady && !strcmp(mapCode, code);
  static bool wasReady = false;
  if (ready && (!mapDrawn || !wasReady)) { fitView(); drawMap(); updateNorthArrow(); renderedTrafficVersion = UINT32_MAX; }
  static uint32_t drawnBase = 0;
  if (ready && mapDrawn && drawnBase != baseVersion) { drawnBase = baseVersion; drawMap(); renderedTrafficVersion = UINT32_MAX; }
  wasReady = ready;
  if (!ready) {
    setLabelIfChanged(msgLbl, mapMessage[0] ? mapMessage : T("Carregando mapa do OpenStreetMap...", "Loading the OpenStreetMap map..."));
    lv_obj_set_hidden(msgLbl, false);
  } else if (!featCount) {
    setLabelIfChanged(msgLbl, T("Mapa sem elementos no OpenStreetMap", "Map without features in OpenStreetMap"));
    lv_obj_set_hidden(msgLbl, false);
  } else lv_obj_set_hidden(msgLbl, true);

  if (!traffic) return;
  static AirportTraffic t;
  xSemaphoreTake(aptMtx, portMAX_DELAY);
  const uint32_t ver = traffic->version;
  const bool changed = ver != renderedTrafficVersion;
  if (changed) t = *traffic;
  else { t.okMs = traffic->okMs; t.failed = traffic->failed; t.sourcesOk = traffic->sourcesOk; }
  xSemaphoreGive(aptMtx);

  // header status + footer (age refreshed every render, ~0.5 s)
  const uint32_t ageS = t.okMs ? (millis() - t.okMs) / 1000 : 0;
  const bool stale = t.okMs && ageS > 90;
  uint32_t dot = C_TEXT2;
  if (!t.okMs) snprintf(b, sizeof b, t.failed ? T("DADOS INDISPON\xC3\x8DVEIS", "DATA UNAVAILABLE") : T("conectando", "connecting"));
  else if (stale) { snprintf(b, sizeof b, T("ANTIGO  h\xC3\xA1 %lus", "OLD  %lus ago"), (unsigned long)ageS); dot = C_ALERT; }
  else { snprintf(b, sizeof b, t.failed ? T("falha, h\xC3\xA1 %lus", "failed, %lus ago") : T("ao vivo  %lus", "live  %lus"), (unsigned long)ageS); dot = t.failed ? C_ALERT : 0x3FA56E; }
  setLabelIfChanged(statusLbl, b);
  lv_obj_set_style_bg_color(statusDot, lv_color_hex(dot), 0);
  int ground = 0, low = 0;
  { const float elev = fieldElevM(code);
    for (int i = 0; i < t.count; ++i) { if (t.memoS[i]) continue; ground += t.ac[i].onGround; const float h = aglM(t.ac[i], t.geomFt[i], elev); low += !t.ac[i].onGround && h <= SHOW_MAX_AGL_M; } }
  snprintf(b, sizeof b, "%d", ground); setLabelIfChanged(statNum[0], b);
  snprintf(b, sizeof b, "%d", low);    setLabelIfChanged(statNum[1], b);
  snprintf(b, sizeof b, "%u", t.count); setLabelIfChanged(statNum[2], b);
  { const int ns = !!(t.sourcesOk & SRC_ADSBLOL) + !!(t.sourcesOk & SRC_AIRPLANES) + !!(t.sourcesOk & SRC_ADSBFI) + !!(t.sourcesOk & SRC_ADSBONE);
    snprintf(b, sizeof b, T("%d fonte%s", "%d source%s"), ns, ns == 1 ? "" : "s"); }
  setLabelIfChanged(srcLbl, b);

  // Stale data: refresh the faded markers once per second, not on every UI tick.
  static uint32_t staleDrawMs = 0;
  const bool staleRedraw = stale && lv_tick_elaps(staleDrawMs) >= 1000;
  if (!changed && !staleRedraw) { if (selectedHex[0]) renderInfo(t); return; }
  if (staleRedraw) staleDrawMs = lv_tick_get();
  renderedTrafficVersion = ver;
  int shown = 0;
  static char keepHex[MAX_AC][8]; static uint8_t keepN = 0;   // on screen last draw
  char nowHex[MAX_AC][8]; uint8_t nowN = 0;
  if (ready) {
    const float elev = fieldElevM(code);
    // Hysteresis: an aircraft enters at <= 200 m AGL (negative included), but once on screen it stays until it
    // is clearly gone (> 300 m AGL). Altitude jitter between networks (GNSS vs barometric,
    // +/- tens of m) made aircraft on final blink out before touchdown.
    for (int i = 0; i < t.count && shown < MAX_AC; ++i) {
      const float agl = aglM(t.ac[i], t.geomFt[i], elev);
      bool kept = false;
      for (int k = 0; k < keepN; ++k) if (!strcmp(keepHex[k], t.ac[i].icao24)) { kept = true; break; }
      const bool show = t.ac[i].onGround || agl <= SHOW_MAX_AGL_M ||
                        (kept && (isnan(agl) || agl <= SHOW_KEEP_AGL_M));
      if (!show) {                                    // higher traffic: Flight Radar
        if (kept) LogV.printf("Airport: %s saiu (%.0f m AGL)\n", t.ac[i].icao24, agl);
        continue;
      }
      snprintf(nowHex[nowN++], 8, "%s", t.ac[i].icao24);
      float mx, my; proj(t.ac[i].latitude, t.ac[i].longitude, mx, my);
      const float x = sx(mx), y = sy(my);
      const bool sel = selectedHex[0] && !strcmp(selectedHex, t.ac[i].icao24);
      const bool outside = x < 6 || x > SCR_W - 6 || y < 6 || y > MAP_H - 6;
      if (outside) placeEdgeMarker(shown++, x, y, sel, stale || t.memoS[i]);   // outside: chevron on the edge
      else placeMarker(shown++, t.ac[i], sel, stale || t.memoS[i]);
    }
  }
  if (ready) {                                    // log aircraft that vanished from the data
    for (int k = 0; k < keepN; ++k) {
      bool still = false, inData = false;
      for (int j = 0; j < nowN; ++j) if (!strcmp(nowHex[j], keepHex[k])) { still = true; break; }
      for (int j = 0; j < t.count; ++j) if (!strcmp(t.ac[j].icao24, keepHex[k])) { inData = true; break; }
      if (!still && !inData) LogV.printf("Airport: %s sumiu dos dados (nenhuma rede informou)\n", keepHex[k]);
    }
    memcpy(keepHex, nowHex, sizeof nowHex[0] * nowN); keepN = nowN;
  }
  for (int i = shown; i < MAX_AC; ++i) { lv_obj_set_hidden(marker[i], true); lv_obj_set_hidden(planeImg[i], true); }
  lv_obj_move_foreground(info);
  renderInfo(t);
}

static const NetJobDef kAirportJobs[] = {{"airport", airportFetch, true}};

// Network task, while the Airport is not the active screen. ADSB.lol's session is
// shared with the Flight Radar: keep it while the radar is shown.
static void airportNetRelease() {
  airportReleaseConnection();
  if (activeScreenId() != SCREEN_FLIGHT_RADAR) adsbLolReleaseConnection();
}
const ScreenLifecycle kAirportScreen = {
  SCREEN_AIRPORT, "airport", &airportView, buildAirportScreen, airportOnEnter, airportOnExit, airportRender,
  nullptr, AIRPORT_UPDATE_INTERVAL_MS, AIRPORT_RETRY_INTERVAL_MS, kAirportJobs, 1, airportNetRelease,
};
