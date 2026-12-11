// Native suite (computer, no board): WMO weather codes -> text / rain level.
#include <unity.h>
#include "modules/weather/weather_codes.h"
#include "modules/weather/weather_hours.h"
#include "modules/weather/sky_pick.h"

void setUp() {}
void tearDown() {}

static void test_clear_sky_depends_on_day_or_night() {
  TEST_ASSERT_EQUAL_STRING("Ensolarado", weatherText(0));
  TEST_ASSERT_EQUAL_STRING("C\xC3\xA9u limpo", weatherText(0, true));
}

static void test_known_code_groups() {
  TEST_ASSERT_EQUAL_STRING("Poucas nuvens", weatherText(1));
  TEST_ASSERT_EQUAL_STRING("Nublado", weatherText(3));
  TEST_ASSERT_EQUAL_STRING("Neblina", weatherText(45));
  TEST_ASSERT_EQUAL_STRING("Garoa", weatherText(53));
  TEST_ASSERT_EQUAL_STRING("Chuva", weatherText(63));
  TEST_ASSERT_EQUAL_STRING("Pancadas", weatherText(81));
  TEST_ASSERT_EQUAL_STRING("Tempestade", weatherText(95));
}

static void test_unknown_code_has_fallback_text() {
  TEST_ASSERT_EQUAL_STRING("Sem dados", weatherText(42));
  TEST_ASSERT_EQUAL_STRING("Sem dados", weatherText(-1));
}

static void test_is_rain_code() {
  TEST_ASSERT_TRUE(isRainCode(51));
  TEST_ASSERT_TRUE(isRainCode(65));
  TEST_ASSERT_TRUE(isRainCode(82));
  TEST_ASSERT_TRUE(isRainCode(99));
  TEST_ASSERT_FALSE(isRainCode(3));
  TEST_ASSERT_FALSE(isRainCode(71));   // snow is not rain
}

static void test_rain_level() {
  TEST_ASSERT_EQUAL(0, rainLevel(2));
  TEST_ASSERT_EQUAL(1, rainLevel(55));   // garoa
  TEST_ASSERT_EQUAL(2, rainLevel(61));   // chuva
  TEST_ASSERT_EQUAL(3, rainLevel(65));   // chuva forte
  TEST_ASSERT_EQUAL(3, rainLevel(96));   // tempestade
}

// ---- previsão por hora (weather_hours.h)
static void test_tab_shows_next_hours_one_by_one() {
  for (int c = 0; c < WX_TAB_HOURS; ++c) TEST_ASSERT_EQUAL_INT(c, wxHourSlot(c, 1, WX_HOURS));
  TEST_ASSERT_EQUAL_INT(-1, wxHourSlot(5, 1, 5));               // resposta curta: colunas além dela ficam vazias
}

static void test_clock_keeps_every_three_hours() {
  const int expect[5] = {0, 3, 6, 9, 12};                       // agora, +3h, +6h, +9h, +12h (como antes)
  for (int c = 0; c < 5; ++c) TEST_ASSERT_EQUAL_INT(expect[c], wxHourSlot(c, WX_CLOCK_STEP, WX_HOURS));
  TEST_ASSERT_EQUAL_INT(-1, wxHourSlot(4, WX_CLOCK_STEP, 12));  // 12 horas só: a 5ª coluna (índice 12) não existe
  TEST_ASSERT_EQUAL_INT(-1, wxHourSlot(-1, 1, 24));
  TEST_ASSERT_EQUAL_INT(-1, wxHourSlot(1, 0, 24));
  static_assert(WX_HOURS >= 4 * WX_CLOCK_STEP + 1, "o Relógio precisa de 12 h à frente");
  static_assert(WX_HOURS >= WX_TAB_HOURS, "a aba Horas precisa de 8 horas");
}

static void test_first_hour_is_the_current_one() {
  JsonDocument doc;
  deserializeJson(doc, R"({"time":["2026-12-10T13:00","2026-12-10T14:00","2026-12-10T15:00"]})");
  JsonArrayConst t = doc["time"];
  TEST_ASSERT_EQUAL_INT(1, wxFirstHourIndex(t, "2026-12-10T14:15"));
  TEST_ASSERT_EQUAL_INT(0, wxFirstHourIndex(t, "2026-12-10T13:59"));
  TEST_ASSERT_EQUAL_INT(0, wxFirstHourIndex(t, "2026-12-11T09:00"));   // não achou: do começo
  TEST_ASSERT_EQUAL_INT(0, wxFirstHourIndex(t, ""));
  TEST_ASSERT_EQUAL_INT(0, wxFirstHourIndex(t, nullptr));
}

// ---- fundo do céu (sky_pick.h): matriz limpo / ~20 % / ~50 % / 100 % por período
static const float DAY = 40, DAWN = 3, DUSK = -3, NIGHT = -20;

static void test_sky_cloud_matrix() {
  const int day[4] = {SKY_DAY_CLEAR, SKY_DAY_MOSTLY, SKY_DAY_PARTLY, SKY_OVERCAST_DAY};
  const int night[4] = {SKY_NIGHT_CLEAR, SKY_NIGHT_MOSTLY, SKY_NIGHT_PARTLY, SKY_NIGHT_OVERCAST};
  const int dawn[4] = {SKY_DAWN, SKY_DAWN, SKY_TWILIGHT_CLOUDY, SKY_TWILIGHT_OVERCAST};
  const int dusk[4] = {SKY_DUSK, SKY_DUSK, SKY_TWILIGHT_CLOUDY, SKY_TWILIGHT_OVERCAST};
  for (int c = 0; c < 4; ++c) {
    TEST_ASSERT_EQUAL_INT(day[c], skyFor(DAY, c));
    TEST_ASSERT_EQUAL_INT(night[c], skyFor(NIGHT, c));
    TEST_ASSERT_EQUAL_INT(dawn[c], skyFor(DAWN, c));
    TEST_ASSERT_EQUAL_INT(dusk[c], skyFor(DUSK, c));
  }
}

static void test_sky_period_limits() {
  TEST_ASSERT_EQUAL_INT(SKY_DAY_CLEAR, skyFor(6.0f, 0));       // +6 graus: já é dia
  TEST_ASSERT_EQUAL_INT(SKY_DAWN, skyFor(5.9f, 0));
  TEST_ASSERT_EQUAL_INT(SKY_DAWN, skyFor(0.0f, 0));
  TEST_ASSERT_EQUAL_INT(SKY_DUSK, skyFor(-0.1f, 0));
  TEST_ASSERT_EQUAL_INT(SKY_DUSK, skyFor(-6.0f, 0));
  TEST_ASSERT_EQUAL_INT(SKY_NIGHT_CLEAR, skyFor(-6.1f, 0));
}

static void test_sky_rain_fog_storm() {
  const int light[] = {51, 53, 55, 56, 57, 61, 80};             // garoa, chuva fraca, pancadas fracas
  for (int c : light) TEST_ASSERT_EQUAL_INT(SKY_DRIZZLE, skyFor(DAY, c));
  const int heavy[] = {63, 65, 66, 67, 81, 82};
  for (int c : heavy) TEST_ASSERT_EQUAL_INT(SKY_RAIN, skyFor(DAY, c));
  TEST_ASSERT_EQUAL_INT(SKY_DRIZZLE, skyFor(DAWN, 51));         // ao entardecer: foto do dia + véu
  TEST_ASSERT_EQUAL_INT(SKY_NIGHT_OVERCAST, skyFor(NIGHT, 51));
  TEST_ASSERT_EQUAL_INT(SKY_NIGHT_OVERCAST, skyFor(NIGHT, 65));
  TEST_ASSERT_EQUAL_INT(SKY_FOG, skyFor(DAY, 45));
  TEST_ASSERT_EQUAL_INT(SKY_NIGHT_OVERCAST, skyFor(NIGHT, 48));
  for (int c : {95, 96, 99}) { TEST_ASSERT_EQUAL_INT(SKY_STORM, skyFor(DAY, c)); TEST_ASSERT_EQUAL_INT(SKY_STORM, skyFor(NIGHT, c)); }
  TEST_ASSERT_EQUAL_INT(SKY_OVERCAST_DAY, skyFor(DAY, 73));      // neve: nublado
}

static void test_sky_twilight_veil_only_on_grey_day_photos() {
  for (int id : {SKY_OVERCAST_DAY, SKY_RAIN, SKY_FOG, SKY_DRIZZLE}) TEST_ASSERT_TRUE(skyGetsTwilightVeil(id));
  for (int id : {SKY_DAY_CLEAR, SKY_DAY_MOSTLY, SKY_DAWN, SKY_TWILIGHT_CLOUDY, SKY_TWILIGHT_OVERCAST, SKY_STORM, SKY_NIGHT_CLEAR})
    TEST_ASSERT_FALSE(skyGetsTwilightVeil(id));
  for (float a : {-30.0f, -6.0f, -1.0f, 3.0f, 30.0f})
    for (int c : {0, 1, 2, 3, 45, 51, 61, 65, 73, 80, 95}) {
      const int id = skyFor(a, c);
      TEST_ASSERT_TRUE(id >= 0 && id < SKY_COUNT);
    }
  static_assert(SKY_COUNT == 17, "tools/sky_art.py gera 17 céus (NAMES + EXTRA) nesta ordem");
}

// ---- "Agora": cobertura efetiva (nuvens altas com peso menor) e nível de nuvens
static void test_effective_cloud_cover() {
  TEST_ASSERT_EQUAL_INT(77, effectiveCloudCover(97, 7, 23, 96));   // 11/12 08:30: cirros + azul -> "75 %"
  TEST_ASSERT_EQUAL_INT(70, effectiveCloudCover(100, 0, 0, 100));  // só cirros: no máximo "75 %", nunca nublado
  TEST_ASSERT_EQUAL_INT(100, effectiveCloudCover(100, 100, 0, 0)); // nuvens baixas fecham o céu
  TEST_ASSERT_EQUAL_INT(0, effectiveCloudCover(0, 0, 0, 0));
  TEST_ASSERT_EQUAL_INT(80, effectiveCloudCover(80, -1, 10, 10));  // camada ausente: total como veio
  TEST_ASSERT_EQUAL_INT(-1, effectiveCloudCover(-1, 10, 10, 10));
}

static void test_cloud_levels() {
  const int pct[] = {0, 19, 20, 44, 45, 64, 65, 84, 85, 100};
  const int code[] = {0, 0, 1, 1, 2, 2, 3, 3, 3, 3};
  for (int i = 0; i < 10; ++i) TEST_ASSERT_EQUAL_INT(code[i], codeFromCloudCover(pct[i]));
}

static void test_check_current_code() {
  TEST_ASSERT_EQUAL_INT(3, checkCurrentCode(3, 0, 97, 77));        // nublado com cirros -> nível 3, foto 75 %
  TEST_ASSERT_EQUAL_INT(2, checkCurrentCode(3, 0, 90, 50));        // API nublado, efetivo 50 % -> parcialmente
  TEST_ASSERT_EQUAL_INT(3, checkCurrentCode(1, 0, 95, 90));        // API poucas nuvens, céu fechado -> nublado
  TEST_ASSERT_EQUAL_INT(51, checkCurrentCode(51, 0.4f, 94, 40));   // garoa real: conferida pelo total
  TEST_ASSERT_EQUAL_INT(1, checkCurrentCode(51, 0.1f, 94, 40));    // "garoa" sem chuva: pelo efetivo
  TEST_ASSERT_EQUAL_INT(0, checkCurrentCode(61, 0.5f, 30, 10));    // chuva com 30 % de nuvens: não
  TEST_ASSERT_EQUAL_INT(80, checkCurrentCode(80, 0, 10, 5));       // pancadas: como veio
  TEST_ASSERT_EQUAL_INT(45, checkCurrentCode(45, 0, 100, 100));    // neblina: como veio
  TEST_ASSERT_EQUAL_INT(3, checkCurrentCode(3, 0, -1, -1));        // sem cobertura: como veio
}

static void test_sky_cloudy_75_only_by_day() {
  TEST_ASSERT_EQUAL_INT(SKY_DAY_CLOUDY, skyFor(DAY, 3, 72));
  TEST_ASSERT_EQUAL_INT(SKY_DAY_CLOUDY, skyFor(DAY, 3, 65));
  TEST_ASSERT_EQUAL_INT(SKY_OVERCAST_DAY, skyFor(DAY, 3, 85));
  TEST_ASSERT_EQUAL_INT(SKY_OVERCAST_DAY, skyFor(DAY, 3, -1));      // só o código (cache do boot)
  TEST_ASSERT_EQUAL_INT(SKY_TWILIGHT_OVERCAST, skyFor(DAWN, 3, 72)); // nascer/pôr do sol: sem 75 %
  TEST_ASSERT_EQUAL_INT(SKY_TWILIGHT_OVERCAST, skyFor(DUSK, 3, 72));
  TEST_ASSERT_EQUAL_INT(SKY_NIGHT_OVERCAST, skyFor(NIGHT, 3, 72));   // noite: sem 75 %
  TEST_ASSERT_EQUAL_INT(SKY_OVERCAST_DAY, skyFor(DAY, 73, 70));      // neve: nublado
  TEST_ASSERT_EQUAL_INT(SKY_DAY_PARTLY, skyFor(DAY, 2, 70));         // só o código 3 usa a cobertura
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_clear_sky_depends_on_day_or_night);
  RUN_TEST(test_known_code_groups);
  RUN_TEST(test_unknown_code_has_fallback_text);
  RUN_TEST(test_is_rain_code);
  RUN_TEST(test_rain_level);
  RUN_TEST(test_tab_shows_next_hours_one_by_one);
  RUN_TEST(test_clock_keeps_every_three_hours);
  RUN_TEST(test_first_hour_is_the_current_one);
  RUN_TEST(test_sky_cloud_matrix);
  RUN_TEST(test_sky_period_limits);
  RUN_TEST(test_sky_rain_fog_storm);
  RUN_TEST(test_sky_twilight_veil_only_on_grey_day_photos);
  RUN_TEST(test_effective_cloud_cover);
  RUN_TEST(test_cloud_levels);
  RUN_TEST(test_check_current_code);
  RUN_TEST(test_sky_cloudy_75_only_by_day);
  return UNITY_END();
}
