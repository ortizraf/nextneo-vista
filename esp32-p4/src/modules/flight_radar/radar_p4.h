#pragma once
// Radar de voos (P4): estado e funções compartilhados entre flight_radar.cpp (estado,
// helpers, rede e ciclo de vida) e flight_radar_view.cpp (desenho, eventos e construção).
#include "modules/flight_radar/flight_radar.h"
#include "app_screens.h"
#include "core/screen_registry.h"
#include "modules/flight_airport/flight_airport.h"
#include "services/aircraft_data_provider.h"
#include "services/aircraft_details_provider.h"
#include "services/radar_map_provider.h"
#include "services/psram_alloc.h"
#include "services/app_log.h"
#include "modules/flight_radar/flight_projection.h"
#include <math.h>
#include "core/fonts_p4.h"
#include <esp_heap_caps.h>
#include <new>
#include <stdio.h>
#include <string.h>
#include "core/scale_p4.h"                // U, u(): layout S3 -> 1280x720

extern "C" {
extern const lv_image_dsc_t radar_icon_jet;
extern const lv_image_dsc_t radar_icon_light;
extern const lv_image_dsc_t radar_icon_heli;
}

namespace radar {
// ---------------------------------------------------------------- layout
constexpr int SCOPE_CX = 360, SCOPE_CY = 360, SCOPE_R = 333;        // u(160), u(160), u(148)
constexpr int MAP_SIZE = SCOPE_R * 2;
constexpr int PANEL_X = 725, PANEL_W = 1280 - 725 - 14;            // u(322); the panel takes the rest of the width
constexpr int ICON_PX = 64;                                          // radar_icons.c (tools/radar_icons_art.py)
constexpr uint8_t TAG_COUNT = 4;        // callsign tags drawn on the scope
constexpr uint8_t LIST_ROWS = 5;        // "nearest" rows in the side panel
constexpr uint8_t TRAIL_POINTS = 10;
constexpr uint8_t DETAILS_CACHE = 16;
constexpr bool SWEEP_ENABLED = true;
constexpr uint32_t SWEEP_PERIOD_MS = 60;  // ~16 fps, 4 deg per frame
constexpr uint32_t MAP_RETRY_MS = 60UL * 1000UL;

// ---------------------------------------------------------------- palette
constexpr uint32_t C_BG = 0x041012, C_SCOPE = 0x071D1E, C_RING = 0x2F8F80;
constexpr uint32_t C_ACCENT = 0x3EE6C8, C_TEXT = 0xE6FFF9, C_MUTED = 0x7FA8A0;
constexpr uint32_t C_PANEL = 0x0B1C1E, C_PANEL_BORDER = 0x1F4542;
constexpr uint32_t C_HOME = 0xD32F2F;
constexpr uint32_t C_SELECT = 0xFFD54A, C_GROUND = 0xF2B66D, C_ALERT = 0xFF5A5A;

constexpr uint16_t hexTo565(uint32_t c) {
  return (uint16_t)((((c >> 16) & 0xF8) << 8) | (((c >> 8) & 0xFC) << 3) | ((c & 0xFF) >> 3));
}


enum : uint8_t { RADAR_JOB_UPDATE = JOB_UPDATE, RADAR_JOB_DETAILS };   // = kFlightRadarJobs order
struct Trail { char hex[7]; uint8_t n; float lat[TRAIL_POINTS], lon[TRAIL_POINTS]; uint32_t seen; };

// ---------------------------------------------------------------- estado (definido em flight_radar.cpp)
extern SemaphoreHandle_t radarMtx;             // dados do radar (não o mtx global do app)
extern FlightRadarSnapshot *snapshot;
extern Aircraft *freshAircraft;
extern AircraftDetails *detailsCache;
extern uint32_t detailsVersion;
extern uint16_t *mapBuffer[2];
extern volatile int8_t mapFront;
extern volatile uint32_t mapVersion;
extern volatile int8_t mapShownByUi;
extern volatile bool mapAreaValid;
extern volatile bool mapFrontStreets;
extern bool mapEnabled;
extern double mapLat, mapLon;
extern float mapRadius;
extern bool mapStreets, mapAirport;
extern uint32_t mapRetryAfterMs, airportRetryAfterMs;
extern volatile bool radarActive;
extern lv_obj_t *flightRadarView;
extern void (*requestRefresh)();
extern void (*requestDetails)();
extern FlightRadarSnapshot *uiCopy;
extern Trail *trails;
extern uint32_t renderedVersion, renderedDetailsVersion;
extern uint32_t renderedMapVersion;
extern uint32_t renderedAgeSeconds;
extern char selectedHex[7];
extern lv_image_dsc_t mapDsc[2];
extern lv_obj_t *homeHalo, *homeDot;
extern bool homeVisible;
extern int homeX, homeY;
extern uint32_t homePhaseMs;
extern lv_obj_t *mapImg, *scopeFill, *sweepArc[3], *sweepLine, *trailLine, *selRing;
extern lv_obj_t *planeImg[FLIGHT_RADAR_MAX_AIRCRAFT];
extern lv_obj_t *tagLabel[TAG_COUNT];
extern lv_obj_t *ringLabel[3];
extern lv_obj_t *rangePill, *rangeText, *statusPill, *statusDot, *statusText, *mapPill, *mapText, *attribution;
extern lv_obj_t *clockLabel, *airportLabel, *countLabel;
extern lv_obj_t *listView, *listTitle, *listEmpty;
extern lv_obj_t *listRow[LIST_ROWS], *listDot[LIST_ROWS], *listCall[LIST_ROWS], *listSub[LIST_ROWS];
extern lv_obj_t *detailView, *dTitle, *dAirline, *dRoute, *dCities, *dModel, *dFooter;
extern lv_obj_t *dValue[6];
extern lv_timer_t *sweepTimer;
extern int sweepAngle;
extern lv_point_precise_t sweepPoints[2];
extern lv_point_precise_t trailPoints[TRAIL_POINTS + 1];

// ---------------------------------------------------------------- funções
void ensureState();
const char *statusName(FlightRadarStatus status);
uint32_t statusColor(FlightRadarStatus status);
uint32_t altitudeColor(const Aircraft &a);
bool typeIn(const char *type, const char *const *list, size_t n);
const lv_image_dsc_t *iconFor(const Aircraft &a);
uint32_t iconScale(const Aircraft &a);
void formatAltitude(const Aircraft &a, char *out, size_t size);
void formatKm(float km, char *out, size_t size);
int findSelected(const FlightRadarSnapshot &data);
void extrapolate(const Aircraft &a, uint32_t fetchedMs, double &lat, double &lon);
void project(double lat, double lon, const FlightRadarSnapshot &data, int &x, int &y);
bool insideScope(int x, int y, int margin = 0);
lv_obj_t *makeBox(lv_obj_t *parent, int w, int h, uint32_t bg, lv_opa_t opa, int radius);
lv_obj_t *makePill(lv_obj_t *parent, int x, int y, int w, lv_event_cb_t cb);
lv_obj_t *makeText(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color);
AircraftDetails *findDetails(const char *hex, const char *callsign);
void requestSelectedDetails(const Aircraft &a);
void renderClock();
void renderAge(const FlightRadarSnapshot &data);
void updateTrails(const FlightRadarSnapshot &data);
void placeTrail(const FlightRadarSnapshot &data, int selected, int headX, int headY);
void placeAircraft(const FlightRadarSnapshot &data);
void styleMarkers(const FlightRadarSnapshot &data);
void renderList(const FlightRadarSnapshot &data);
void renderDetails(const Aircraft &a);
void renderPanel(const FlightRadarSnapshot &data);
void renderMap();
void renderRange(const FlightRadarSnapshot &data);
void renderSnapshot(const FlightRadarSnapshot &data);
void selectHex(const char *hex);
void planeClickEvent(lv_event_t *e);
void rowClickEvent(lv_event_t *e);
void closeDetailsEvent(lv_event_t *);
void scopeClickEvent(lv_event_t *);
void manualRefreshEvent(lv_event_t *);
void rangeClickEvent(lv_event_t *);
void mapClickEvent(lv_event_t *);
void sweepTimerCb(lv_timer_t *);
void placeHome(const FlightRadarSnapshot &data);
void buildScope(lv_obj_t *screen);
void buildPanel(lv_obj_t *screen);
}  // namespace radar
