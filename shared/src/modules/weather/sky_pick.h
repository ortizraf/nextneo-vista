#pragma once
// Which sky photo goes behind the Clock and Weather screens, from the WMO weather code and
// the sun altitude. Both boards ship the same SKY_COUNT photos (tools/sky_art.py), each at
// its own size, in this order. Pure logic: tested on the computer (test_native_weather).
//
// Cloud matrix (codes 0 / 1 / 2 / 3 = clear / ~20 % / ~50 % / overcast):
//            clear            ~20 %             ~50 %                100 %
//   day      DAY_CLEAR        DAY_MOSTLY        DAY_PARTLY           OVERCAST_DAY (~75 %: DAY_CLOUDY)
//   twilight DAWN / DUSK      DAWN / DUSK       TWILIGHT_CLOUDY      TWILIGHT_OVERCAST
//   night    NIGHT_CLEAR      NIGHT_MOSTLY      NIGHT_PARTLY         NIGHT_OVERCAST
#ifdef __cplusplus
extern "C" {
#endif
// Order = order of kSkyImages; new photos go at the end (the last one shown is kept in NVS).
enum SkyId { SKY_DAY_CLEAR, SKY_DAY_PARTLY, SKY_OVERCAST_DAY, SKY_RAIN, SKY_STORM, SKY_FOG,
             SKY_DAWN, SKY_DUSK, SKY_NIGHT_CLEAR, SKY_NIGHT_PARTLY, SKY_NIGHT_OVERCAST,
             SKY_DAY_MOSTLY, SKY_NIGHT_MOSTLY, SKY_TWILIGHT_CLOUDY, SKY_TWILIGHT_OVERCAST, SKY_DRIZZLE,
             SKY_DAY_CLOUDY, SKY_COUNT };
#ifdef __cplusplus
}

static constexpr float SKY_NIGHT_BELOW = -6.0f;   // sun altitude (deg): night below -6
static constexpr float SKY_DAY_FROM = 6.0f;       // day from +6; between them, dawn / dusk

// cloudPct: effective cover of "now" (weather_codes.h) or -1. Only used by day with code 3:
// below WX_OVERCAST_PCT the "75 %" photo (lots of cloud, small blue gaps).
int skyFor(float sunAlt, int code, int cloudPct = -1);
// Grey day photos with no twilight version: near sunset they get the amber/blue veil.
bool skyGetsTwilightVeil(int id);
#endif
