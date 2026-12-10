// Native suite (computer, no board): WMO weather codes -> text / rain level.
#include <unity.h>
#include "modules/weather/weather_codes.h"
#include "modules/weather/weather_hours.h"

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
  return UNITY_END();
}
