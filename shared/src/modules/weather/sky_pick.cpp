#include "modules/weather/sky_pick.h"
#include "modules/weather/weather_codes.h"

// Light rain: drizzle (51-57), light rain (61) and light showers (80).
static bool lightRain(int c) { return (c >= 51 && c <= 57) || c == 61 || c == 80; }

int skyFor(float alt, int code, int cloudPct) {
  const bool night = alt < SKY_NIGHT_BELOW, twilight = !night && alt < SKY_DAY_FROM;
  if (code >= 95) return SKY_STORM;
  if (isRainCode(code)) return night ? SKY_NIGHT_OVERCAST : lightRain(code) ? SKY_DRIZZLE : SKY_RAIN;
  if (code == 45 || code == 48) return night ? SKY_NIGHT_OVERCAST : SKY_FOG;
  if (code == 3 && !night && !twilight && cloudPct >= 0 && cloudPct < WX_OVERCAST_PCT) return SKY_DAY_CLOUDY;   // day only
  if (code >= 3) return night ? SKY_NIGHT_OVERCAST : twilight ? SKY_TWILIGHT_OVERCAST : SKY_OVERCAST_DAY;   // also snow
  if (night) return code == 0 ? SKY_NIGHT_CLEAR : code == 1 ? SKY_NIGHT_MOSTLY : SKY_NIGHT_PARTLY;
  if (twilight) return code == 2 ? SKY_TWILIGHT_CLOUDY : alt < 0.0f ? SKY_DUSK : SKY_DAWN;
  return code == 0 ? SKY_DAY_CLEAR : code == 1 ? SKY_DAY_MOSTLY : SKY_DAY_PARTLY;
}

bool skyGetsTwilightVeil(int id) {
  return id == SKY_OVERCAST_DAY || id == SKY_RAIN || id == SKY_FOG || id == SKY_DRIZZLE;
}
