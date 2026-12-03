// Radar de voos (P4): desenho do radar e do painel, eventos de toque e construção da tela.
// Estado e rede ficam em flight_radar.cpp (interface: radar_p4.h).
#include "modules/flight_radar/radar_p4.h"

namespace radar {
// ---------------------------------------------------------------- rendering
void renderClock() {
  struct tm ti;
  char text[12];
  if (getLocalTime(&ti, 0)) strftime(text, sizeof text, cfg.h24 ? "%H:%M" : "%I:%M", &ti);
  else snprintf(text, sizeof text, "--:--");
  setLabelIfChanged(clockLabel, text);
}

void renderAge(const FlightRadarSnapshot &data) {
  const uint32_t age = data.lastSuccessMs ? (millis() - data.lastSuccessMs) / 1000UL : UINT32_MAX - 1;
  if (age == renderedAgeSeconds) return;
  renderedAgeSeconds = age;
  char text[40];
  if (data.lastSuccessMs) snprintf(text, sizeof text, T("%u %s  •  há %lus", "%u %s  •  %lus ago"), data.count,
                                   data.count == 1 ? T("avião", "aircraft") : T("aviões", "aircraft"), (unsigned long)age);
  else snprintf(text, sizeof text, "%s", data.status == FlightRadarStatus::LOADING ? T("Consultando...", "Checking...") : T("Sem dados", "No data"));
  setLabelIfChanged(countLabel, text);
  renderClock();
}

void updateTrails(const FlightRadarSnapshot &data) {
  static uint32_t generation = 0;
  ++generation;
  for (uint8_t i = 0; i < data.count; ++i) {
    const Aircraft &a = data.aircraft[i];
    if (!a.icao24[0]) continue;
    Trail *t = nullptr, *spare = nullptr;
    for (uint8_t j = 0; j < FLIGHT_RADAR_MAX_AIRCRAFT; ++j) {
      if (!strcmp(trails[j].hex, a.icao24)) { t = &trails[j]; break; }
      if (!spare && trails[j].seen + 1 < generation) spare = &trails[j];
    }
    if (!t) {
      if (!spare) continue;
      t = spare;
      snprintf(t->hex, sizeof t->hex, "%s", a.icao24);
      t->n = 0;
    }
    t->seen = generation;
    const bool moved = !t->n || fabsf(t->lat[t->n - 1] - (float)a.latitude) > 0.0004f ||
                       fabsf(t->lon[t->n - 1] - (float)a.longitude) > 0.0004f;
    if (!moved) continue;
    if (t->n == TRAIL_POINTS) {
      memmove(t->lat, t->lat + 1, sizeof(float) * (TRAIL_POINTS - 1));
      memmove(t->lon, t->lon + 1, sizeof(float) * (TRAIL_POINTS - 1));
      --t->n;
    }
    t->lat[t->n] = a.latitude;
    t->lon[t->n] = a.longitude;
    ++t->n;
  }
}

void placeTrail(const FlightRadarSnapshot &data, int selected, int headX, int headY) {
  const Trail *t = nullptr;
  if (selected >= 0)
    for (uint8_t j = 0; j < FLIGHT_RADAR_MAX_AIRCRAFT; ++j)
      if (!strcmp(trails[j].hex, selectedHex)) { t = &trails[j]; break; }
  if (!t || t->n < 1) { lv_obj_set_hidden(trailLine, true); return; }
  uint8_t n = 0;
  for (uint8_t k = 0; k < t->n; ++k) {
    int x, y;
    project(t->lat[k], t->lon[k], data, x, y);
    trailPoints[n].x = x;
    trailPoints[n].y = y;
    ++n;
  }
  trailPoints[n].x = headX;
  trailPoints[n].y = headY;
  ++n;
  lv_line_set_points(trailLine, trailPoints, n);
  lv_obj_set_hidden(trailLine, false);
}

// Moves every marker to its dead-reckoned position. Cheap: called each UI tick.
void placeAircraft(const FlightRadarSnapshot &data) {
  static int16_t px[FLIGHT_RADAR_MAX_AIRCRAFT], py[FLIGHT_RADAR_MAX_AIRCRAFT];
  static bool visible[FLIGHT_RADAR_MAX_AIRCRAFT];
  const int selected = findSelected(data);
  for (uint8_t i = 0; i < FLIGHT_RADAR_MAX_AIRCRAFT; ++i) {
    lv_obj_t *img = planeImg[i];
    visible[i] = false;
    if (i >= data.count) { lv_obj_set_hidden(img, true); continue; }
    double lat, lon;
    extrapolate(data.aircraft[i], data.lastSuccessMs, lat, lon);
    int x, y;
    project(lat, lon, data, x, y);
    if (!insideScope(x, y, u(4))) { lv_obj_set_hidden(img, true); continue; }
    visible[i] = true;
    px[i] = x; py[i] = y;
    lv_obj_set_hidden(img, false);
    lv_obj_set_pos(img, x - ICON_PX / 2, y - ICON_PX / 2);
  }

  // Callsign tags: selected aircraft first, then the nearest airborne ones,
  // skipping any tag that would overlap one already placed (no clutter).
  lv_area_t placed[TAG_COUNT];
  uint8_t tags = 0;
  auto overlaps = [&](const lv_area_t &r) {
    for (uint8_t k = 0; k < tags; ++k)
      if (r.x1 <= placed[k].x2 + u(2) && r.x2 + u(2) >= placed[k].x1 && r.y1 <= placed[k].y2 + u(1) && r.y2 + u(1) >= placed[k].y1) return true;
    return false;
  };
  for (int pass = 0; pass < 2 && tags < TAG_COUNT; ++pass) {
    for (uint8_t i = 0; i < data.count && tags < TAG_COUNT; ++i) {
      if (!visible[i]) continue;
      const bool isSel = (int)i == selected;
      if (pass == 0 ? !isSel : (isSel || data.aircraft[i].onGround || i >= 16)) continue;
      const Aircraft &a = data.aircraft[i];
      lv_obj_t *tag = tagLabel[tags];
      const char *name = a.callsign[0] ? a.callsign : (a.registration[0] ? a.registration : a.icao24);
      setLabelIfChanged(tag, name);
      lv_obj_update_layout(tag);
      const int w = lv_obj_get_width(tag), h = lv_obj_get_height(tag);
      lv_area_t r = {px[i] + u(12), py[i] - h / 2, px[i] + u(12) + w, py[i] + h / 2};
      if (!insideScope(r.x2, r.y1, u(2)) || !insideScope(r.x2, r.y2, u(2)) || overlaps(r)) {
        r.x1 = px[i] - u(12) - w; r.x2 = px[i] - u(12);                // try the left side
        if (!insideScope(r.x1, r.y1, u(2)) || !insideScope(r.x1, r.y2, u(2)) || (overlaps(r) && !isSel)) continue;
      }
      lv_obj_set_style_text_color(tag, lv_color_hex(isSel ? C_SELECT : C_TEXT), 0);
      lv_obj_set_style_border_color(tag, lv_color_hex(isSel ? C_SELECT : altitudeColor(a)), 0);
      lv_obj_set_pos(tag, r.x1, r.y1);
      lv_obj_set_hidden(tag, false);
      placed[tags++] = r;
    }
  }
  for (uint8_t t = tags; t < TAG_COUNT; ++t) lv_obj_set_hidden(tagLabel[t], true);

  if (selected >= 0 && visible[selected]) {
    lv_obj_set_pos(selRing, px[selected] - u(19), py[selected] - u(19));
    lv_obj_set_hidden(selRing, false);
    placeTrail(data, selected, px[selected], py[selected]);
  } else {
    lv_obj_set_hidden(selRing, true);
    lv_obj_set_hidden(trailLine, true);
  }
}

void styleMarkers(const FlightRadarSnapshot &data) {
  const int selected = findSelected(data);
  for (uint8_t i = 0; i < data.count; ++i) {
    const Aircraft &a = data.aircraft[i];
    lv_obj_t *img = planeImg[i];
    const lv_image_dsc_t *icon = iconFor(a);
    if (lv_image_get_src(img) != icon) lv_image_set_src(img, icon);
    lv_obj_set_style_image_recolor(img, lv_color_hex(i == selected ? C_SELECT : altitudeColor(a)), 0);
    lv_image_set_scale(img, iconScale(a) + (i == selected ? 40 : 0));
    lv_image_set_rotation(img, a.hasHeading ? (int32_t)lroundf(a.headingDegrees * 10.0f) : 0);
  }
}

void renderList(const FlightRadarSnapshot &data) {
  const bool showList = data.count > 0;
  lv_obj_set_hidden(detailView, true);
  lv_obj_set_hidden(listView, false);
  for (uint8_t r = 0; r < LIST_ROWS; ++r) {
    if (!showList || r >= data.count) { lv_obj_set_hidden(listRow[r], true); continue; }
    const Aircraft &a = data.aircraft[r];
    lv_obj_set_hidden(listRow[r], false);
    lv_obj_set_style_bg_color(listDot[r], lv_color_hex(altitudeColor(a)), 0);
    setLabelIfChanged(listCall[r], a.callsign[0] ? a.callsign : (a.registration[0] ? a.registration : a.icao24));
    char alt[12], km[12], sub[40];
    formatAltitude(a, alt, sizeof alt);
    formatKm(a.distanceNm * 1.852f, km, sizeof km);
    snprintf(sub, sizeof sub, "%s  •  %s", alt, km);
    setLabelIfChanged(listSub[r], sub);
  }
  if (showList) {
    lv_obj_set_hidden(listEmpty, true);
    setLabelIfChanged(listTitle, T("MAIS PRÓXIMOS", "NEAREST"));
  } else {
    lv_obj_set_hidden(listEmpty, false);
    setLabelIfChanged(listTitle, "RADAR");
    char msg[96];
    if (data.status == FlightRadarStatus::LOADING) snprintf(msg, sizeof msg, T("Buscando aeronaves perto de %s...", "Searching aircraft near %s..."), data.airportCode);
    else if (data.status == FlightRadarStatus::EMPTY) snprintf(msg, sizeof msg, T("Nenhuma aeronave em %.0f km de %s.", "No aircraft within %.0f km of %s."), data.radiusKm, data.airportCode);
    else snprintf(msg, sizeof msg, "%s", data.message);
    setLabelIfChanged(listEmpty, msg);
  }
}

void renderDetails(const Aircraft &a) {
  lv_obj_set_hidden(listView, true);
  lv_obj_set_hidden(detailView, false);
  setLabelIfChanged(dTitle, a.callsign[0] ? a.callsign : (a.registration[0] ? a.registration : a.icao24));

  AircraftDetails details;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  const AircraftDetails *cached = findDetails(a.icao24, a.callsign);
  if (cached) details = *cached;
  xSemaphoreGive(radarMtx);

  char line[64];
  const bool ready = details.state == DetailsState::READY;
  if (details.state == DetailsState::LOADING || details.state == DetailsState::NONE)
    setLabelIfChanged(dAirline, T("Buscando rota...", "Searching route..."));
  else if (ready && details.airline[0]) setLabelIfChanged(dAirline, details.airline);
  else if (ready && details.owner[0]) setLabelIfChanged(dAirline, details.owner);
  else setLabelIfChanged(dAirline, details.state == DetailsState::FAILED ? T("Rota indisponível", "Route unavailable") : T("Voo sem rota cadastrada", "Flight without a known route"));

  if (ready && details.originCode[0] && details.destCode[0]) {
    snprintf(line, sizeof line, "%s " LV_SYMBOL_RIGHT " %s", details.originCode, details.destCode);
    setLabelIfChanged(dRoute, line);
    snprintf(line, sizeof line, "%s - %s", details.originCity, details.destCity);
    setLabelIfChanged(dCities, line);
  } else {
    setLabelIfChanged(dRoute, "--- " LV_SYMBOL_RIGHT " ---");
    setLabelIfChanged(dCities, "");
  }
  if (ready && details.model[0]) setLabelIfChanged(dModel, details.model);
  else setLabelIfChanged(dModel, a.type[0] ? a.type : T("Modelo desconhecido", "Unknown model"));

  char v[24];
  formatAltitude(a, v, sizeof v);
  setLabelIfChanged(dValue[0], v);
  if (a.hasSpeed) snprintf(v, sizeof v, "%.0f kt", a.speedKnots); else snprintf(v, sizeof v, "--");
  setLabelIfChanged(dValue[1], v);
  if (a.hasHeading) snprintf(v, sizeof v, "%03.0f°", a.headingDegrees); else snprintf(v, sizeof v, "--");
  setLabelIfChanged(dValue[2], v);
  if (a.hasVerticalRate && fabsf(a.verticalRateFpm) >= 100)
    snprintf(v, sizeof v, "%s%.0f", a.verticalRateFpm > 0 ? LV_SYMBOL_UP " " : LV_SYMBOL_DOWN " ", fabsf(a.verticalRateFpm));
  else snprintf(v, sizeof v, "%s", a.hasVerticalRate ? T("nivelado", "level") : "--");
  setLabelIfChanged(dValue[3], v);
  formatKm(a.distanceNm * 1.852f, v, sizeof v);
  setLabelIfChanged(dValue[4], v);
  setLabelIfChanged(dValue[5], a.squawk[0] ? a.squawk : "--");
  setColorIfChanged(dValue[5], LV_STYLE_TEXT_COLOR, lv_color_hex(a.emergency ? C_ALERT : C_TEXT));

  snprintf(line, sizeof line, "%s%s%s", a.registration[0] ? a.registration : a.icao24,
           a.type[0] ? "  •  " : "", a.type);
  setLabelIfChanged(dFooter, line);
}

void renderPanel(const FlightRadarSnapshot &data) {
  const int selected = findSelected(data);
  if (selected >= 0) renderDetails(data.aircraft[selected]);
  else renderList(data);
}

void renderMap() {
  int8_t front;
  uint32_t version;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  front = mapFront;
  version = mapVersion;
  xSemaphoreGive(radarMtx);
  if (version == renderedMapVersion) return;
  renderedMapVersion = version;
  if (!mapAreaValid || front < 0 || !mapBuffer[front]) {
    lv_obj_set_hidden(mapImg, true);
    lv_obj_set_hidden(attribution, true);
    mapShownByUi = -1;
    return;
  }
  // Same descriptor may be reused with new pixels: force a redraw.
  lv_image_set_src(mapImg, &mapDsc[front]);
  lv_obj_invalidate(mapImg);
  lv_obj_set_hidden(mapImg, false);
  if (mapFrontStreets) lv_obj_set_hidden(attribution, false);
  else lv_obj_set_hidden(attribution, true);
  mapShownByUi = front;
}

void renderRange(const FlightRadarSnapshot &data) {
  char text[16];
  snprintf(text, sizeof text, "%.0f km", data.radiusKm);
  setLabelIfChanged(rangeText, text);
  for (int r = 0; r < 3; ++r) {
    formatKm(data.radiusKm * (r + 1) / 3.0f, text, sizeof text);
    if (r < 2) { char *sp = strchr(text, ' '); if (sp) *sp = 0; }   // only the outer ring shows "km"
    setLabelIfChanged(ringLabel[r], text);
  }
  char airport[40];
  snprintf(airport, sizeof airport, "%s  •  %s", data.airportCode, data.airportName);
  setLabelIfChanged(airportLabel, airport);
}

void placeHome(const FlightRadarSnapshot &data);

void renderSnapshot(const FlightRadarSnapshot &data) {
  setLabelIfChanged(statusText, statusName(data.status));
  setColorIfChanged(statusDot, LV_STYLE_BG_COLOR, lv_color_hex(statusColor(data.status)));
  renderRange(data);
  placeHome(data);
  styleMarkers(data);
  placeAircraft(data);
  renderPanel(data);
  renderedAgeSeconds = UINT32_MAX;
  renderAge(data);
}

// ---------------------------------------------------------------- events
void selectHex(const char *hex) {
  snprintf(selectedHex, sizeof selectedHex, "%s", hex ? hex : "");
  const int sel = findSelected(*uiCopy);
  if (sel >= 0) requestSelectedDetails(uiCopy->aircraft[sel]);
  styleMarkers(*uiCopy);
  placeAircraft(*uiCopy);
  renderPanel(*uiCopy);
}

void planeClickEvent(lv_event_t *e) {
  const int i = (int)(intptr_t)lv_event_get_user_data(e);
  if (i < uiCopy->count) selectHex(uiCopy->aircraft[i].icao24);
}

void rowClickEvent(lv_event_t *e) {
  const int r = (int)(intptr_t)lv_event_get_user_data(e);
  if (r < uiCopy->count) selectHex(uiCopy->aircraft[r].icao24);
}

void closeDetailsEvent(lv_event_t *) { selectHex(nullptr); }

void scopeClickEvent(lv_event_t *) { if (selectedHex[0]) selectHex(nullptr); }

void manualRefreshEvent(lv_event_t *) {
  if (requestRefresh) requestRefresh();
  setLabelIfChanged(statusText, "ATUALIZANDO");
}

void rangeClickEvent(lv_event_t *) {
  static const uint8_t ranges[] = {5, 10, 25, 50};
  uint8_t current = (uint8_t)lroundf(uiCopy->radiusKm), next = ranges[0];
  for (size_t i = 0; i < sizeof ranges; ++i)
    if (ranges[i] == current) { next = ranges[(i + 1) % sizeof ranges]; break; }
  setFlightRadarRadiusKm(next);
}

void mapClickEvent(lv_event_t *) {
  mapEnabled = !mapEnabled;
  prefs.putBool("radarMap", mapEnabled);
  lv_obj_set_style_text_color(mapText, lv_color_hex(mapEnabled ? C_ACCENT : C_MUTED), 0);
  renderedMapVersion = UINT32_MAX;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  mapRetryAfterMs = 0;
  mapVersion = mapVersion + 1;
  xSemaphoreGive(radarMtx);
  renderMap();
  if (requestRefresh) requestRefresh();   // network task rebuilds the image (with/without streets)
}

void sweepTimerCb(lv_timer_t *) {
  sweepAngle = (sweepAngle + 4) % 360;
  static const int spans[3][2] = {{10, 0}, {26, 10}, {50, 26}};
  for (int k = 0; k < 3; ++k)
    lv_arc_set_angles(sweepArc[k], (sweepAngle - spans[k][0] + 360) % 360, (sweepAngle - spans[k][1] + 360) % 360);
  const float a = sweepAngle * 0.017453292f;
  sweepPoints[1].x = SCOPE_CX + (int)lroundf(cosf(a) * (SCOPE_R - 1));
  sweepPoints[1].y = SCOPE_CY + (int)lroundf(sinf(a) * (SCOPE_R - 1));
  lv_line_set_points(sweepLine, sweepPoints, 2);
  // Location pulse rides on this same timer: no extra frames, only ~24x24 px redrawn.
  if (homeVisible) {
    // Expanding ring (ease-out) that fades out, then a short pause.
    constexpr uint32_t PERIOD = 2000, GROW = 1400;
    homePhaseMs = (homePhaseMs + SWEEP_PERIOD_MS) % PERIOD;
    if (homePhaseMs < GROW) {
      const float t = homePhaseMs / (float)GROW;
      const float e = 1 - (1 - t) * (1 - t);                // ease-out
      const int d = u(8) + (int)lroundf(u(26) * e);          // u(8) -> u(34) px
      const lv_opa_t o = (lv_opa_t)lroundf(230 * (1 - t));
      lv_obj_set_size(homeHalo, d, d);
      lv_obj_set_pos(homeHalo, homeX - d / 2, homeY - d / 2);
      lv_obj_set_style_border_opa(homeHalo, o, 0);
      lv_obj_set_style_bg_opa(homeHalo, o / 4, 0);
    } else if (homePhaseMs - GROW < SWEEP_PERIOD_MS) {
      lv_obj_set_style_border_opa(homeHalo, LV_OPA_TRANSP, 0);
      lv_obj_set_style_bg_opa(homeHalo, LV_OPA_TRANSP, 0);
    }
  }
}

// Device location from the weather settings ("Nome @ lat,lon" or the geocoded city).
void placeHome(const FlightRadarSnapshot &data) {
  if (!homeDot) { Log.println("Radar: ponto de localização não foi criado"); return; }
  if (cfg.lat == 0 && cfg.lon == 0) return;
  int x, y;
  project(cfg.lat, cfg.lon, data, x, y);
  const int dx = x - SCOPE_CX, dy = y - SCOPE_CY, r = SCOPE_R - u(12);
  const bool inside = dx * dx + dy * dy <= r * r;
  static int lastLogR = -1;
  if (inside != homeVisible || lastLogR != (int)data.radiusKm) {
    lastLogR = (int)data.radiusKm;
    Log.printf("Radar: localização -> x=%d y=%d (%s)\n", x, y, inside ? "visível" : "fora do raio");   // no coordinates in the log (privacy)
  }
  if (inside != homeVisible) {
    homeVisible = inside;
    if (inside) { lv_obj_set_hidden(homeDot, false); lv_obj_set_hidden(homeHalo, false); }
    else { lv_obj_set_hidden(homeDot, true); lv_obj_set_hidden(homeHalo, true); }
  }
  if (inside && (x != homeX || y != homeY)) {
    homeX = x; homeY = y;
    lv_obj_set_pos(homeDot, x - u(4), y - u(4));
  }
}

// ---------------------------------------------------------------- build
void buildScope(lv_obj_t *screen) {
  // Plain scope disc (visible when the map is off or still loading).
  scopeFill = makeBox(screen, SCOPE_R * 2, SCOPE_R * 2, C_SCOPE, LV_OPA_COVER, LV_RADIUS_CIRCLE);
  lv_obj_set_pos(scopeFill, SCOPE_CX - SCOPE_R, SCOPE_CY - SCOPE_R);
  lv_obj_set_style_bg_grad_color(scopeFill, lv_color_hex(0x0C2B2A), 0);
  lv_obj_set_style_bg_grad_dir(scopeFill, LV_GRAD_DIR_VER, 0);
  lv_obj_set_clickable(scopeFill, true);
  lv_obj_add_event_cb(scopeFill, scopeClickEvent, LV_EVENT_CLICKED, nullptr);

  for (int i = 0; i < 2; ++i) {
    lv_memzero(&mapDsc[i], sizeof mapDsc[i]);
    mapDsc[i].header.magic = LV_IMAGE_HEADER_MAGIC;
    mapDsc[i].header.cf = LV_COLOR_FORMAT_RGB565;
    mapDsc[i].header.w = MAP_SIZE;
    mapDsc[i].header.h = MAP_SIZE;
    mapDsc[i].header.stride = MAP_SIZE * 2;
    mapDsc[i].data_size = MAP_SIZE * MAP_SIZE * 2;
  }
  mapImg = lv_image_create(screen);
  lv_obj_set_pos(mapImg, SCOPE_CX - SCOPE_R, SCOPE_CY - SCOPE_R);
  lv_obj_set_size(mapImg, MAP_SIZE, MAP_SIZE);
  lv_obj_set_clickable(mapImg, false);
  lv_obj_set_hidden(mapImg, true);

  // Sweep: three fading wedges + a bright leading edge.
  static const lv_opa_t sweepOpa[3] = {LV_OPA_40, LV_OPA_20, LV_OPA_10};
  for (int k = 0; k < 3; ++k) {
    lv_obj_t *arc = lv_arc_create(screen);
    lv_obj_set_size(arc, SCOPE_R * 2, SCOPE_R * 2);
    lv_obj_set_pos(arc, SCOPE_CX - SCOPE_R, SCOPE_CY - SCOPE_R);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, SCOPE_R, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, sweepOpa[k], LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    lv_obj_set_clickable(arc, false);
    lv_arc_set_angles(arc, 0, 1);
    if (!SWEEP_ENABLED) lv_obj_set_hidden(arc, true);
    sweepArc[k] = arc;
  }
  sweepPoints[0].x = SCOPE_CX;
  sweepPoints[0].y = SCOPE_CY;
  sweepPoints[1] = sweepPoints[0];
  sweepLine = lv_line_create(screen);
  lv_obj_set_pos(sweepLine, 0, 0);
  lv_obj_set_style_line_color(sweepLine, lv_color_hex(0x9FFFEA), 0);
  lv_obj_set_style_line_width(sweepLine, u(2), 0);
  lv_obj_set_style_line_opa(sweepLine, LV_OPA_80, 0);
  lv_obj_set_clickable(sweepLine, false);
  lv_line_set_points(sweepLine, sweepPoints, 2);
  if (!SWEEP_ENABLED) lv_obj_set_hidden(sweepLine, true);

  // Range rings + crosshair.
  for (int n = 1; n <= 3; ++n) {
    const int d = SCOPE_R * 2 * n / 3;
    lv_obj_t *ring = makeBox(screen, d, d, 0, LV_OPA_TRANSP, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(ring, SCOPE_CX - d / 2, SCOPE_CY - d / 2);
    lv_obj_set_style_border_color(ring, lv_color_hex(C_RING), 0);
    lv_obj_set_style_border_width(ring, n == 3 ? u(2) : u(1), 0);
    lv_obj_set_style_border_opa(ring, n == 3 ? LV_OPA_COVER : LV_OPA_60, 0);
    ringLabel[n - 1] = makeText(screen, "", fontP4(u(14)), C_MUTED);
    lv_obj_set_pos(ringLabel[n - 1], SCOPE_CX + d / 2 * 707 / 1000 + u(2), SCOPE_CY + d / 2 * 707 / 1000 - u(4));
  }
  static lv_point_precise_t crossH[2] = {{SCOPE_CX - SCOPE_R, SCOPE_CY}, {SCOPE_CX + SCOPE_R, SCOPE_CY}};
  static lv_point_precise_t crossV[2] = {{SCOPE_CX, SCOPE_CY - SCOPE_R}, {SCOPE_CX, SCOPE_CY + SCOPE_R}};
  for (lv_point_precise_t *pts : {crossH, crossV}) {
    lv_obj_t *line = lv_line_create(screen);
    lv_obj_set_pos(line, 0, 0);
    lv_line_set_points(line, pts, 2);
    lv_obj_set_style_line_color(line, lv_color_hex(C_RING), 0);
    lv_obj_set_style_line_opa(line, LV_OPA_40, 0);
    lv_obj_set_style_line_width(line, u(1), 0);
    lv_obj_set_clickable(line, false);
  }

  // Compass bezel: tick every 10 deg, cardinal letters.
  static const char *cardinals[] = {"N", "E", "S", "W", "N", nullptr};
  lv_obj_t *scale = lv_scale_create(screen);
  const int bezel = SCOPE_R * 2 + u(18);
  lv_obj_set_size(scale, bezel, bezel);
  lv_obj_set_pos(scale, SCOPE_CX - bezel / 2, SCOPE_CY - bezel / 2);
  lv_scale_set_mode(scale, LV_SCALE_MODE_ROUND_INNER);
  lv_scale_set_range(scale, 0, 360);
  lv_scale_set_angle_range(scale, 360);
  lv_scale_set_rotation(scale, 270);
  lv_scale_set_total_tick_count(scale, 37);
  lv_scale_set_major_tick_every(scale, 9);
  lv_scale_set_label_show(scale, true);
  lv_scale_set_text_src(scale, cardinals);
  lv_obj_set_style_bg_opa(scale, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(scale, 0, 0);
  lv_obj_set_style_arc_width(scale, 0, LV_PART_MAIN);
  lv_obj_set_style_length(scale, u(5), LV_PART_ITEMS);
  lv_obj_set_style_line_width(scale, u(1), LV_PART_ITEMS);
  lv_obj_set_style_line_color(scale, lv_color_hex(C_RING), LV_PART_ITEMS);
  lv_obj_set_style_length(scale, u(9), LV_PART_INDICATOR);
  lv_obj_set_style_line_width(scale, u(2), LV_PART_INDICATOR);
  lv_obj_set_style_line_color(scale, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
  lv_obj_set_style_text_font(scale, fontP4(u(14)), LV_PART_INDICATOR);
  lv_obj_set_style_text_color(scale, lv_color_hex(C_TEXT), LV_PART_INDICATOR);
  lv_obj_set_clickable(scale, false);

  // Airport marker.
  lv_obj_t *center = makeBox(screen, u(8), u(8), C_SELECT, LV_OPA_COVER, u(2));
  lv_obj_set_pos(center, SCOPE_CX - u(4), SCOPE_CY - u(4));
  lv_obj_set_style_transform_rotation(center, 450, 0);
  lv_obj_set_style_transform_pivot_x(center, u(4), 0);
  lv_obj_set_style_transform_pivot_y(center, u(4), 0);

  // Device location: soft red halo + red dot with a thin white rim (no label).
  homeHalo = makeBox(screen, u(8), u(8), C_HOME, LV_OPA_TRANSP, LV_RADIUS_CIRCLE);
  lv_obj_set_style_border_color(homeHalo, lv_color_hex(C_HOME), 0);
  lv_obj_set_style_border_width(homeHalo, u(2), 0);
  lv_obj_set_style_border_opa(homeHalo, LV_OPA_TRANSP, 0);
  lv_obj_set_hidden(homeHalo, true);
  homeDot = makeBox(screen, u(8), u(8), C_HOME, LV_OPA_COVER, LV_RADIUS_CIRCLE);
  lv_obj_set_hidden(homeDot, true);

  // Selected aircraft trail + highlight ring.
  trailLine = lv_line_create(screen);
  lv_obj_set_pos(trailLine, 0, 0);
  lv_obj_set_style_line_color(trailLine, lv_color_hex(C_SELECT), 0);
  lv_obj_set_style_line_width(trailLine, u(2), 0);
  lv_obj_set_style_line_opa(trailLine, LV_OPA_70, 0);
  lv_obj_set_style_line_rounded(trailLine, true, 0);
  lv_obj_set_clickable(trailLine, false);
  lv_obj_set_hidden(trailLine, true);
  selRing = makeBox(screen, u(38), u(38), 0, LV_OPA_TRANSP, LV_RADIUS_CIRCLE);
  lv_obj_set_style_border_color(selRing, lv_color_hex(C_SELECT), 0);
  lv_obj_set_style_border_width(selRing, u(2), 0);
  lv_obj_set_hidden(selRing, true);

  // Aircraft marker pool (one image each, recoloured + rotated by LVGL).
  for (uint8_t i = 0; i < FLIGHT_RADAR_MAX_AIRCRAFT; ++i) {
    lv_obj_t *img = lv_image_create(screen);
    lv_image_set_src(img, &radar_icon_jet);
    lv_obj_set_size(img, ICON_PX, ICON_PX);
    lv_image_set_pivot(img, ICON_PX / 2, ICON_PX / 2);
    lv_image_set_antialias(img, true);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_clickable(img, true);
    lv_obj_set_ext_click_area(img, u(8));
    lv_obj_add_event_cb(img, planeClickEvent, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_set_hidden(img, true);
    planeImg[i] = img;
  }
  for (uint8_t t = 0; t < TAG_COUNT; ++t) {
    lv_obj_t *tag = makeText(screen, "", fontP4(u(14)), C_TEXT);
    lv_obj_set_style_bg_color(tag, lv_color_hex(0x031012), 0);
    lv_obj_set_style_bg_opa(tag, LV_OPA_80, 0);
    lv_obj_set_style_border_width(tag, u(1), 0);
    lv_obj_set_style_radius(tag, u(4), 0);
    lv_obj_set_style_pad_hor(tag, u(4), 0);
    lv_obj_set_style_pad_ver(tag, u(1), 0);
    lv_obj_set_hidden(tag, true);
    tagLabel[t] = tag;
  }

  // Corner pills (outside the circle).
  rangePill = makePill(screen, u(252), u(4), u(64), rangeClickEvent);
  rangeText = makeText(rangePill, "10 km", fontP4(u(14)), C_ACCENT);
  lv_obj_center(rangeText);
  statusPill = makePill(screen, u(4), u(290), u(96), manualRefreshEvent);
  statusDot = makeBox(statusPill, u(8), u(8), 0x35E08F, LV_OPA_COVER, LV_RADIUS_CIRCLE);
  lv_obj_align(statusDot, LV_ALIGN_LEFT_MID, u(9), 0);
  statusText = makeText(statusPill, T("BUSCANDO", "SEARCHING"), fontP4(u(14)), C_TEXT);
  lv_obj_align(statusText, LV_ALIGN_LEFT_MID, u(22), 0);
  mapPill = makePill(screen, u(252), u(290), u(64), mapClickEvent);
  mapText = makeText(mapPill, "MAPA", fontP4(u(14)), mapEnabled ? C_ACCENT : C_MUTED);
  lv_obj_center(mapText);
  attribution = makeText(screen, "Esri", fontP4(u(14)), C_MUTED);
  lv_obj_set_pos(attribution, u(214), u(296));
  lv_obj_set_hidden(attribution, true);
}

void buildPanel(lv_obj_t *screen) {
  clockLabel = makeText(screen, "--:--", fontP4(u(28)), C_TEXT);
  lv_obj_set_pos(clockLabel, PANEL_X + u(2), u(2));
  lv_obj_t *refresh = makePill(screen, PANEL_X + PANEL_W - u(36), u(6), u(36), manualRefreshEvent);
  lv_obj_t *refreshIcon = makeText(refresh, LV_SYMBOL_REFRESH, fontP4(u(14)), C_ACCENT);
  lv_obj_center(refreshIcon);
  airportLabel = makeText(screen, "", fontP4(u(14)), C_ACCENT);
  lv_obj_set_pos(airportLabel, PANEL_X + u(2), u(38));
  lv_obj_set_width(airportLabel, PANEL_W);
  lv_label_set_long_mode(airportLabel, LV_LABEL_LONG_DOT);
  countLabel = makeText(screen, "", fontP4(u(14)), C_MUTED);
  lv_obj_set_pos(countLabel, PANEL_X + u(2), u(56));

  lv_obj_t *card = makeBox(screen, PANEL_W, u(238), C_PANEL, LV_OPA_COVER, u(14));
  lv_obj_set_pos(card, PANEL_X, u(78));
  lv_obj_set_style_border_color(card, lv_color_hex(C_PANEL_BORDER), 0);
  lv_obj_set_style_border_width(card, u(1), 0);
  const int inner = PANEL_W - 16;

  // ---- list of the nearest aircraft
  listView = makeBox(card, inner, u(222), 0, LV_OPA_TRANSP, 0);
  lv_obj_set_pos(listView, u(8), u(8));
  listTitle = makeText(listView, T("MAIS PRÓXIMOS", "NEAREST"), fontP4(u(14)), C_MUTED);
  lv_obj_set_pos(listTitle, 0, 0);
  listEmpty = makeText(listView, "", fontP4(u(14)), C_MUTED);
  lv_obj_set_width(listEmpty, inner);
  lv_obj_set_pos(listEmpty, 0, u(28));
  lv_label_set_long_mode(listEmpty, LV_LABEL_LONG_WRAP);
  for (uint8_t r = 0; r < LIST_ROWS; ++r) {
    lv_obj_t *row = makeBox(listView, inner, u(38), 0x12302F, LV_OPA_TRANSP, u(8));
    lv_obj_set_pos(row, 0, u(22) + r * u(40));
    lv_obj_set_clickable(row, true);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(row, rowClickEvent, LV_EVENT_CLICKED, (void *)(intptr_t)r);
    listDot[r] = makeBox(row, u(8), u(8), C_ACCENT, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(listDot[r], u(2), u(6));
    listCall[r] = makeText(row, "", fontP4(u(14)), C_TEXT);
    lv_obj_set_pos(listCall[r], u(16), u(1));
    listSub[r] = makeText(row, "", fontP4(u(14)), C_MUTED);
    lv_obj_set_pos(listSub[r], u(16), u(19));
    lv_obj_set_width(listSub[r], inner - u(18));
    lv_label_set_long_mode(listSub[r], LV_LABEL_LONG_DOT);
    lv_obj_set_hidden(row, true);
    listRow[r] = row;
  }

  // ---- selected aircraft
  detailView = makeBox(card, inner, u(222), 0, LV_OPA_TRANSP, 0);
  lv_obj_set_pos(detailView, u(8), u(8));
  lv_obj_set_hidden(detailView, true);
  dTitle = makeText(detailView, "", fontP4(u(20)), C_SELECT);
  lv_obj_set_pos(dTitle, 0, 0);
  lv_obj_t *close = makePill(detailView, inner - u(28), 0, u(28), closeDetailsEvent);
  lv_obj_t *closeIcon = makeText(close, LV_SYMBOL_CLOSE, fontP4(u(14)), C_TEXT);
  lv_obj_center(closeIcon);
  auto line = [&](int y, const lv_font_t *font, uint32_t color) {
    lv_obj_t *l = makeText(detailView, "", font, color);
    lv_obj_set_pos(l, 0, y);
    lv_obj_set_width(l, inner);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    return l;
  };
  dAirline = line(u(26), fontP4(u(14)), C_MUTED);
  dRoute = line(u(44), fontP4(u(20)), C_TEXT);
  dCities = line(u(68), fontP4(u(14)), C_MUTED);
  dModel = line(u(86), fontP4(u(14)), C_ACCENT);
  static const char *captions[6] = {"ALT", "VEL", "RUMO", "SUBIDA", "DIST", "SQUAWK"};
  for (int k = 0; k < 6; ++k) {
    const int x = (k % 3) * (inner / 3), y = u(106) + (k / 3) * u(40);   // 3 columns: the panel is wider
    lv_obj_t *cap = makeText(detailView, captions[k], fontP4(u(14)), C_MUTED);
    lv_obj_set_style_text_opa(cap, LV_OPA_70, 0);
    lv_obj_set_pos(cap, x, y);
    dValue[k] = makeText(detailView, "--", fontP4(u(14)), C_TEXT);
    lv_obj_set_pos(dValue[k], x, y + u(15));
  }
  dFooter = line(u(204), fontP4(u(14)), C_MUTED);
}
}  // namespace radar
