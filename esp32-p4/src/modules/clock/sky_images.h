#pragma once
#include <stdint.h>
#include <stddef.h>
#include "modules/weather/sky_pick.h"   // SkyId (same order as kSkyImages)
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { const uint8_t *data; size_t size; } SkyImage;
extern const SkyImage kSkyImages[SKY_COUNT];
#ifdef __cplusplus
}
#endif
