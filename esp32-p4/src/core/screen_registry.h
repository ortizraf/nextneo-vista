#pragma once
// Telas da P4, listadas em kScreenTable (core/screen_registry.cpp). Telas portadas da S3
// entram aqui uma a uma (copiar o *_screen.cpp de ../esp32-s3 e adaptar ao tamanho).
#include "app_screens.h"

extern const ScreenLifecycle kMenuScreen;
extern const ScreenLifecycle kSettingsScreen;
extern const ScreenLifecycle kClockScreen;
extern const ScreenLifecycle kWeatherScreen;
extern const ScreenLifecycle kCalendarScreen;
