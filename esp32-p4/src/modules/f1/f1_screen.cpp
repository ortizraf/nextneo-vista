// Formula 1 screen ("Fórmula 1").
//
// Pages (tabs at the top, or swipe):  Próxima  |  Pilotos  |  Equipes
//  * Próxima: next session (TL1, TL2, TL3, Sprint quali, Sprint, Quali, Race) in the device's
//    time zone + countdown, and a big drawing of the circuit with its surroundings
//    (lakes, sea, parks, big buildings from OpenStreetMap) and famous landmarks / corners.
//    Tap the left side = full weekend programme; tap the map = corner names on/off.
//  * Pilotos / Equipes: championship standings (team colour bar, points, gap).
// Automatic mode: from the chequered flag until 23:59 of that (local) day the screen shows the
// RESULT (Próxima page + podium banner on the standings, "aguardando resultado" until the API
// publishes it); at midnight it moves on to the next race. After the last race of the season
// it shows the champions. Rule: shared/src/modules/f1/f1_schedule.cpp (native tests).
//
// Data (all free, no key):
//  - Jolpica-F1 (api.jolpi.ca, Ergast successor): calendar with every session, last race
//    podium, driver / constructor standings.
//  - bacinger/f1-circuits (GitHub, MIT): track outlines, downloaded once, cached in LittleFS.
//  - OpenStreetMap / Overpass: what is around each circuit, once per circuit, cached.
// Times come in UTC and are shown with cfg.utcOffset (from Open-Meteo, i.e. from lat/lon).
#include "app_screens.h"
#include "core/screen_registry.h"
#include "modules/f1/f1_internal.h"
#include "modules/f1/f1_schedule.h"
static void f1Render();
#include "modules/photos/photos.h"
#include "services/app_log.h"
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <time.h>
#include <string.h>
#include <JPEGDEC.h>
#include <new>
#include "core/fonts_p4.h"
#include "core/scale_p4.h"                // U, u(): layout S3 -> 1280x720


#include "modules/f1/f1_map_p4.h"

using namespace f1;
using namespace f1map;

static lv_obj_t *f1View;

// ============================================================== UI: screen
static lv_obj_t *tabBtn[3], *pages[3];
static lv_obj_t *lblGp, *lblPlace, *lblRound, *lblNextKind, *f1LblDate, *lblTime, *lblCount, *lblHint;
static lv_obj_t *mapCanvas, *lists[2];
static lv_obj_t *progPanel, *progTitle, *progSub, *progBox[S_COUNT], *progDot[S_COUNT], *progRow[S_COUNT], *progDay[S_COUNT],
                *progTime[S_COUNT], *progFoot, *progRaceWx;
static lv_timer_t *progTimer;
static int f1Page = 0;
static uint32_t shownVersion = 0xFFFFFFFF, shownMapVersion = 0xFFFFFFFF;
static char shownMapCid[20] = "?";
static bool shownCorners;
static int autoPageDone = -1;                             // version for which the start f1Page was chosen

static const uint32_t C_RED = 0xE10600, C_BG = 0x0B0F17, C_TXT = 0xECF0F6, C_DIM = 0x8C97AA;

static void localTm(time_t t, struct tm &out) { const time_t l = t + cfg.utcOffset; gmtime_r(&l, &out); }
static const char *wdF1(int w) {                          // "dom" / "Sun"
  static const char *const pt[7] = {"dom", "seg", "ter", "qua", "qui", "sex", "s\xC3\xA1" "b"};
  return gLang == LANG_EN ? weekdayShort(w) : pt[w];
}

// race shown on the "next" f1Page: the race in its result day (chequered flag .. 23:59),
// otherwise the first one not finished yet
static int previewIdx = -1;                                // >= 0: browsing other circuits (arrows on the map)
static uint32_t previewMs;
static F1RacePhase phaseOf(const Race &r, time_t now) { return f1RacePhase(r.t[S_RACE], now, cfg.utcOffset); }
static const Race *resultRace(time_t now) {              // race whose result is shown today, if any
  for (int i = ui->nRaces - 1; i >= 0; --i) if (ui->races[i].t[S_RACE] && phaseOf(ui->races[i], now) == F1_RESULT_DAY) return &ui->races[i];
  return nullptr;
}
static const Race *displayRace(time_t now) {
  if (previewIdx >= 0 && previewIdx < ui->nRaces) return &ui->races[previewIdx];
  if (const Race *r = resultRace(now)) return r;
  for (int i = 0; i < ui->nRaces; ++i) if (ui->races[i].t[S_RACE] && phaseOf(ui->races[i], now) == F1_UPCOMING) return &ui->races[i];
  return nullptr;
}
static const Race *lastRace(time_t now) {
  const Race *r = nullptr;
  for (int i = 0; i < ui->nRaces; ++i) if (ui->races[i].t[S_RACE] && phaseOf(ui->races[i], now) != F1_UPCOMING) r = &ui->races[i];
  return r;
}
// results mode: from the chequered flag until 23:59 of that day (published or not yet)
static bool resultsMode(time_t now) { return resultRace(now) != nullptr; }
static bool resultPublished(const Race *r) { return r && ui->resultRound == r->round; }

static void setPage(int p) {
  f1Page = p;
  for (int i = 0; i < 3; ++i) {
    if (i == p) lv_obj_set_hidden(pages[i], false); else lv_obj_set_hidden(pages[i], true);
    lv_obj_set_style_bg_opa(tabBtn[i], i == p ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(tabBtn[i], 0), lv_color_hex(i == p ? 0xFFFFFF : C_DIM), 0);
  }
}
static void tabEvent(lv_event_t *e) { setPage((int)(intptr_t)lv_event_get_user_data(e)); }
static void gestureEvent(lv_event_t *) {
  const lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
  if (d == LV_DIR_LEFT && f1Page < 2) setPage(f1Page + 1);
  else if (d == LV_DIR_RIGHT && f1Page > 0) setPage(f1Page - 1);
}

static void fillStandings(int which, time_t now) {
  lv_obj_t *list = lists[which];
  lv_obj_clean(list);
  auto row = [&](int h) { lv_obj_t *r = lv_obj_create(list); lv_obj_set_size(r, u(456), h); lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
                          lv_obj_set_style_border_width(r, 0, 0); lv_obj_set_style_pad_all(r, 0, 0); lv_obj_set_scrollable(r, false);
                          lv_obj_set_gesture_bubble(r, true); return r; };
  // banner: podium after the chequered flag, champions at the end of the season
  const bool over = ui->nRaces && !displayRace(now);
  if ((resultsMode(now) || over) && (which == 0 ? ui->nDrivers : ui->nTeams)) {
    lv_obj_t *b = row(u(46));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1A2232), 0); lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0); lv_obj_set_style_radius(b, u(10), 0);
    lv_obj_t *bar = lv_obj_create(b); lv_obj_set_size(bar, u(4), u(34)); lv_obj_set_pos(bar, u(8), u(6));
    lv_obj_set_style_bg_color(bar, lv_color_hex(C_RED), 0); lv_obj_set_style_border_width(bar, 0, 0); lv_obj_set_style_radius(bar, u(2), 0);
    char t1[64], t2[96];
    if (over) {
      snprintf(t1, sizeof t1, T("CAMPE\xC3\x95" "ES %d", "CHAMPIONS %d"), ui->season);
      snprintf(t2, sizeof t2, "%s  \xC2\xB7  %s", ui->drivers[0].name, ui->teams[0].name);
    } else {
      const Race *rr = resultRace(now);
      const CircuitInfo *rci = rr ? circuitInfo(rr->cid) : nullptr;
      snprintf(t1, sizeof t1, T("RESULTADO  \xC2\xB7  %s", "RESULT  \xC2\xB7  %s"), rci ? gpName(rci) : rr ? rr->name : ui->resultRace);
      if (resultPublished(rr))
        snprintf(t2, sizeof t2, "1\xC2\xBA %s    2\xC2\xBA %s    3\xC2\xBA %s", ui->podium[0], ui->podium[1], ui->podium[2]);
      else snprintf(t2, sizeof t2, "%s", T("aguardando o resultado oficial...", "waiting for the official result..."));
    }
    lv_obj_t *l1 = makeLabel(b, t1, fontP4(u(14)), 0xFFD54A); lv_obj_set_pos(l1, u(20), u(4));
    lv_obj_t *l2 = makeLabel(b, t2, fontP4(u(14)), C_TXT); lv_obj_set_pos(l2, u(20), u(24));
  }
  const int n = which == 0 ? ui->nDrivers : ui->nTeams;
  if (!n) { lv_obj_t *r = row(u(40)); makeLabel(r, ui->standMs ? T("O campeonato ainda n\xC3\xA3o come\xC3\xA7ou", "The championship has not started yet") : T("carregando...", "loading..."), fontP4(u(14)), C_DIM); return; }
  const Standing *s = which == 0 ? ui->drivers : ui->teams;
  for (int i = 0; i < n; ++i) {
    lv_obj_t *r = row(u(25));
    char b[24];
    snprintf(b, sizeof b, "%d", s[i].pos);
    lv_obj_t *p = makeLabel(r, b, fontP4(u(14)), i < 3 ? 0xFFD54A : C_DIM); lv_obj_set_width(p, u(26));
    lv_obj_set_style_text_align(p, LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(p, 0, u(4));
    lv_obj_t *bar = lv_obj_create(r); lv_obj_set_size(bar, u(4), u(17)); lv_obj_set_pos(bar, u(34), u(4));
    lv_obj_set_style_bg_color(bar, lv_color_hex(teamColor(s[i].teamId)), 0); lv_obj_set_style_border_width(bar, 0, 0); lv_obj_set_style_radius(bar, u(2), 0);
    lv_obj_t *nm = makeLabel(r, s[i].name, fontP4(u(14)), C_TXT); lv_obj_set_pos(nm, u(46), u(4));
    lv_obj_set_width(nm, which == 0 ? u(160) : u(250)); lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    if (which == 0) { lv_obj_t *tm = makeLabel(r, s[i].team, fontP4(u(14)), C_DIM); lv_obj_set_pos(tm, u(212), u(4));
                      lv_obj_set_width(tm, u(130)); lv_label_set_long_mode(tm, LV_LABEL_LONG_DOT); }
    snprintf(b, sizeof b, "%g", s[i].pts);
    lv_obj_t *pt = makeLabel(r, b, fontP4(u(14)), C_TXT); lv_obj_set_width(pt, u(52));
    lv_obj_set_style_text_align(pt, LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(pt, u(344), u(4));
    if (i) { snprintf(b, sizeof b, "-%g", s[0].pts - s[i].pts);
             lv_obj_t *gp = makeLabel(r, b, fontP4(u(14)), 0x5F6B7E); lv_obj_set_width(gp, u(52));
             lv_obj_set_style_text_align(gp, LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(gp, u(400), u(4)); }
  }
}

// next session of the weekend (or the one running now)
static int nextSession(const Race *r, time_t now, bool &live) {
  live = false;
  for (int s = 0; s < S_COUNT; ++s) {
    if (!r->t[s]) continue;
    const int dur = s == S_RACE ? 7200 : 3600;
    if (now < r->t[s]) return s;
    if (now < r->t[s] + dur) { live = true; return s; }
  }
  return S_RACE;
}

static const char *shortSky(int c, bool night) {       // short sky text for the programme
  if (c == 0) return night ? T("C\xC3\xA9u limpo", "Clear sky") : T("Sol", "Sun");
  if (c == 1) return night ? T("Poucas nuvens", "Mostly clear") : T("Sol e nuvens", "Sun and clouds");
  if (c == 2) return T("Parc. nublado", "Partly cloudy");
  if (c == 3) return T("Nublado", "Overcast");
  if (c == 45 || c == 48) return T("Neblina", "Fog");
  if (c >= 51 && c <= 57) return T("Garoa", "Drizzle");
  if (c >= 61 && c <= 67) return T("Chuva", "Rain");
  if (c >= 71 && c <= 77) return T("Neve", "Snow");
  if (c >= 80 && c <= 82) return T("Pancadas", "Showers");
  if (c >= 95) return T("Trovoada", "Thunderstorm");
  return "";
}
static void closeProg() { lv_obj_set_hidden(progPanel, true); lv_timer_pause(progTimer); }
// Fills the programme overlay from `ui`. Called when it opens and again by f1Render()
// while it is open whenever new data arrives (the race forecast is fetched after the
// calendar, so it often lands a few seconds after the panel was opened).
static uint32_t progVersion = 0;
static bool fillProg() {
  if (!ui) return false;
  const time_t now = time(nullptr);
  const Race *r = displayRace(now);
  if (!r) return false;
  progVersion = ui->version;
  const CircuitInfo *ci = circuitInfo(r->cid);
  lv_label_set_text(progTitle, ci ? gpName(ci) : r->name);
  static char sub[64]; snprintf(sub, sizeof sub, T("Programa\xC3\xA7\xC3\xA3o  \xC2\xB7  seu hor\xC3\xA1rio (GMT%+d)", "Schedule  \xC2\xB7  your time (GMT%+d)"), cfg.utcOffset / 3600);
  lv_label_set_text(progSub, sub);
  bool live; const int nx = nextSession(r, now, live);
  int k = 0;
  for (int s = 0; s < S_COUNT; ++s) {
    if (!r->t[s]) continue;
    struct tm t; localTm(r->t[s], t);
    const bool past = now >= r->t[s] + (s == S_RACE ? 7200 : 3600), next = s == nx && !past;
    // colours: done = grey, next = red row, race = yellow, others = white
    const uint32_t txt = past ? 0x66728A : s == S_RACE ? 0xFFD54A : C_TXT;
    const uint32_t dot = past ? 0x4A5466 : next ? 0xFF3B30 : s == S_RACE ? 0xFFD54A : 0xC9D2E0;
    lv_obj_set_style_bg_color(progBox[k], lv_color_hex(next ? 0x3A1518 : 0x1A2232), 0);
    lv_obj_set_style_bg_opa(progBox[k], next || (k & 1) ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(progDot[k], lv_color_hex(dot), 0);
    char b[24];
    lv_label_set_text(progRow[k], sessionName(s));
    snprintf(b, sizeof b, "%s %02d/%02d", wdF1(t.tm_wday), t.tm_mday, t.tm_mon + 1); lv_label_set_text(progDay[k], b);
    if (next && live) snprintf(b, sizeof b, T("AO VIVO", "LIVE")); else snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min);
    lv_label_set_text(progTime[k], b);
    for (lv_obj_t *o : {progRow[k], progDay[k], progTime[k]}) lv_obj_set_style_text_color(o, lv_color_hex(next ? 0xFFFFFF : txt), 0);
    lv_obj_set_hidden(progBox[k], false);
    ++k;
  }
  for (; k < S_COUNT; ++k) lv_obj_set_hidden(progBox[k], true);
  // forecast only for the race of the coming GP (not in the preview of other circuits)
  if (previewIdx < 0 && ui->wxHave[S_RACE] && !strcmp(ui->wxCid, r->cid)) {
    static char w[96];
    // main race only (not the sprint): day min/max at the circuit + the sky at the start time
    snprintf(w, sizeof w, T("Previs\xC3\xA3o p/ a corrida:  m\xC3\xADn %.0f\xC2\xB0  \xC2\xB7  m\xC3\xA1x %.0f\xC2\xB0  \xC2\xB7  %s", "Race forecast:  min %.0f\xC2\xB0  \xC2\xB7  max %.0f\xC2\xB0  \xC2\xB7  %s"),
             ui->wxMin[S_RACE], ui->wxMax[S_RACE],
             shortSky(ui->wxCode[S_RACE], ui->wxNight[S_RACE]));
    lv_label_set_text(progRaceWx, w); lv_obj_set_hidden(progRaceWx, false);
  } else lv_obj_set_hidden(progRaceWx, true);
  static char foot[96];
  char len[16] = "";
  TrackHdr h;
  if (fsOk() && loadTrackHdr(r->cid, h, nullptr, 0) && h.lengthM) { snprintf(len, sizeof len, "%.3f km", h.lengthM / 1000.0f); for (char *q = len; *q; ++q) if (*q == '.') *q = ','; }
  snprintf(foot, sizeof foot, "%s%s%s, %s", len[0] ? T("Circuito ", "Circuit ") : "", len, len[0] ? "  \xC2\xB7  " : "", r->locality, ci ? countryName(ci) : r->country);
  lv_label_set_text(progFoot, foot);
  return true;
}
// ---- race result overlay (same look as the programme), shown on the result day ----
static const int RES_MAX = 24;
static lv_obj_t *resPanel, *resTitle, *resSub, *resList, *resWait, *resBox[RES_MAX], *resPos[RES_MAX], *resBar[RES_MAX],
                *resName[RES_MAX], *resGap[RES_MAX], *resPts[RES_MAX];
static lv_timer_t *resTimer;
static uint32_t resVersion = 0;
static void closeRes() { lv_obj_set_hidden(resPanel, true); lv_timer_pause(resTimer); }
static bool fillRes() {
  if (!ui) return false;
  const Race *r = resultRace(time(nullptr));
  if (!r) return false;
  resVersion = ui->version;
  const CircuitInfo *ci = circuitInfo(r->cid);
  lv_label_set_text(resTitle, ci ? gpName(ci) : r->name);
  struct tm t; localTm(r->t[S_RACE], t);
  static char sub[64];
  snprintf(sub, sizeof sub, T("Resultado da corrida  \xC2\xB7  %s %02d/%02d", "Race result  \xC2\xB7  %s %02d/%02d"), wdF1(t.tm_wday), t.tm_mday, t.tm_mon + 1);
  lv_label_set_text(resSub, sub);
  const bool have = ui->resultRound == r->round && ui->nResult > 0;
  lv_obj_set_hidden(resWait, have);
  const int n = have ? (ui->nResult < RES_MAX ? ui->nResult : RES_MAX) : 0;
  for (int k = 0; k < RES_MAX; ++k) {
    if (k >= n) { lv_obj_set_hidden(resBox[k], true); continue; }
    const ResultRow &x = ui->result[k];
    const uint32_t txt = k == 0 ? 0xFFD54A : k < 3 ? 0xFFFFFF : C_TXT;
    lv_obj_set_style_bg_color(resBox[k], lv_color_hex(k < 3 ? 0x2A2414 : 0x1A2232), 0);
    lv_obj_set_style_bg_opa(resBox[k], k < 3 || (k & 1) ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(resBar[k], lv_color_hex(teamColor(x.teamId)), 0);
    char b[12];
    snprintf(b, sizeof b, "%u", x.pos); lv_label_set_text(resPos[k], b);
    lv_label_set_text(resName[k], x.name);
    lv_label_set_text(resGap[k], x.gap);
    if (x.pts) snprintf(b, sizeof b, "+%u", x.pts); else b[0] = 0;
    lv_label_set_text(resPts[k], b);
    for (lv_obj_t *o : {resPos[k], resName[k], resGap[k]}) lv_obj_set_style_text_color(o, lv_color_hex(txt), 0);
    lv_obj_set_hidden(resBox[k], false);
  }
  return true;
}
static void openProg(lv_event_t *) {
  // on the result day (and not previewing another circuit) the left box opens the result table
  if (previewIdx < 0 && fillRes()) {
    lv_obj_scroll_to_y(resList, 0, LV_ANIM_OFF);
    lv_obj_set_hidden(resPanel, false); lv_obj_move_foreground(resPanel);
    lv_timer_reset(resTimer); lv_timer_resume(resTimer);
    return;
  }
  if (!fillProg()) return;
  lv_obj_set_hidden(progPanel, false); lv_obj_move_foreground(progPanel);
  lv_timer_reset(progTimer); lv_timer_resume(progTimer);
}
static void mapTap(lv_event_t *) { showCorners = !showCorners; }
static void previewStep(lv_event_t *e) {                 // < > : show another circuit of the calendar
  if (!ui || !ui->nRaces) return;
  const int step = (int)(intptr_t)lv_event_get_user_data(e);
  if (previewIdx < 0) {                                   // start from the race on screen
    const Race *r = displayRace(time(nullptr));
    previewIdx = r ? (int)(r - ui->races) : ui->nRaces - 1;
  }
  previewIdx = (previewIdx + step + ui->nRaces) % ui->nRaces;
  previewMs = millis();
  postScreenJob(JOB_UPDATE);                                  // download that circuit if needed
}
static lv_obj_t *styleBtn, *styleIcon[2];
static const char *kStyleName[ST_COUNT] = {"ruas", "pista"};
static void mapLong(lv_event_t *) {                         // style button: streets -> drawing -> satellite
  mapStyle = (mapStyle + 1) % ST_COUNT;
  for (int i = 0; i < 2; ++i) {
    if (i == mapStyle) lv_obj_set_hidden(styleIcon[i], false); else lv_obj_set_hidden(styleIcon[i], true);
  }
  LogV.printf("F1: mapa em modo %s\n", kStyleName[mapStyle]);
  strcpy(shownMapCid, "?");                                 // redraw now (with or without the picture)
  postScreenJob(JOB_UPDATE);                                    // download the picture for this style if needed
}

static lv_obj_t *plainBox(lv_obj_t *parent, int x, int y, int w, int h) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0); lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_scrollable(o, false); lv_obj_set_gesture_bubble(o, true);
  return o;
}

static void buildF1Screen(lv_obj_t *scr) {
  lock = xSemaphoreCreateMutex();
  f1View = lv_obj_create(scr);
  lv_obj_set_size(f1View, SCR_W, SCR_H); lv_obj_set_pos(f1View, 0, 0);
  lv_obj_set_style_radius(f1View, 0, 0); lv_obj_set_style_border_width(f1View, 0, 0); lv_obj_set_style_pad_all(f1View, 0, 0);
  lv_obj_set_style_bg_color(f1View, lv_color_hex(C_BG), 0); lv_obj_set_style_bg_opa(f1View, LV_OPA_COVER, 0);
  lv_obj_set_scrollable(f1View, false);
  lv_obj_set_hidden(f1View, true);
  lv_obj_add_event_cb(f1View, gestureEvent, LV_EVENT_GESTURE, NULL);
  // header: red slash + "FÓRMULA 1" + chequered strip
  lv_obj_t *slash = lv_obj_create(f1View); lv_obj_set_size(slash, u(6), u(22)); lv_obj_set_pos(slash, u(52), u(10));
  lv_obj_set_style_bg_color(slash, lv_color_hex(C_RED), 0); lv_obj_set_style_border_width(slash, 0, 0); lv_obj_set_style_radius(slash, u(1), 0);
  lv_obj_t *t = makeLabel(f1View, T("F\xC3\x93RMULA 1", "FORMULA 1"), fontP4(u(20)), 0xFFFFFF); lv_obj_set_pos(t, u(64), u(10));
  for (int i = 0; i < 6; ++i) for (int j = 0; j < 2; ++j) {
    lv_obj_t *q = lv_obj_create(f1View); lv_obj_set_size(q, u(5), u(5)); lv_obj_set_pos(q, u(180) + i * u(5), u(14) + j * u(5));
    lv_obj_set_style_bg_color(q, lv_color_hex((i + j) & 1 ? 0x101010 : 0xF0F0F0), 0);
    lv_obj_set_style_border_width(q, 0, 0); lv_obj_set_style_radius(q, 0, 0);
  }
  static const char *kTab[3] = {"GP", T("Pilotos", "Drivers"), T("Equipes", "Teams")};
  for (int i = 0; i < 3; ++i) {
    tabBtn[i] = lv_button_create(f1View);
    lv_obj_set_size(tabBtn[i], u(74), u(28)); lv_obj_set_pos(tabBtn[i], u(248) + i * u(76), u(7));
    lv_obj_set_style_radius(tabBtn[i], u(14), 0); lv_obj_set_style_shadow_width(tabBtn[i], 0, 0);
    lv_obj_set_style_bg_color(tabBtn[i], lv_color_hex(C_RED), 0);
    lv_obj_t *l = makeLabel(tabBtn[i], kTab[i], fontP4(u(14)), C_DIM); lv_obj_center(l);
    lv_obj_add_event_cb(tabBtn[i], tabEvent, LV_EVENT_CLICKED, (void *)(intptr_t)i);
  }
  for (int i = 0; i < 3; ++i) pages[i] = plainBox(f1View, 0, u(44), SCR_W, SCR_H - u(44));
  // f1Page 0: next session + circuit
  lv_obj_t *p = pages[0];
  lv_obj_t *left = plainBox(p, 0, 0, SCR_W - MAP_W - u(4), SCR_H - u(44));   // 5": the space left of the map
  lv_obj_set_clickable(left, true);
  lv_obj_add_event_cb(left, openProg, LV_EVENT_CLICKED, NULL);
  lblGp = makeLabel(left, "", fontP4(u(20)), C_TXT); lv_obj_set_pos(lblGp, u(12), u(8));
  lv_obj_set_width(lblGp, SCR_W - MAP_W - u(16)); lv_label_set_long_mode(lblGp, LV_LABEL_LONG_DOT);
  lblPlace = makeLabel(left, "", fontP4(u(14)), C_DIM); lv_obj_set_pos(lblPlace, u(12), u(34));
  lv_obj_set_width(lblPlace, SCR_W - MAP_W - u(16)); lv_label_set_long_mode(lblPlace, LV_LABEL_LONG_DOT);
  lblRound = makeLabel(left, "", fontP4(u(14)), 0x5F6B7E); lv_obj_set_pos(lblRound, u(12), u(52));
  lblNextKind = makeLabel(left, "", fontP4(u(14)), 0xFF5A4E); lv_obj_set_pos(lblNextKind, u(12), u(86));
  f1LblDate = makeLabel(left, "", fontP4(u(20)), C_TXT); lv_obj_set_pos(f1LblDate, u(12), u(106));
  lblTime = makeLabel(left, "", fontP4(u(48)), 0xFFFFFF); lv_obj_set_pos(lblTime, u(8), u(130));
  lblCount = makeLabel(left, "", fontP4(u(14)), 0xFFD54A); lv_obj_set_pos(lblCount, u(12), u(188));
  lblHint = makeLabel(left, T("toque: programa\xC3\xA7\xC3\xA3o >", "tap: schedule >"), fontP4(u(14)), 0x4E5A6C); lv_obj_set_pos(lblHint, u(12), u(248));
  for (lv_obj_t *o : {lblGp, lblPlace, lblRound, lblNextKind, f1LblDate, lblTime, lblCount, lblHint}) lv_obj_set_clickable(o, false);
  mapCanvas = lv_canvas_create(p);
  lv_obj_set_pos(mapCanvas, SCR_W - MAP_W - u(2), 0);
  lv_obj_set_clickable(mapCanvas, true); lv_obj_set_gesture_bubble(mapCanvas, true);
  lv_obj_add_event_cb(mapCanvas, mapTap, LV_EVENT_CLICKED, NULL);
  // map style button (top-right corner of the map): one tap = next style
  styleBtn = lv_button_create(p);
  lv_obj_set_size(styleBtn, u(32), u(32)); lv_obj_set_pos(styleBtn, SCR_W - u(40), u(6));
  lv_obj_set_style_radius(styleBtn, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_pad_all(styleBtn, 0, 0); lv_obj_set_style_shadow_width(styleBtn, 0, 0);
  lv_obj_set_style_bg_color(styleBtn, lv_color_hex(0x0A1220), 0); lv_obj_set_style_bg_opa(styleBtn, LV_OPA_70, 0);
  lv_obj_set_style_bg_color(styleBtn, lv_color_hex(C_RED), LV_STATE_PRESSED); lv_obj_set_style_bg_opa(styleBtn, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_set_style_border_color(styleBtn, lv_color_hex(0xFFFFFF), 0); lv_obj_set_style_border_opa(styleBtn, LV_OPA_30, 0);
  lv_obj_set_style_border_width(styleBtn, u(1), 0);
  lv_obj_set_ext_click_area(styleBtn, u(10));                   // easier to hit
  // drawn icons (20x20): street grid for "Ruas", a small circuit for "Desenho"
  static const lv_point_precise_t kGrid[][2] = {{{(lv_value_precise_t)(2 * U), (lv_value_precise_t)(6 * U)}, {(lv_value_precise_t)(18 * U), (lv_value_precise_t)(6 * U)}}, {{(lv_value_precise_t)(2 * U), (lv_value_precise_t)(14 * U)}, {(lv_value_precise_t)(18 * U), (lv_value_precise_t)(14 * U)}}, {{(lv_value_precise_t)(7 * U), (lv_value_precise_t)(2 * U)}, {(lv_value_precise_t)(7 * U), (lv_value_precise_t)(18 * U)}}, {{(lv_value_precise_t)(14 * U), (lv_value_precise_t)(2 * U)}, {(lv_value_precise_t)(14 * U), (lv_value_precise_t)(18 * U)}}};
  static const lv_point_precise_t kLoop[] = {{(lv_value_precise_t)(4 * U), (lv_value_precise_t)(15 * U)}, {(lv_value_precise_t)(4 * U), (lv_value_precise_t)(7 * U)}, {(lv_value_precise_t)(7 * U), (lv_value_precise_t)(4 * U)}, {(lv_value_precise_t)(11 * U), (lv_value_precise_t)(4 * U)}, {(lv_value_precise_t)(12 * U), (lv_value_precise_t)(8 * U)}, {(lv_value_precise_t)(16 * U), (lv_value_precise_t)(9 * U)}, {(lv_value_precise_t)(17 * U), (lv_value_precise_t)(13 * U)}, {(lv_value_precise_t)(14 * U), (lv_value_precise_t)(16 * U)}, {(lv_value_precise_t)(8 * U), (lv_value_precise_t)(16 * U)}, {(lv_value_precise_t)(4 * U), (lv_value_precise_t)(15 * U)}};
  for (int i = 0; i < 2; ++i) {
    styleIcon[i] = lv_obj_create(styleBtn);
    lv_obj_set_size(styleIcon[i], u(20), u(20)); lv_obj_center(styleIcon[i]);
    lv_obj_set_style_bg_opa(styleIcon[i], LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(styleIcon[i], 0, 0);
    lv_obj_set_style_pad_all(styleIcon[i], 0, 0);
    lv_obj_set_clickable(styleIcon[i], false); lv_obj_set_scrollable(styleIcon[i], false);
  }
  for (const auto &g : kGrid) {
    lv_obj_t *l = lv_line_create(styleIcon[0]); lv_line_set_points(l, g, 2);
    lv_obj_set_style_line_width(l, u(2), 0); lv_obj_set_style_line_color(l, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_line_rounded(l, true, 0);
  }
  { lv_obj_t *l = lv_line_create(styleIcon[1]); lv_line_set_points(l, kLoop, 10);
    lv_obj_set_style_line_width(l, u(3), 0); lv_obj_set_style_line_color(l, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_t *f = lv_obj_create(styleIcon[1]); lv_obj_set_size(f, u(4), u(4)); lv_obj_set_pos(f, u(2), u(9));   // red start mark
    lv_obj_set_style_bg_color(f, lv_color_hex(C_RED), 0); lv_obj_set_style_border_width(f, 0, 0); lv_obj_set_style_radius(f, u(1), 0); }
  lv_obj_set_hidden(styleIcon[1], true);
  lv_obj_add_event_cb(styleBtn, mapLong, LV_EVENT_CLICKED, NULL);
  for (int i = 0; i < 2; ++i) {                           // browse circuits: < (bottom-left of the map)  > (bottom-right)
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, u(32), u(32));
    lv_obj_set_pos(b, i ? SCR_W - u(40) : SCR_W - MAP_W + u(4), SCR_H - u(44) - u(38));
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_shadow_width(b, 0, 0); lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x0A1220), 0); lv_obj_set_style_bg_opa(b, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_RED), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b, lv_color_hex(0xFFFFFF), 0); lv_obj_set_style_border_opa(b, LV_OPA_30, 0);
    lv_obj_set_style_border_width(b, u(1), 0);
    lv_obj_set_ext_click_area(b, u(8));
    lv_obj_t *l = makeLabel(b, i ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT, fontP4(u(14)), 0xFFFFFF); lv_obj_center(l);
    lv_obj_add_event_cb(b, previewStep, LV_EVENT_CLICKED, (void *)(intptr_t)(i ? 1 : -1));
  }
  // pages 1 and 2: scrollable standings
  for (int i = 0; i < 2; ++i) {
    lists[i] = lv_obj_create(pages[i + 1]);
    lv_obj_set_pos(lists[i], (SCR_W - u(464)) / 2, u(2)); lv_obj_set_size(lists[i], u(464), SCR_H - u(50));
    lv_obj_set_style_bg_opa(lists[i], LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(lists[i], 0, 0);
    lv_obj_set_style_pad_all(lists[i], 0, 0); lv_obj_set_style_pad_row(lists[i], u(2), 0);
    lv_obj_set_flex_flow(lists[i], LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(lists[i], LV_DIR_VER);
    lv_obj_set_scrollbar_mode(lists[i], LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_gesture_bubble(lists[i], true);
  }
  // weekend programme overlay
  progPanel = lv_obj_create(f1View);
  lv_obj_set_size(progPanel, u(464), u(308)); lv_obj_align(progPanel, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(progPanel, lv_color_hex(0x10151F), 0); lv_obj_set_style_bg_opa(progPanel, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(progPanel, lv_color_hex(0x2C3850), 0); lv_obj_set_style_border_width(progPanel, u(1), 0);
  lv_obj_set_style_radius(progPanel, u(16), 0); lv_obj_set_style_pad_all(progPanel, 0, 0);
  lv_obj_set_scrollable(progPanel, false);
  lv_obj_set_clickable(progPanel, true);
  lv_obj_add_event_cb(progPanel, [](lv_event_t *) { closeProg(); }, LV_EVENT_CLICKED, NULL);
  { lv_obj_t *bar = lv_obj_create(progPanel);              // red accent on the left of the title
    lv_obj_set_size(bar, u(4), u(20)); lv_obj_set_pos(bar, u(16), u(12));
    lv_obj_set_style_bg_color(bar, lv_color_hex(C_RED), 0); lv_obj_set_style_border_width(bar, 0, 0); lv_obj_set_style_radius(bar, u(2), 0); }
  progTitle = makeLabel(progPanel, "", fontP4(u(20)), 0xFFFFFF); lv_obj_set_pos(progTitle, u(26), u(10));
  progSub = makeLabel(progPanel, "", fontP4(u(14)), C_DIM); lv_obj_set_pos(progSub, u(26), u(34));
  { lv_obj_t *sep = lv_obj_create(progPanel);
    lv_obj_set_size(sep, u(432), u(1)); lv_obj_set_pos(sep, u(16), u(56));
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x2C3850), 0); lv_obj_set_style_border_width(sep, 0, 0); lv_obj_set_style_radius(sep, 0, 0); }
  // table: dot | session | day | time  (one font, fixed columns)
  for (int i = 0; i < S_COUNT; ++i) {
    progBox[i] = lv_obj_create(progPanel);
    lv_obj_set_size(progBox[i], u(440), u(26)); lv_obj_set_pos(progBox[i], u(12), u(62) + i * u(27));
    lv_obj_set_style_radius(progBox[i], u(6), 0); lv_obj_set_style_border_width(progBox[i], 0, 0); lv_obj_set_style_pad_all(progBox[i], 0, 0);
    lv_obj_set_scrollable(progBox[i], false); lv_obj_set_clickable(progBox[i], false);
    progDot[i] = lv_obj_create(progBox[i]);
    lv_obj_set_size(progDot[i], u(10), u(10)); lv_obj_set_pos(progDot[i], u(10), u(8));
    lv_obj_set_style_radius(progDot[i], LV_RADIUS_CIRCLE, 0); lv_obj_set_style_border_width(progDot[i], 0, 0);
    progRow[i] = makeLabel(progBox[i], "", fontP4(u(20)), C_TXT); lv_obj_set_pos(progRow[i], u(30), u(2));
    progDay[i] = makeLabel(progBox[i], "", fontP4(u(20)), C_TXT); lv_obj_set_pos(progDay[i], u(226), u(2));
    progTime[i] = makeLabel(progBox[i], "", fontP4(u(20)), C_TXT);
    lv_obj_set_width(progTime[i], u(90)); lv_obj_set_style_text_align(progTime[i], LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(progTime[i], u(340), u(2));
  }
  progRaceWx = makeLabel(progPanel, "", fontP4(u(14)), 0xFFD54A); lv_obj_set_pos(progRaceWx, u(26), u(256));
  progFoot = makeLabel(progPanel, "", fontP4(u(14)), C_DIM); lv_obj_set_pos(progFoot, u(26), u(280));
  lv_obj_set_hidden(progPanel, true);
  progTimer = lv_timer_create([](lv_timer_t *) { closeProg(); }, 20000, NULL);
  lv_timer_pause(progTimer);

  // race result overlay: same frame as the programme, scrollable list of every driver
  resPanel = lv_obj_create(f1View);
  lv_obj_set_size(resPanel, u(464), u(308)); lv_obj_align(resPanel, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(resPanel, lv_color_hex(0x10151F), 0); lv_obj_set_style_bg_opa(resPanel, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(resPanel, lv_color_hex(0x2C3850), 0); lv_obj_set_style_border_width(resPanel, u(1), 0);
  lv_obj_set_style_radius(resPanel, u(16), 0); lv_obj_set_style_pad_all(resPanel, 0, 0);
  lv_obj_set_scrollable(resPanel, false); lv_obj_set_clickable(resPanel, true);
  lv_obj_add_event_cb(resPanel, [](lv_event_t *) { closeRes(); }, LV_EVENT_CLICKED, NULL);
  { lv_obj_t *bar = lv_obj_create(resPanel);
    lv_obj_set_size(bar, u(4), u(40)); lv_obj_set_pos(bar, u(16), u(12));
    lv_obj_set_style_bg_color(bar, lv_color_hex(0xFF3B30), 0); lv_obj_set_style_border_width(bar, 0, 0); lv_obj_set_style_radius(bar, u(2), 0);
    lv_obj_set_clickable(bar, false); }
  resTitle = makeLabel(resPanel, "", fontP4(u(20)), 0xFFFFFF); lv_obj_set_pos(resTitle, u(26), u(10));
  resSub = makeLabel(resPanel, "", fontP4(u(14)), C_DIM); lv_obj_set_pos(resSub, u(26), u(34));
  { lv_obj_t *sep = lv_obj_create(resPanel);
    lv_obj_set_size(sep, u(440), u(1)); lv_obj_set_pos(sep, u(12), u(56));
    lv_obj_set_style_bg_color(sep, lv_color_hex(0x2C3850), 0); lv_obj_set_style_border_width(sep, 0, 0);
    lv_obj_set_clickable(sep, false); }
  resWait = makeLabel(resPanel, T("aguardando o resultado oficial...", "waiting for the official result..."), fontP4(u(20)), C_DIM);
  lv_obj_set_pos(resWait, u(26), u(80));
  resList = lv_obj_create(resPanel);
  lv_obj_set_size(resList, u(444), u(240)); lv_obj_set_pos(resList, u(10), u(62));
  lv_obj_set_style_bg_opa(resList, LV_OPA_TRANSP, 0); lv_obj_set_style_border_width(resList, 0, 0);
  lv_obj_set_style_pad_all(resList, 0, 0); lv_obj_set_style_radius(resList, 0, 0);
  lv_obj_set_scroll_dir(resList, LV_DIR_VER); lv_obj_set_scrollbar_mode(resList, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_add_event_cb(resList, [](lv_event_t *) { closeRes(); }, LV_EVENT_CLICKED, NULL);   // a tap (not a drag) closes
  lv_obj_add_event_cb(resList, [](lv_event_t *) { lv_timer_reset(resTimer); }, LV_EVENT_SCROLL, NULL);
  for (int i = 0; i < RES_MAX; ++i) {
    resBox[i] = lv_obj_create(resList);
    lv_obj_set_size(resBox[i], u(436), u(26)); lv_obj_set_pos(resBox[i], u(2), i * u(27));
    lv_obj_set_style_radius(resBox[i], u(6), 0); lv_obj_set_style_border_width(resBox[i], 0, 0); lv_obj_set_style_pad_all(resBox[i], 0, 0);
    lv_obj_set_scrollable(resBox[i], false); lv_obj_set_clickable(resBox[i], false);
    lv_obj_add_flag(resBox[i], LV_OBJ_FLAG_EVENT_BUBBLE);
    resPos[i] = makeLabel(resBox[i], "", fontP4(u(20)), C_TXT);
    lv_obj_set_width(resPos[i], u(26)); lv_obj_set_style_text_align(resPos[i], LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(resPos[i], u(4), u(2));
    resBar[i] = lv_obj_create(resBox[i]);
    lv_obj_set_size(resBar[i], u(4), u(16)); lv_obj_set_pos(resBar[i], u(38), u(5));
    lv_obj_set_style_border_width(resBar[i], 0, 0); lv_obj_set_style_radius(resBar[i], u(2), 0); lv_obj_set_clickable(resBar[i], false);
    resName[i] = makeLabel(resBox[i], "", fontP4(u(20)), C_TXT); lv_obj_set_pos(resName[i], u(50), u(2));
    resGap[i] = makeLabel(resBox[i], "", fontP4(u(20)), C_TXT);
    lv_obj_set_width(resGap[i], u(130)); lv_obj_set_style_text_align(resGap[i], LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(resGap[i], u(246), u(2));
    resPts[i] = makeLabel(resBox[i], "", fontP4(u(14)), 0x8FD18F);
    lv_obj_set_width(resPts[i], u(46)); lv_obj_set_style_text_align(resPts[i], LV_TEXT_ALIGN_RIGHT, 0); lv_obj_set_pos(resPts[i], u(382), u(5));
  }
  lv_obj_set_hidden(resPanel, true);
  resTimer = lv_timer_create([](lv_timer_t *) { closeRes(); }, 45000, NULL);
  lv_timer_pause(resTimer);
  addBackButton(f1View);
  setPage(0);
}

static void f1OnEnter() {
  if (!ui) ui = (F1Data *)heap_caps_calloc(1, sizeof(F1Data), MALLOC_CAP_SPIRAM);
  if (!shared) shared = (F1Data *)heap_caps_calloc(1, sizeof(F1Data), MALLOC_CAP_SPIRAM);
  if (!mapBuf) {
    mapBuf = (uint16_t *)heap_caps_malloc(MAP_W * MAP_H * 2, MALLOC_CAP_SPIRAM);
    if (mapBuf) lv_canvas_set_buffer(mapCanvas, mapBuf, MAP_W, MAP_H, LV_COLOR_FORMAT_RGB565);
  }
  // Kept between visits (redrawn only when their data changes): the circuit map in mapBuf
  // (shownMapCid / shownMapVersion) and the standings tables (shownVersion). ~700 ms saved.
  // The start page (next race / results) is chosen again on every visit.
  autoPageDone = -1;
  f1Render();
}
static void f1OnExit() { closeProg(); previewIdx = -1; }

static void countdown(char *b, size_t n, long s) {
  if (s <= 0) { snprintf(b, n, T("agora", "now")); return; }
  const long d = s / 86400, h = s % 86400 / 3600, m = s % 3600 / 60;
  if (d) snprintf(b, n, T("em %ldd %02ldh %02ldmin", "in %ldd %02ldh %02ldmin"), d, h, m);
  else if (h) snprintf(b, n, T("em %ldh %02ldmin", "in %ldh %02ldmin"), h, m);
  else snprintf(b, n, T("em %ldmin %02lds", "in %ldmin %02lds"), m, s % 60);
}

// A style change re-lays out and redraws the label (and its parent) even with the same
// font: only touch it when it really changes (this tick runs every 500 ms).
static void setFontIfChanged(lv_obj_t *o, const lv_font_t *f) {
  if (lv_obj_get_style_text_font(o, LV_PART_MAIN) != f) lv_obj_set_style_text_font(o, f, 0);
}

// UI tick (500 ms while shown)
static void f1Render() {
  if (!ui || !shared || !f1View || lv_obj_is_hidden(f1View)) return;
  if (xSemaphoreTake(lock, 0) == pdTRUE) {
    if (shared->version != ui->version) memcpy(ui, shared, sizeof *ui);
    xSemaphoreGive(lock);
  }
  const time_t now = time(nullptr);
  if (now < 1700000000) return;
  // mode = race in its result day (+ published?) / season over: changes with the clock too
  static int shownMode = -2;
  const Race *rrMode = resultRace(now);
  setLabelIfChanged(lblHint, rrMode && previewIdx < 0 ? T("toque: resultado >", "tap: result >") : T("toque: programa\xC3\xA7\xC3\xA3o >", "tap: schedule >"));
  const int mode = rrMode ? rrMode->round * 2 + resultPublished(rrMode) : (ui->nRaces && !displayRace(now)) ? -1 : 0;
  const bool modeChanged = mode != shownMode;
  shownMode = mode;
  const bool fresh = ui->version != shownVersion || modeChanged;
  if (fresh) {
    shownVersion = ui->version;
    fillStandings(0, now); fillStandings(1, now);
  }
  if (ui->version && ((int)ui->version != autoPageDone || modeChanged)) {   // start f1Page: results / champions
    autoPageDone = ui->version;
    setPage(ui->nRaces && !displayRace(now) ? 1 : 0);    // result day stays on page 0: tap the box for the race table
  }
  // programme open while new data (e.g. the race forecast) arrived: refresh it in place
  if (progPanel && !lv_obj_is_hidden(progPanel) && ui->version != progVersion) fillProg();
  if (resPanel && !lv_obj_is_hidden(resPanel) && ui->version != resVersion) fillRes();
  if (previewIdx >= 0 && millis() - previewMs > 120000UL) previewIdx = -1;   // back to the real next race
  const Race *r = displayRace(now);
  const Race *mapRace = r ? r : lastRace(now);
  // f1Page 0 texts
  char b[64];
  if (!ui->nRaces) {
    setLabelIfChanged(lblGp, T("F\xC3\xB3rmula 1", "Formula 1"));
    char m[96]; snprintf(m, sizeof m, T("carregando calend\xC3\xA1rio...%s%s", "loading calendar...%s%s"), netMsg[0] ? "\n" : "", netMsg);
    setLabelIfChanged(lblPlace, ui->schedMs ? "" : m);
  } else if (!r) {                                       // season over
    snprintf(b, sizeof b, T("Temporada %d encerrada", "Season %d over"), ui->season); setLabelIfChanged(lblGp, b);
    setLabelIfChanged(lblPlace, T("Campe\xC3\xA3o de pilotos:", "Drivers' champion:"));
    setLabelIfChanged(lblRound, "");
    setLabelIfChanged(lblNextKind, "");
    setLabelIfChanged(f1LblDate, ui->nDrivers ? ui->drivers[0].name : "");
    setLabelIfChanged(lblTime, "");
    snprintf(b, sizeof b, "%s", ui->nTeams ? ui->teams[0].name : ""); setLabelIfChanged(lblCount, b);
  } else {
    const CircuitInfo *ci = circuitInfo(r->cid);
    setLabelIfChanged(lblGp, ci ? gpName(ci) : r->name);
    snprintf(b, sizeof b, "%s  \xC2\xB7  %s", r->locality, ci ? countryName(ci) : r->country); setLabelIfChanged(lblPlace, b);
    snprintf(b, sizeof b, T("Rodada %d de %d", "Round %d of %d"), r->round, ui->nRaces); setLabelIfChanged(lblRound, b);
    if (previewIdx < 0 && phaseOf(*r, now) == F1_RESULT_DAY) {   // chequered flag .. 23:59: the result
      setLabelIfChanged(lblNextKind, T("RESULTADO  \xC2\xB7  Corrida", "RESULT  \xC2\xB7  Race"));
      struct tm t; localTm(r->t[S_RACE], t);
      snprintf(b, sizeof b, "%s %02d/%02d", wdF1(t.tm_wday), t.tm_mday, t.tm_mon + 1); setLabelIfChanged(f1LblDate, b);
      setFontIfChanged(lblTime, fontP4(u(20)));            // name, not a clock: smaller font
      if (resultPublished(r)) {
        snprintf(b, sizeof b, "1\xC2\xBA %s", ui->podium[0]); setLabelIfChanged(lblTime, b);
        snprintf(b, sizeof b, "2\xC2\xBA %s  \xC2\xB7  3\xC2\xBA %s", ui->podium[1], ui->podium[2]); setLabelIfChanged(lblCount, b);
      } else {
        setLabelIfChanged(lblTime, T("Encerrada", "Finished"));
        setLabelIfChanged(lblCount, T("aguardando o resultado oficial...", "waiting for the official result..."));
      }
    } else {
    setFontIfChanged(lblTime, fontP4(u(48)));
    bool live; const int s = nextSession(r, now, live);
    snprintf(b, sizeof b, "%s  \xC2\xB7  %s", previewIdx >= 0 ? T("PR\xC3\x89VIA", "PREVIEW") : live ? T("AO VIVO", "LIVE") : T("PR\xC3\x93XIMA", "NEXT"), sessionName(s));
    setLabelIfChanged(lblNextKind, b);
    struct tm t; localTm(r->t[s], t);
    snprintf(b, sizeof b, "%s %02d/%02d", wdF1(t.tm_wday), t.tm_mday, t.tm_mon + 1); setLabelIfChanged(f1LblDate, b);
    snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min); setLabelIfChanged(lblTime, b);
    if (live) snprintf(b, sizeof b, T("come\xC3\xA7ou h\xC3\xA1 %ld min", "started %ld min ago"), (long)(now - r->t[s]) / 60);
    else if (previewIdx >= 0 && r->t[s] <= now) b[0] = 0;          // preview of a race already run: no countdown
    else countdown(b, sizeof b, (long)(r->t[s] - now));
    setLabelIfChanged(lblCount, b);
    }
  }
  // circuit drawing: on a new circuit, new files from the network task, or corners toggled
  if (mapRace) {
    xSemaphoreTake(lock, portMAX_DELAY); copyStr(mapRace->cid, mapWanted, sizeof mapWanted); xSemaphoreGive(lock);
  }
  if (mapBuf && (strcmp(shownMapCid, mapRace ? mapRace->cid : "") || shownMapVersion != mapVersion || shownCorners != showCorners)) {
    copyStr(mapRace ? mapRace->cid : "", shownMapCid, sizeof shownMapCid);
    shownMapVersion = mapVersion; shownCorners = showCorners;
    const uint32_t t0 = millis();
    renderMap(mapRace);
    lv_layer_t layer; lv_canvas_init_layer(mapCanvas, &layer);
    lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld); ld.font = fontP4(u(14));
    for (int i = 0; i < mapLabelN; ++i) {
      ld.color = lv_color_hex(mapLabels[i].col); ld.text = mapLabels[i].t;
      lv_area_t a = {mapLabels[i].x, mapLabels[i].y, mapLabels[i].x + u(120), mapLabels[i].y + u(18)};
      lv_draw_label(&layer, &ld, &a);
    }
    if (!trkN) {
      ld.color = lv_color_hex(0x5F6B7E); ld.align = LV_TEXT_ALIGN_CENTER;
      ld.text = mapRace ? T("baixando o tra\xC3\xA7" "ado...", "downloading the track...") : "";
      lv_area_t a = {0, MAP_H / 2 - u(9), MAP_W, MAP_H / 2 + u(9)}; lv_draw_label(&layer, &ld, &a);
    }
    lv_canvas_finish_layer(mapCanvas, &layer);
    lv_obj_invalidate(mapCanvas);
    LogV.printf("F1: mapa %s desenhado em %lums\n", shownMapCid, (unsigned long)(millis() - t0));
  }
}

static const NetJobDef kF1Jobs[] = {{"f1", f1Fetch, true}};
const ScreenLifecycle kF1Screen = {
  SCREEN_F1, "f1", &f1View, buildF1Screen, f1OnEnter, f1OnExit, f1Render,
  nullptr, F1_UPDATE_INTERVAL_MS, F1_RETRY_INTERVAL_MS, kF1Jobs, 1, nullptr,
};
