// Limite de espera no meio de uma resposta HTTP (services/http_limits.h).
#include <unity.h>
#include "services/http_limits.h"
#include <initializer_list>

void setUp() {}
void tearDown() {}

// O watchdog de tarefas (5 s, CONFIG_ESP_TASK_WDT_TIMEOUT_S) vigia a tarefa ociosa do
// núcleo 0; a espera que gira sem ceder a CPU tem de acabar antes, com folga.
static constexpr uint32_t TASK_WDT_MS = 5000;

void test_cap_stays_below_task_watchdog() {
  TEST_ASSERT_LESS_THAN_UINT32(TASK_WDT_MS - 1000, HTTP_MAX_STALL_MS + 0);
  for (uint32_t t : {9000u, 12000u, 15000u, 20000u, 60000u})
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(HTTP_MAX_STALL_MS, httpStallTimeout(t));
}

void test_short_timeouts_are_kept() {
  TEST_ASSERT_EQUAL_UINT32(1500, httpStallTimeout(1500));
  TEST_ASSERT_EQUAL_UINT32(HTTP_MAX_STALL_MS, httpStallTimeout(HTTP_MAX_STALL_MS));
  TEST_ASSERT_EQUAL_UINT32(0, httpStallTimeout(0));
}

static_assert(httpStallTimeout(15000) == HTTP_MAX_STALL_MS, "constexpr: usável em tempo de compilação");

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_cap_stays_below_task_watchdog);
  RUN_TEST(test_short_timeouts_are_kept);
  return UNITY_END();
}
