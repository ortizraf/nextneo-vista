// Navegação da página web (services/web_nav): ./tools/firmware.sh shared pio test -e native
#include <unity.h>
#include <string.h>
#include "services/web_nav.h"

void setUp() {}
void tearDown() {}

void test_deny_page_goes_to_login_and_back() {
  TEST_ASSERT_TRUE(webDenyAction(true, "/log") == WebDeny::LOGIN_NEXT);
  TEST_ASSERT_TRUE(webDenyAction(true, "/") == WebDeny::LOGIN_NEXT);
}

void test_deny_form_goes_to_login_then_home() {
  TEST_ASSERT_TRUE(webDenyAction(false, "/save-calendar") == WebDeny::LOGIN_HOME);
  TEST_ASSERT_TRUE(webDenyAction(false, "/save-radar") == WebDeny::LOGIN_HOME);
}

void test_deny_javascript_call_gets_401() {
  TEST_ASSERT_TRUE(webDenyAction(false, "/photo-upload") == WebDeny::UNAUTHORIZED);   // fetch() das fotos
  TEST_ASSERT_TRUE(webDenyAction(false, "/photo-delete") == WebDeny::UNAUTHORIZED);
  TEST_ASSERT_TRUE(webDenyAction(false, nullptr) == WebDeny::UNAUTHORIZED);
}

void test_missing_address_by_session() {
  TEST_ASSERT_TRUE(webMissingAction(false, "/save-calendar") == WebMissing::TO_LOGIN);    // F5 depois de salvar
  TEST_ASSERT_TRUE(webMissingAction(true, "/save-calendar") == WebMissing::TO_HOME);
  TEST_ASSERT_TRUE(webMissingAction(true, "/save-calendar/algo") == WebMissing::TO_HOME);
  TEST_ASSERT_TRUE(webMissingAction(false, "/qualquer/coisa") == WebMissing::TO_LOGIN);
  TEST_ASSERT_TRUE(webMissingAction(true, "/v1.2/x") == WebMissing::TO_HOME);             // ponto fora do nome final
}

void test_missing_browser_assets_are_404() {
  TEST_ASSERT_TRUE(webMissingAction(true, "/favicon.ico") == WebMissing::NOT_FOUND);
  TEST_ASSERT_TRUE(webMissingAction(false, "/apple-touch-icon.png") == WebMissing::NOT_FOUND);
  TEST_ASSERT_TRUE(webMissingAction(true, "/site.webmanifest") == WebMissing::NOT_FOUND);
}

void test_notice_shown_once() {
  WebNotice n; char out[64];
  n.set("Gato do calendário salvo.", 1000);
  TEST_ASSERT_TRUE(n.take(1200, out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("Gato do calendário salvo.", out);
  TEST_ASSERT_FALSE(n.take(1300, out, sizeof out));       // F5 de novo: sem aviso
  TEST_ASSERT_EQUAL_STRING("", out);
}

void test_notice_expires() {
  WebNotice n; char out[64];
  n.set("Local salvo.", 5000);
  TEST_ASSERT_FALSE(n.take(5000 + WEB_NOTICE_MS + 1, out, sizeof out));
  TEST_ASSERT_EQUAL_STRING("", out);
  n.set("x", 0xFFFFFF00u);                                 // volta do millis()
  TEST_ASSERT_TRUE(n.take(0x00000100u, out, sizeof out));
}

void test_notice_truncates_safely() {
  WebNotice n; char out[8];
  n.set("Ajustes salvos; atualizando a previsão.", 0);
  TEST_ASSERT_TRUE(n.take(1, out, sizeof out));
  TEST_ASSERT_EQUAL_UINT32(7, strlen(out));
  n.set(nullptr, 0);
  TEST_ASSERT_FALSE(n.take(1, out, sizeof out));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_deny_page_goes_to_login_and_back);
  RUN_TEST(test_deny_form_goes_to_login_then_home);
  RUN_TEST(test_deny_javascript_call_gets_401);
  RUN_TEST(test_missing_address_by_session);
  RUN_TEST(test_missing_browser_assets_are_404);
  RUN_TEST(test_notice_shown_once);
  RUN_TEST(test_notice_expires);
  RUN_TEST(test_notice_truncates_safely);
  return UNITY_END();
}
