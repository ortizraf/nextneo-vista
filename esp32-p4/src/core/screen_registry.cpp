// Telas desta placa (P4). O screen_manager compartilhado indexa por id; telas de ScreenID
// que ainda não existem aqui ficam vazias (switchScreen as ignora).
#include "core/screen_registry.h"

const ScreenLifecycle *const kScreenTable[] = {
  &kMenuScreen,
  &kSettingsScreen,
  &kClockScreen,
  &kWeatherScreen,
  &kCalendarScreen,
  &kFinanceScreen,
  &kFlightRadarScreen,
  &kAirportScreen,
  &kPhotosScreen,
  &kSkyScreen,
  &kServersScreen,
  &kF1Screen,
  &kFootballScreen,
  &kGardenScreen,
  &kArtScreen,
};
const uint8_t kScreenTableCount = sizeof(kScreenTable) / sizeof(kScreenTable[0]);
