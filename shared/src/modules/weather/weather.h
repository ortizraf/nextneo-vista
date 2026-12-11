#pragma once
// Weather module: Open-Meteo forecast (network task) and WMO code helpers.
#include <Arduino.h>
#include "core/app_core.h"
#include "modules/weather/weather_hours.h"

// Forecast published by the network task (weatherFetch) for the Weather and Clock
// screens. Always read/written under mtx.
struct WeatherData {
  bool haveWeather = false;
  String cityName = "São Paulo";
  float temp = 0;
  int code = 0;
  // Next WX_HOURS hours, one per hour; [0] = now. Each screen picks its own step
  // (weather_hours.h): the Weather tab hour by hour, the Clock card every 3 h.
  int hourCount = 0;
  char hourLabel[WX_HOURS][6] = {{0}};
  float hourTemp[WX_HOURS] = {0};
  int hourCode[WX_HOURS] = {0};
  bool isDay = true;                  // Open-Meteo is_day for "now"
  int cloudPct = -1;                  // effective cloud cover "now" (weather_codes.h), -1 unknown
  bool hourIsDay[WX_HOURS] = {};     // filled by weatherFetch (hourCount entries)
  int hourRain[WX_HOURS] = {0};
  int humidity = 0;
  float wind = 0;
  float feels = 0;                    // apparent temperature
  float uv = -1;                      // UV index (-1 = unknown)
  char dayName[7][6] = {{0}};
  float tmax[7] = {0}, tmin[7] = {0};
  int dayRain[7] = {0};               // daily precipitation_probability_max (%)
  int dcode[7] = {0};
  uint32_t weatherVersion = 0;        // bumped on every new forecast / location
};
extern WeatherData wx;
extern SemaphoreHandle_t wxMtx;              // guards wx (not the app-wide mtx)

#include "modules/weather/weather_codes.h"

// ---- network task
bool weatherFetch();                                  // forecast for cfg.lat/lon into sh
bool weatherGeocodeFetch();                           // sh.pendingCity -> cfg.lat/lon
bool applyManualLocation(const String &input);       // "Nome @ lat,lon", no network

int currentCloudCover();                              // wx.cloudPct of the live forecast, else -1
bool cachedWeatherCode(int &code);                    // last forecast saved by the Clock screen
