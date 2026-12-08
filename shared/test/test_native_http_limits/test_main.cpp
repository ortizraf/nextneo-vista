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

// Corpo HTTPS: cada passada do laço de cópia chega como write(n); n = 0 é "nada chegou".
void test_guard_keeps_going_while_bytes_arrive() {
  HttpStallGuard g(3000, 1000);
  for (uint32_t t = 1000; t < 60000; t += 2500) TEST_ASSERT_FALSE(g.onWrite(1460, t));   // lento, mas chega
  TEST_ASSERT_FALSE(g.stalled());
}

void test_guard_tolerates_short_gaps() {
  HttpStallGuard g(3000, 0);
  for (uint32_t t = 0; t < 2999; t += 7) TEST_ASSERT_FALSE(g.onWrite(0, t));
  TEST_ASSERT_FALSE(g.onWrite(512, 2999));                 // chegou: o prazo recomeça
  TEST_ASSERT_FALSE(g.onWrite(0, 5998));
  TEST_ASSERT_FALSE(g.stalled());
}

void test_guard_stops_a_stalled_server() {
  HttpStallGuard g(3000, 0);
  TEST_ASSERT_FALSE(g.onWrite(4096, 100));
  TEST_ASSERT_FALSE(g.onWrite(0, 3099));
  TEST_ASSERT_TRUE(g.onWrite(0, 3100));
  TEST_ASSERT_TRUE(g.stalled());
}

void test_guard_stops_before_first_byte_too() {
  HttpStallGuard g(3000, 500);                             // cabeçalhos ok, corpo nunca vem
  TEST_ASSERT_FALSE(g.onWrite(0, 3499));
  TEST_ASSERT_TRUE(g.onWrite(0, 3500));
}

void test_guard_survives_millis_wrap() {
  const uint32_t start = 0xFFFFFF00u;                      // ~49,7 dias ligado
  HttpStallGuard g(3000, start);
  TEST_ASSERT_FALSE(g.onWrite(0, start + 2000u));          // passa por 0
  TEST_ASSERT_TRUE(g.onWrite(0, start + 3000u));
}

void test_guard_limit_is_below_watchdog() {
  HttpStallGuard g(httpStallTimeout(15000), 0);            // mapa do Radar: pedido de 15 s
  TEST_ASSERT_TRUE(g.onWrite(0, TASK_WDT_MS - 1000));
}

// worker e servidor web giram em leituras do framework; só na prioridade da tarefa ociosa
// ela continua rodando (fatia de tempo) e o watchdog não reinicia a placa.
static_assert(NET_TASK_PRIORITY == 0, "tarefas de rede na prioridade da tarefa ociosa (http_limits.h)");
static_assert(httpStallTimeout(15000) == HTTP_MAX_STALL_MS, "constexpr: usável em tempo de compilação");

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_cap_stays_below_task_watchdog);
  RUN_TEST(test_short_timeouts_are_kept);
  RUN_TEST(test_guard_keeps_going_while_bytes_arrive);
  RUN_TEST(test_guard_tolerates_short_gaps);
  RUN_TEST(test_guard_stops_a_stalled_server);
  RUN_TEST(test_guard_stops_before_first_byte_too);
  RUN_TEST(test_guard_survives_millis_wrap);
  RUN_TEST(test_guard_limit_is_below_watchdog);
  return UNITY_END();
}
