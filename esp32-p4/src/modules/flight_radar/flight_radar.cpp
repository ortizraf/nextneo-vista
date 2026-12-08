// Flight radar screen, P4 5" (1280x720 landscape): the S3 layout (480x320) scaled by u(),
// with a wider side panel, a high-resolution street map (666 px) and 64 px plane icons.
//
//  +-------------------------------+--------------------+
//  | [<]                    [10km] |  08:32        [↻]  |
//  |        .-~~~~~~~~-.           |  CGH · Congonhas   |
//  |      /  map + rings \         |  12 aviões · 3 s   |
//  |     |   sweep  ✈ TAM3 |       | +----------------+ |
//  |      \     ✈        /         | | list / details | |
//  |        '-________-'           | |                | |
//  | [● AO VIVO]           [MAPA]  | +----------------+ |
//  +-------------------------------+--------------------+
//
// Threads: the network task writes `snapshot`, map buffers and the details
// cache under `mtx`; the UI thread copies what changed and renders. Big
// buffers are in PSRAM so the internal heap stays free for TLS.
// Airport geometry drawn into the map image (modules/flight_airport/flight_airport.cpp).
#include "modules/flight_radar/radar_p4.h"

namespace radar {
SemaphoreHandle_t radarMtx = xSemaphoreCreateMutex();   // radar data (not the app-wide mtx)
// ---------------------------------------------------------------- shared state (radarMtx)
FlightRadarSnapshot *snapshot = nullptr;       // network -> UI
Aircraft *freshAircraft = nullptr;             // network scratch
AircraftDetails *detailsCache = nullptr;       // DETAILS_CACHE entries
uint32_t detailsVersion = 0;
uint16_t *mapBuffer[2] = {nullptr, nullptr};   // PSRAM, MAP_SIZE^2 RGB565
volatile int8_t mapFront = -1;                 // buffer the UI should show
volatile uint32_t mapVersion = 0;
volatile int8_t mapShownByUi = -1;             // buffer the UI is showing now
volatile bool mapAreaValid = false;            // front buffer matches the current area
volatile bool mapFrontStreets = false;         // front buffer has the street map (shows "Esri")
bool mapEnabled = true;                        // MAPA button: street map on/off (airport always drawn)
// map key the network task has loaded (network task only)
double mapLat = 0, mapLon = 0;
float mapRadius = 0;
bool mapStreets = false, mapAirport = false;   // what the loaded image contains
uint32_t mapRetryAfterMs = 0, airportRetryAfterMs = 0;
volatile bool radarActive = false;
lv_obj_t *flightRadarView;
void (*requestRefresh)() = [] { postScreenJob(RADAR_JOB_UPDATE); };
void (*requestDetails)() = [] { postScreenJob(RADAR_JOB_DETAILS); };

// ---------------------------------------------------------------- UI state
FlightRadarSnapshot *uiCopy = nullptr;
Trail *trails = nullptr;                       // one per aircraft slot, PSRAM
uint32_t renderedVersion = UINT32_MAX, renderedDetailsVersion = UINT32_MAX;
uint32_t renderedMapVersion = UINT32_MAX;
uint32_t renderedAgeSeconds = UINT32_MAX;
char selectedHex[7] = {};
lv_image_dsc_t mapDsc[2];

lv_obj_t *homeHalo, *homeDot;                  // device location (cfg.lat/lon), pulsing
bool homeVisible = false;
int homeX = 0, homeY = 0;
uint32_t homePhaseMs = 0;
lv_obj_t *mapImg, *scopeFill, *sweepArc[3], *sweepLine, *trailLine, *selRing;
lv_obj_t *planeImg[FLIGHT_RADAR_MAX_AIRCRAFT];
lv_obj_t *tagLabel[TAG_COUNT];
lv_obj_t *ringLabel[3];
lv_obj_t *rangePill, *rangeText, *statusPill, *statusDot, *statusText, *mapPill, *mapText, *attribution;
lv_obj_t *clockLabel, *airportLabel, *countLabel;
lv_obj_t *listView, *listTitle, *listEmpty;
lv_obj_t *listRow[LIST_ROWS], *listDot[LIST_ROWS], *listCall[LIST_ROWS], *listSub[LIST_ROWS];
lv_obj_t *detailView, *dTitle, *dAirline, *dRoute, *dCities, *dModel, *dFooter;
lv_obj_t *dValue[6];
lv_timer_t *sweepTimer = nullptr;
int sweepAngle = 0;
lv_point_precise_t sweepPoints[2];
lv_point_precise_t trailPoints[TRAIL_POINTS + 1];

void ensureState() {
  if (snapshot) return;
  snapshot = new (psramCalloc(1, sizeof(FlightRadarSnapshot))) FlightRadarSnapshot();
  uiCopy = new (psramCalloc(1, sizeof(FlightRadarSnapshot))) FlightRadarSnapshot();
  freshAircraft = (Aircraft *)psramCalloc(FLIGHT_RADAR_MAX_AIRCRAFT, sizeof(Aircraft));
  detailsCache = (AircraftDetails *)psramCalloc(DETAILS_CACHE, sizeof(AircraftDetails));
  for (uint8_t i = 0; i < DETAILS_CACHE; ++i) new (&detailsCache[i]) AircraftDetails();
  trails = (Trail *)psramCalloc(FLIGHT_RADAR_MAX_AIRCRAFT, sizeof(Trail));
}

// ---------------------------------------------------------------- helpers
const char *statusName(FlightRadarStatus status) {
  switch (status) {
    case FlightRadarStatus::LOADING: return T("BUSCANDO", "SEARCHING");
    case FlightRadarStatus::ONLINE: return T("AO VIVO", "LIVE");
    case FlightRadarStatus::STALE: return T("ATRASADO", "DELAYED");
    case FlightRadarStatus::OFFLINE: return "OFFLINE";
    case FlightRadarStatus::EMPTY: return T("SEM VOOS", "NO FLIGHTS");
  }
  return "--";
}

uint32_t statusColor(FlightRadarStatus status) {
  switch (status) {
    case FlightRadarStatus::ONLINE: return 0x35E08F;
    case FlightRadarStatus::EMPTY: return C_MUTED;
    case FlightRadarStatus::LOADING: return C_ACCENT;
    default: return C_GROUND;
  }
}

// FR24-like altitude colouring: easy to tell climbing traffic from overflights.
uint32_t altitudeColor(const Aircraft &a) {
  if (a.emergency) return C_ALERT;
  if (a.onGround) return C_GROUND;
  if (!a.hasAltitude) return 0xB8C7C4;
  if (a.altitudeFeet < 2000) return 0x4ADE80;
  if (a.altitudeFeet < 10000) return 0x6DE8FF;
  if (a.altitudeFeet < 25000) return 0x7AA2FF;
  return 0xC79BFF;
}

bool typeIn(const char *type, const char *const *list, size_t n) {
  for (size_t i = 0; i < n; ++i) if (!strncmp(type, list[i], strlen(list[i]))) return true;
  return false;
}

const lv_image_dsc_t *iconFor(const Aircraft &a) {
  static const char *const helis[] = {"R22", "R44", "R66", "EC", "AS3", "AS5", "B06", "B407", "B412",
                                      "S76", "S92", "A109", "A119", "A139", "H1", "H2"};
  static const char *const lights[] = {"C1", "C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "PA",
                                       "BE", "SR2", "TBM", "PC12", "P28", "DA4", "M20", "BL8"};
  if (!strcmp(a.category, "A7") || typeIn(a.type, helis, sizeof helis / sizeof *helis)) return &radar_icon_heli;
  // Type prefixes like "C1" also match big types (C130), so only trust them
  // when the transponder doesn't report a medium/heavy category.
  const bool bigCategory = a.category[0] == 'A' && a.category[1] >= '3' && a.category[1] <= '6';
  if (!strcmp(a.category, "A1") || (!bigCategory && typeIn(a.type, lights, sizeof lights / sizeof *lights)))
    return &radar_icon_light;
  return &radar_icon_jet;
}

uint32_t iconScale(const Aircraft &a) {
  static const char *const heavy[] = {"A30", "A31", "A33", "A34", "A35", "A38", "B74", "B76", "B77",
                                      "B78", "IL96", "MD11", "B2", "C5", "A124", "A400"};
  if (!strcmp(a.category, "A5") || typeIn(a.type, heavy, sizeof heavy / sizeof *heavy)) return 256;
  if (!strcmp(a.category, "A1") || !strcmp(a.category, "A7")) return 180;
  if (!strcmp(a.category, "A2")) return 196;
  return 216;
}

void formatAltitude(const Aircraft &a, char *out, size_t size) {
  if (a.onGround) snprintf(out, size, T("solo", "ground"));
  else if (!a.hasAltitude) snprintf(out, size, "--");
  else if (a.altitudeFeet >= 10000) snprintf(out, size, "FL%03d", (int)lroundf(a.altitudeFeet / 100.0f));
  else snprintf(out, size, "%d ft", (int)(lroundf(a.altitudeFeet / 50.0f) * 50));
}

void formatKm(float km, char *out, size_t size) {
  if (km < 10) snprintf(out, size, "%.1f km", km);
  else snprintf(out, size, "%.0f km", km);
  for (char *p = out; *p; ++p) if (*p == '.') *p = ',';
}

int findSelected(const FlightRadarSnapshot &data) {
  if (!selectedHex[0]) return -1;
  for (uint8_t i = 0; i < data.count; ++i)
    if (!strcmp(data.aircraft[i].icao24, selectedHex)) return i;
  return -1;
}

// Dead reckoning: polls arrive every ~12 s, so between them each aircraft is
// moved along its track at ground speed. Positions are also corrected for the
// age of the last ADS-B position (seen_pos).
void extrapolate(const Aircraft &a, uint32_t fetchedMs, double &lat, double &lon) {
  lat = a.latitude;
  lon = a.longitude;
  if (a.onGround || !a.hasSpeed || !a.hasHeading || a.speedKnots < 30 || !fetchedMs) return;
  float dt = (millis() - fetchedMs) / 1000.0f + (a.hasPositionAge ? a.positionAgeSeconds : 0);
  if (dt > 45) dt = 45;
  const double distNm = a.speedKnots * dt / 3600.0;
  const double h = a.headingDegrees * 0.017453292519943295;
  lat += distNm * cos(h) / 60.0;
  lon += distNm * sin(h) / (60.0 * cos(a.latitude * 0.017453292519943295));
}

void project(double lat, double lon, const FlightRadarSnapshot &data, int &x, int &y) {
  Aircraft p;
  p.latitude = lat;
  p.longitude = lon;
  projectAircraft(p, data.centerLat, data.centerLon, data.radiusKm / 1.852f,
                  SCOPE_CX, SCOPE_CY, SCOPE_R, x, y);
}

bool insideScope(int x, int y, int margin) {
  const int dx = x - SCOPE_CX, dy = y - SCOPE_CY, r = SCOPE_R - margin;
  return dx * dx + dy * dy <= r * r;
}

lv_obj_t *makeBox(lv_obj_t *parent, int w, int h, uint32_t bg, lv_opa_t opa, int radius) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_opa(o, opa, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_style_shadow_width(o, 0, 0);
  lv_obj_set_scrollable(o, false);
  lv_obj_set_clickable(o, false);
  return o;
}

lv_obj_t *makePill(lv_obj_t *parent, int x, int y, int w, lv_event_cb_t cb) {
  lv_obj_t *pill = makeBox(parent, w, u(26), 0x0A2224, LV_OPA_80, u(13));
  lv_obj_set_pos(pill, x, y);
  lv_obj_set_style_border_color(pill, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_border_width(pill, u(1), 0);
  lv_obj_set_style_border_opa(pill, LV_OPA_60, 0);
  if (cb) {
    lv_obj_set_clickable(pill, true);
    lv_obj_set_ext_click_area(pill, u(6));
    lv_obj_add_event_cb(pill, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x16484A), LV_STATE_PRESSED);
  }
  return pill;
}

lv_obj_t *makeText(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color) {
  lv_obj_t *label = makeLabel(parent, text, font, color);
  lv_obj_set_clickable(label, false);
  return label;
}

// ---------------------------------------------------------------- details cache
AircraftDetails *findDetails(const char *hex, const char *callsign) {
  for (uint8_t i = 0; i < DETAILS_CACHE; ++i) {
    AircraftDetails &d = detailsCache[i];
    if (d.state != DetailsState::NONE && !strcmp(d.icao24, hex) && !strcmp(d.callsign, callsign)) return &d;
  }
  return nullptr;
}

// UI thread: make sure the route/model of the selected aircraft is known or queued.
void requestSelectedDetails(const Aircraft &a) {
  if (!a.icao24[0]) return;
  bool post = false;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  AircraftDetails *d = findDetails(a.icao24, a.callsign);
  if (!d || (d->state == DetailsState::FAILED && millis() - d->requestedMs > 30000UL)) {
    if (!d) {
      // Reuse the oldest entry.
      d = &detailsCache[0];
      for (uint8_t i = 1; i < DETAILS_CACHE; ++i)
        if (detailsCache[i].requestedMs < d->requestedMs) d = &detailsCache[i];
      *d = AircraftDetails();
      snprintf(d->icao24, sizeof d->icao24, "%s", a.icao24);
      snprintf(d->callsign, sizeof d->callsign, "%s", a.callsign);
    }
    d->state = DetailsState::LOADING;
    d->requestedMs = millis();
    ++detailsVersion;
    post = true;
  }
  xSemaphoreGive(radarMtx);
  if (post && requestDetails) requestDetails();
}

}  // namespace radar
using namespace radar;


// ================================================================ public API
bool flightRadarIsActive() { return radarActive; }

static void flightRadarOnEnter() {
  radarActive = true;
  renderedVersion = UINT32_MAX;
  renderedDetailsVersion = UINT32_MAX;
  renderedMapVersion = UINT32_MAX;
  renderedAgeSeconds = UINT32_MAX;
  if (sweepTimer && SWEEP_ENABLED) lv_timer_resume(sweepTimer);
}

static void flightRadarOnExit() {
  radarActive = false;
  selectedHex[0] = 0;
  if (sweepTimer) lv_timer_pause(sweepTimer);
}

// Plain scope (MAPA off): same vertical gradient as `scopeFill`, C_BG outside the disc.
static void fillPlainScope(uint16_t *buf) {
  const uint16_t bg = hexTo565(C_BG);
  const int c = MAP_SIZE / 2, r2 = c * c;
  const uint32_t a = C_SCOPE, b = 0x0C2B2A;
  for (int y = 0; y < MAP_SIZE; ++y) {
    const int t = y * 255 / (MAP_SIZE - 1);
    auto mix = [&](int sh) { return (((a >> sh) & 0xFF) * (255 - t) + ((b >> sh) & 0xFF) * t) / 255; };
    const uint16_t col = hexTo565((uint32_t)(mix(16) << 16 | mix(8) << 8 | mix(0)));
    const int dy = y - c;
    uint16_t *row = buf + y * MAP_SIZE;
    for (int x = 0; x < MAP_SIZE; ++x) { const int dx = x - c; row[x] = dx * dx + dy * dy > r2 ? bg : col; }
  }
}

static bool retryPassed(uint32_t at) { return !at || (int32_t)(millis() - at) >= 0; }

// Network task only. Builds the scope image ONCE per airport/radius/MAPA change:
// street map (optional) + the airport drawn on top. The UI just shows the image.
static void maybeFetchMap(double lat, double lon, float radiusKm, const char *code) {
  if (!radarActive || !screenJobStillCurrent()) return;
  const bool sameArea = mapAreaValid && mapFront >= 0 && mapLat == lat && mapLon == lon && mapRadius == radiusKm;
  if (sameArea) {
    const bool dropStreets = !mapEnabled && mapStreets;
    const bool addStreets = mapEnabled && !mapStreets && retryPassed(mapRetryAfterMs);
    const bool addAirport = !mapAirport && retryPassed(airportRetryAfterMs);
    if (!dropStreets && !addStreets && !addAirport) return;
  }
  // Compose into the buffer the UI is NOT showing.
  const int8_t target = mapShownByUi == 0 ? 1 : 0;
  if (!mapBuffer[target]) {
    mapBuffer[target] = (uint16_t *)heap_caps_malloc(MAP_SIZE * MAP_SIZE * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mapBuffer[target]) { mapRetryAfterMs = millis() + MAP_RETRY_MS; return; }
    mapDsc[target].data = (const uint8_t *)mapBuffer[target];
  }
  // 1) airport geometry: built-in / flash cache, or Overpass once (then cached)
  adsbLolReleaseConnection();            // one TLS context at a time
  const bool airportOk = airportEnsureRadarGeometry(code, lat, lon, true);
  airportRetryAfterMs = airportOk ? 0 : millis() + MAP_RETRY_MS;
  if (!screenJobStillCurrent()) return;
  // 2) street map
  bool streets = false;
  if (mapEnabled && retryPassed(mapRetryAfterMs)) {
    char error[48] = {};
    streets = fetchRadarMap(lat, lon, radiusKm, mapBuffer[target], MAP_SIZE, hexTo565(C_BG), error, sizeof error);
    mapRetryAfterMs = streets ? 0 : millis() + MAP_RETRY_MS;
    if (!screenJobStillCurrent()) return;
  }
  if (!streets) {
    if (mapEnabled && !airportOk) return;          // nothing new to show yet
    fillPlainScope(mapBuffer[target]);
  }
  // 3) airport on top
  if (airportOk) airportDrawRadarOverlay(radiusKm, mapBuffer[target], MAP_SIZE);
  mapLat = lat; mapLon = lon; mapRadius = radiusKm;
  mapStreets = streets; mapAirport = airportOk;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  mapFront = target;
  mapFrontStreets = streets;
  // Only valid if the user didn't switch airport/radius while downloading.
  mapAreaValid = snapshot->centerLat == lat && snapshot->centerLon == lon && snapshot->radiusKm == radiusKm;
  mapVersion = mapVersion + 1;
  xSemaphoreGive(radarMtx);
}

bool updateFlightRadarData() {
  ensureState();
  if (!radarActive || !screenJobStillCurrent()) return false;
  uint8_t count = 0;
  char error[48] = {};
  double centerLat, centerLon;
  float radiusKm;
  char code[8];
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  snprintf(code, sizeof code, "%s", snapshot->airportCode);
  centerLat = snapshot->centerLat;
  centerLon = snapshot->centerLon;
  radiusKm = snapshot->radiusKm;
  xSemaphoreGive(radarMtx);
  // ADSB.lol first; if it fails (429, connection refused, timeout...) the SAME poll uses
  // adsb.fi (same readsb data). A source that failed rests 12 s, doubling up to 2 min,
  // and is skipped meanwhile; each success clears its rest. One source per poll.
  struct SrcRest { uint32_t until, ms; };
  static SrcRest lolRest = {0, 0}, fiRest = {0, 0};
  auto resting = [](const SrcRest &r) { return r.ms && (int32_t)(millis() - r.until) < 0; };
  auto fail = [](SrcRest &r, const char *name) {
    r.ms = r.ms ? (r.ms * 2 > 120000UL ? 120000UL : r.ms * 2) : 12000UL;
    r.until = millis() + r.ms;
    Log.printf("Radar: %s em pausa por %lus\n", name, (unsigned long)(r.ms / 1000));
  };
  bool ok = false;
  if (!resting(lolRest)) {
    ok = adsbLolProvider().fetch(centerLat, centerLon, radiusKm / 1.852f,
        freshAircraft, FLIGHT_RADAR_MAX_AIRCRAFT, count, error, sizeof error, screenJobStillCurrent);
    if (ok) lolRest = {0, 0}; else if (screenJobStillCurrent()) fail(lolRest, "ADSB.lol");
  }
  if (!ok && !resting(fiRest) && screenJobStillCurrent()) {
    ok = adsbFiProvider().fetch(centerLat, centerLon, radiusKm / 1.852f,
        freshAircraft, FLIGHT_RADAR_MAX_AIRCRAFT, count, error, sizeof error, screenJobStillCurrent);
    if (ok) fiRest = {0, 0}; else if (screenJobStillCurrent()) fail(fiRest, "adsb.fi");
  }
  if (!ok && !error[0]) snprintf(error, sizeof error, T("Fontes em pausa", "Sources paused"));
  if (!screenJobStillCurrent()) return false;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  // Settings may have changed while downloading: drop results for the old area.
  const bool sameArea = snapshot->centerLat == centerLat && snapshot->centerLon == centerLon &&
                        snapshot->radiusKm == radiusKm;
  if (ok && sameArea) {
    memcpy(snapshot->aircraft, freshAircraft, sizeof(Aircraft) * count);
    snapshot->count = count;
    snapshot->lastSuccessMs = millis();
    snapshot->status = count ? FlightRadarStatus::ONLINE : FlightRadarStatus::EMPTY;
    snprintf(snapshot->message, sizeof snapshot->message, "%s", count ? T("Dados ADS-B", "ADS-B data") : T("Nenhuma aeronave na área", "No aircraft in the area"));
  } else if (!ok) {
    snapshot->status = snapshot->lastSuccessMs ? FlightRadarStatus::STALE : FlightRadarStatus::OFFLINE;
    snprintf(snapshot->message, sizeof snapshot->message, "%s", error[0] ? error : T("Falha de consulta", "Query failed"));
  }
  ++snapshot->version;
  xSemaphoreGive(radarMtx);
  // Basemap after the aircraft, so traffic shows up first.
  if (ok) maybeFetchMap(centerLat, centerLon, radiusKm, code);
  return ok;
}

bool updateFlightRadarDetails() {
  ensureState();
  if (!radarActive || !screenJobStillCurrent()) return false;
  AircraftDetails job;
  bool found = false;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  uint32_t newest = 0;
  for (uint8_t i = 0; i < DETAILS_CACHE; ++i)
    if (detailsCache[i].state == DetailsState::LOADING && detailsCache[i].requestedMs >= newest) {
      job = detailsCache[i];
      newest = job.requestedMs;
      found = true;
    }
  xSemaphoreGive(radarMtx);
  if (!found) return true;
  fetchAircraftDetails(job);
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  AircraftDetails *slot = findDetails(job.icao24, job.callsign);
  if (slot) { job.requestedMs = slot->requestedMs; *slot = job; }
  ++detailsVersion;
  xSemaphoreGive(radarMtx);
  return job.state != DetailsState::FAILED;
}

bool setFlightRadarAirportCode(const char *input) {
  ensureState();
  struct Airport { const char *code; const char *name; double lat, lon; };
  static const Airport airports[] = {
    {"CGH","Congonhas",-23.626111,-46.656389},{"SBSP","Congonhas",-23.626111,-46.656389},
    {"GRU","Guarulhos",-23.435556,-46.473056},{"SBGR","Guarulhos",-23.435556,-46.473056},
    {"VCP","Viracopos",-23.007500,-47.134444},{"SBKP","Viracopos",-23.007500,-47.134444},
    {"SDU","Santos Dumont",-22.910500,-43.163100},{"SBRJ","Santos Dumont",-22.910500,-43.163100},
    {"GIG","Galeão",-22.809999,-43.250557},{"SBGL","Galeão",-22.809999,-43.250557},
    {"BSB","Brasília",-15.869167,-47.920834},{"SBBR","Brasília",-15.869167,-47.920834},
    {"CNF","Confins",-19.633750,-43.968856},{"SBCF","Confins",-19.633750,-43.968856},
    {"CWB","Curitiba",-25.528500,-49.175800},{"SBCT","Curitiba",-25.528500,-49.175800},
    {"POA","Porto Alegre",-29.994400,-51.171400},{"SBPA","Porto Alegre",-29.994400,-51.171400},
    {"FLN","Florianópolis",-27.670300,-48.552500},{"SBFL","Florianópolis",-27.670300,-48.552500},
    {"REC","Recife",-8.126400,-34.923600},{"SBRF","Recife",-8.126400,-34.923600},
    {"SSA","Salvador",-12.908600,-38.322500},{"SBSV","Salvador",-12.908600,-38.322500},
    {"FOR","Fortaleza",-3.776300,-38.532600},{"SBFZ","Fortaleza",-3.776300,-38.532600},
    {"BEL","Belém",-1.379300,-48.476300},{"SBBE","Belém",-1.379300,-48.476300},
    {"MAO","Manaus",-3.038600,-60.049700},{"SBEG","Manaus",-3.038600,-60.049700},
    {"NAT","Natal",-5.911400,-35.247700},{"SBSG","Natal",-5.911400,-35.247700},
    {"MCZ","Maceió",-9.510800,-35.791700},{"SBMO","Maceió",-9.510800,-35.791700},
    {"JPA","João Pessoa",-7.145800,-34.948600},{"SBJP","João Pessoa",-7.145800,-34.948600},
    {"IGU","Foz do Iguaçu",-25.596200,-54.487200},{"SBFI","Foz do Iguaçu",-25.596200,-54.487200},
    {"GYN","Goiânia",-16.632000,-49.220700},{"SBGO","Goiânia",-16.632000,-49.220700}
  };
  char code[5] = {};
  size_t n = 0;
  while (input && input[n] && n < sizeof(code) - 1) {
    char c = input[n];
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    code[n] = c;
    ++n;
  }
  code[n] = '\0';
  const Airport *found = nullptr;
  for (const Airport &airport : airports) if (!strcmp(code, airport.code)) { found = &airport; break; }
  if (!found) return false;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  snprintf(snapshot->airportCode, sizeof snapshot->airportCode, "%s", code);
  snprintf(snapshot->airportName, sizeof snapshot->airportName, "%s", found->name);
  snapshot->centerLat = found->lat;
  snapshot->centerLon = found->lon;
  snapshot->count = 0;
  snapshot->lastSuccessMs = 0;
  snapshot->status = FlightRadarStatus::LOADING;
  snprintf(snapshot->message, sizeof snapshot->message, T("Consultando %s", "Checking %s"), code);
  ++snapshot->version;
  mapRetryAfterMs = 0;
  mapAreaValid = false;   // hide the old basemap until the new one is decoded
  mapVersion = mapVersion + 1;
  xSemaphoreGive(radarMtx);
  prefs.putString("radarAirport", code);
  if (radarActive && requestRefresh) requestRefresh();
  return true;
}

bool setFlightRadarRadiusKm(uint8_t radiusKm) {
  ensureState();
  if (radiusKm != 5 && radiusKm != 10 && radiusKm != 25 && radiusKm != 50) return false;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  snapshot->radiusKm = radiusKm;
  snapshot->count = 0;
  snapshot->lastSuccessMs = 0;
  snapshot->status = FlightRadarStatus::LOADING;
  ++snapshot->version;
  mapRetryAfterMs = 0;
  mapAreaValid = false;   // hide the old basemap until the new one is decoded
  mapVersion = mapVersion + 1;
  xSemaphoreGive(radarMtx);
  prefs.putUChar("radarRadiusKm", radiusKm);
  if (radarActive && requestRefresh) requestRefresh();
  return true;
}

void getFlightRadarSettings(char *code, size_t codeSize, char *name, size_t nameSize, uint8_t &radiusKm) {
  ensureState();
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  if (code) snprintf(code, codeSize, "%s", snapshot->airportCode);
  if (name) snprintf(name, nameSize, "%s", snapshot->airportName);
  radiusKm = (uint8_t)lroundf(snapshot->radiusKm);
  xSemaphoreGive(radarMtx);
}

void getFlightRadarCenter(double &lat, double &lon) {
  ensureState();
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  lat = snapshot->centerLat; lon = snapshot->centerLon;
  xSemaphoreGive(radarMtx);
}

void loadFlightRadarSettings() {
  ensureState();
  String saved = prefs.getString("radarAirport", "CGH");
  if (!setFlightRadarAirportCode(saved.c_str())) setFlightRadarAirportCode("CGH");
  uint8_t radius = prefs.getUChar("radarRadiusKm", 10);
  if (radius != 5 && radius != 10 && radius != 25 && radius != 50) radius = 10;
  snapshot->radiusKm = radius;
  mapEnabled = prefs.getBool("radarMap", true);
}

static void buildFlightRadarScreen(lv_obj_t *parent) {
  ensureState();
  lv_obj_t *screen = flightRadarView = lv_obj_create(parent);
  loadFlightRadarSettings();
  lv_obj_set_size(screen, SCR_W, SCR_H);
  lv_obj_set_pos(screen, 0, 0);
  lv_obj_set_style_bg_color(screen, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(screen, 0, 0);
  lv_obj_set_style_radius(screen, 0, 0);
  lv_obj_set_style_pad_all(screen, 0, 0);
  lv_obj_set_scrollable(screen, false);
  buildScope(screen);
  buildPanel(screen);
  addBackButton(screen);   // last: always on top
  sweepTimer = lv_timer_create(sweepTimerCb, SWEEP_PERIOD_MS, nullptr);
  lv_timer_pause(sweepTimer);
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  *uiCopy = *snapshot;
  xSemaphoreGive(radarMtx);
  renderedVersion = uiCopy->version;
  renderSnapshot(*uiCopy);
}

// UI thread, called every UI tick while the radar is the active screen.
static void updateFlightRadarScreen() {
  if (!radarActive || !flightRadarView || !uiCopy) return;
  uint32_t version, dVersion;
  xSemaphoreTake(radarMtx, portMAX_DELAY);
  version = snapshot->version;
  dVersion = detailsVersion;
  const bool changed = version != renderedVersion;
  if (changed) *uiCopy = *snapshot;   // copy only when the network task published
  xSemaphoreGive(radarMtx);
  renderMap();
  if (changed) {
    if (uiCopy->lastSuccessMs && millis() - uiCopy->lastSuccessMs > FLIGHT_RADAR_UPDATE_INTERVAL_MS * 3 &&
        uiCopy->status == FlightRadarStatus::ONLINE) uiCopy->status = FlightRadarStatus::STALE;
    updateTrails(*uiCopy);
    renderSnapshot(*uiCopy);
    renderedVersion = version;
    // The selected aircraft left the area: back to the list.
    if (selectedHex[0] && findSelected(*uiCopy) < 0 && uiCopy->lastSuccessMs) { selectedHex[0] = 0; renderPanel(*uiCopy); }
  } else {
    placeAircraft(*uiCopy);   // dead-reckoning step
    renderAge(*uiCopy);
  }
  if (dVersion != renderedDetailsVersion) {
    renderedDetailsVersion = dVersion;
    if (selectedHex[0]) renderPanel(*uiCopy);
  }
}

// Network task, while the radar is not the active screen. ADSB.lol's session is
// shared with the Airport screen: keep it while the Airport is shown.
static void radarNetRelease() {
  if (activeScreenId() != SCREEN_AIRPORT) adsbLolReleaseConnection();
}

static const NetJobDef kFlightRadarJobs[] = {
  {"flight-radar", updateFlightRadarData, true},
  {"flight-details", updateFlightRadarDetails, true},
};
const ScreenLifecycle kFlightRadarScreen = {
  SCREEN_FLIGHT_RADAR, "flight-radar", &flightRadarView, buildFlightRadarScreen, flightRadarOnEnter,
  flightRadarOnExit, updateFlightRadarScreen, nullptr, FLIGHT_RADAR_UPDATE_INTERVAL_MS,
  FLIGHT_RADAR_RETRY_INTERVAL_MS, kFlightRadarJobs, 2, radarNetRelease,
};
