// Vigia da rede (core/net_watch_policy.h): quando reconectar o Wi-Fi e quando reiniciar.
#include <unity.h>
#include "core/net_watch_policy.h"

void setUp() {}
void tearDown() {}

static constexpr uint32_t MIN = 60000;

void test_task_stuck() {
  TEST_ASSERT_FALSE(netTaskStuck(1000, 1000 + NET_STUCK_MS - 1));
  TEST_ASSERT_TRUE(netTaskStuck(1000, 1000 + NET_STUCK_MS));
  TEST_ASSERT_FALSE(netTaskStuck(1001, 1000));                    // batida depois da leitura do relógio
  const uint32_t nearWrap = UINT32_MAX - 1000;                    // volta do millis() (~49 dias)
  TEST_ASSERT_FALSE(netTaskStuck(nearWrap, nearWrap + 5000));
  TEST_ASSERT_TRUE(netTaskStuck(nearWrap, nearWrap + NET_STUCK_MS));
}

// Clima parado na tela: falha a cada 1 min.
void test_weather_retries_escalate() {
  NetOutage o;
  for (uint32_t m = 0; m < 40; m++) {
    const auto a = o.onFailure(5 * MIN + m * MIN);
    TEST_ASSERT_EQUAL(m == 5 ? NetOutage::RECONNECT : m >= 20 ? NetOutage::RESTART : NetOutage::NONE, a);
  }
}

void test_success_clears() {
  NetOutage o;
  for (uint32_t m = 0; m < 19; m++) o.onFailure(m * MIN);
  o.onSuccess();
  TEST_ASSERT_EQUAL_UINT32(0, o.failures());
  TEST_ASSERT_EQUAL(NetOutage::NONE, o.onFailure(20 * MIN));
  TEST_ASSERT_EQUAL(NetOutage::NONE, o.onFailure(21 * MIN));
}

// Falhas soltas (telas sem rede entre elas) não somam horas de "queda".
void test_old_failures_are_forgotten() {
  NetOutage o;
  for (uint32_t i = 0; i < 10; i++) TEST_ASSERT_EQUAL(NetOutage::NONE, o.onFailure(i * 60 * MIN));
}

void test_few_failures_never_act() {
  NetOutage o;
  TEST_ASSERT_EQUAL(NetOutage::NONE, o.onFailure(0));
  TEST_ASSERT_EQUAL(NetOutage::NONE, o.onFailure(14 * MIN));
}

void test_survives_millis_wrap() {
  NetOutage o;
  const uint32_t t0 = UINT32_MAX - 2 * MIN;
  NetOutage::Action last = NetOutage::NONE;
  for (uint32_t m = 0; m <= 20; m++) last = o.onFailure(t0 + m * MIN);
  TEST_ASSERT_EQUAL(NetOutage::RESTART, last);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_task_stuck);
  RUN_TEST(test_weather_retries_escalate);
  RUN_TEST(test_success_clears);
  RUN_TEST(test_old_failures_are_forgotten);
  RUN_TEST(test_few_failures_never_act);
  RUN_TEST(test_survives_millis_wrap);
  return UNITY_END();
}
