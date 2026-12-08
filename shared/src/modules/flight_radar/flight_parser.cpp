#include "modules/flight_radar/flight_parser.h"
#include <math.h>
#include <string.h>
#if __has_include(<sdkconfig.h>)
#include <sdkconfig.h>
#endif

static bool readNumber(JsonObjectConst obj, const char *key, float &value) {
  JsonVariantConst v = obj[key];
  if (v.isNull() || !v.is<float>()) return false;
  value = v.as<float>();
  return isfinite(value);
}

static bool readDouble(JsonObjectConst obj, const char *key, double &value) {
  JsonVariantConst v = obj[key];
  if (v.isNull() || !v.is<double>()) return false;
  value = v.as<double>();
  return isfinite(value);
}

static void copyTrimmed(JsonVariantConst value, char *target, size_t size) {
  target[0] = '\0';
  if (value.isNull() || !value.is<const char *>()) return;
  const char *source = value.as<const char *>();
  size_t length = strlen(source);
#if CONFIG_IDF_TARGET_ESP32P4
  // ADS-B pads unknown characters with '@' (e.g. flight "@@@@@@@@"): trim it like spaces
  auto pad = [](char c) { return c == ' ' || c == '@'; };
#else
  auto pad = [](char c) { return c == ' '; };
#endif
  while (length && pad(source[length - 1])) --length;
  while (length && pad(*source)) { ++source; --length; }
  if (length >= size) length = size - 1;
  memcpy(target, source, length);
  target[length] = '\0';
}

bool parseAdsbLolAircraftObject(JsonObjectConst obj, Aircraft &a) {
  a = Aircraft();
  double lat, lon;  // double: float loses ~1 m precision, irrelevant, but keeps API parity
  if (!readDouble(obj, "lat", lat) || !readDouble(obj, "lon", lon) ||
      lat < -90 || lat > 90 || lon < -180 || lon > 180) return false;
  copyTrimmed(obj["hex"], a.icao24, sizeof a.icao24);
  copyTrimmed(obj["flight"], a.callsign, sizeof a.callsign);
#if CONFIG_IDF_TARGET_ESP32P4
  // junk callsign (special characters left after trimming): drop it, the UI then shows
  // the registration or the hex code instead
  for (const char *c = a.callsign; *c; ++c)
    if (!((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) {
      a.callsign[0] = '\0';
      break;
    }
#endif
  copyTrimmed(obj["t"], a.type, sizeof a.type);
  copyTrimmed(obj["r"], a.registration, sizeof a.registration);
  copyTrimmed(obj["category"], a.category, sizeof a.category);
  copyTrimmed(obj["squawk"], a.squawk, sizeof a.squawk);
  a.latitude = lat;
  a.longitude = lon;
  float n;
  if (readNumber(obj, "alt_baro", n)) {
    if (n < 50) a.onGround = true;
    else { a.altitudeFeet = n; a.hasAltitude = true; }
  } else if (obj["alt_baro"].is<const char *>()) {
    if (!strcmp(obj["alt_baro"].as<const char *>(), "ground")) a.onGround = true;
  }
  if (readNumber(obj, "gs", n) && n >= 0) { a.speedKnots = n; a.hasSpeed = true; }
  if (readNumber(obj, "track", n) && n >= 0 && n <= 360) {
    a.headingDegrees = n; a.hasHeading = true;
  } else if (readNumber(obj, "true_heading", n) && n >= 0 && n <= 360) {
    a.headingDegrees = n; a.hasHeading = true;
  }
  if (readNumber(obj, "baro_rate", n) || readNumber(obj, "geom_rate", n)) {
    a.verticalRateFpm = n; a.hasVerticalRate = true;
  }
  if (readNumber(obj, "seen_pos", n) && n >= 0) {
    a.positionAgeSeconds = n; a.hasPositionAge = true;
  }
  const char *emergency = obj["emergency"] | "none";
  a.emergency = strcmp(emergency, "none") != 0 ||
                !strcmp(a.squawk, "7500") || !strcmp(a.squawk, "7600") || !strcmp(a.squawk, "7700");
  return true;
}

bool parseAdsbLolAircraft(JsonArrayConst aircraftJson, Aircraft *out, uint8_t capacity,
                          uint8_t &count) {
  count = 0;
  if (aircraftJson.isNull() || !out || !capacity) return false;
  for (JsonVariantConst item : aircraftJson) {
    if (!item.is<JsonObjectConst>()) continue;
    if (!parseAdsbLolAircraftObject(item.as<JsonObjectConst>(), out[count])) continue;
    if (++count >= capacity) break;
  }
  return true;
}
