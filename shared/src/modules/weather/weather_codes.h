#pragma once
// WMO weather codes (Open-Meteo) -> Portuguese text and rain helpers.
// Pure C++ (no Arduino): unit-tested on the computer (test/test_native_logic).

const char *weatherText(int code, bool night = false);   // night: "Céu limpo" instead of "Ensolarado"
bool isRainCode(int code);
int rainLevel(int code);   // 0 none, 1 garoa, 2 chuva, 3 chuva forte / tempestade

// ---- "Agora": the sky shown for the current hour
// High clouds (cirrus, 8-12 km) are thin: the sky stays blue through them, but Open-Meteo
// counts them fully in cloud_cover (97 % "overcast" with 96 % high, 7 % low). Effective cover:
// layers combined as independent, high clouds weighted WX_HIGH_CLOUD_WEIGHT (a full cirrus
// deck alone = 70 %, the "75 %" day sky). Percent 0-100; any layer < 0 (missing) -> the total
// as sent; total < 0 -> -1 (unknown).
static constexpr float WX_HIGH_CLOUD_WEIGHT = 0.7f;
// Effective cover -> level: < 20 clear (0), < 45 ~20 % (1), < 65 ~50 % (2), else code 3.
// Code 3 by day: below WX_OVERCAST_PCT the "75 %" photo, from it the overcast one.
static constexpr int WX_CLOUDY_PCT = 65;
static constexpr int WX_OVERCAST_PCT = 85;
int effectiveCloudCover(int total, int low, int mid, int high);
int codeFromCloudCover(int effectivePct);
// Code shown for "now" from the API code, rain (mm in the last 15 min) and cover (total as
// sent, effective as above). 0-3 follow the effective cover. Drizzle / rain (51-67) is kept
// only when the total cover is >= 60 % and it is really raining (>= 0.2 mm), else the
// effective cover decides. Fog, snow, showers, storms: as sent.
int checkCurrentCode(int code, float precipMm, int totalPct, int effectivePct);
