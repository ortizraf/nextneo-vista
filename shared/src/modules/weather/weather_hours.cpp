#include "modules/weather/weather_hours.h"
#include <string.h>

int wxHourSlot(int column, int step, int count) {
  if (column < 0 || step < 1) return -1;
  const int i = column * step;
  return i < count ? i : -1;
}

int wxFirstHourIndex(JsonArrayConst times, const char *currentTime) {
  if (!currentTime || strlen(currentTime) < 13) return 0;           // "YYYY-MM-DDTHH"
  int i = 0;
  for (JsonVariantConst t : times) {
    const char *s = t.as<const char *>();
    if (s && strncmp(s, currentTime, 13) == 0) return i;
    ++i;
  }
  return 0;
}
