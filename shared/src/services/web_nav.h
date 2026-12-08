#pragma once
// Navegação da página web (http://nextneovista.local), sem dependências: testada em
// shared/test/test_native_web.
//  * Depois de salvar um formulário, a resposta é um redirecionamento para "/" (padrão
//    Post/Redirect/Get), com o aviso guardado aqui. Antes a página voltava no endereço
//    /save-..., e F5 ou abrir esse endereço depois davam erro (rota só existe em POST).
//  * Endereço que não existe: login, se não há sessão; senão a página principal.
//  * Formulário enviado com a sessão vencida: login (e não um 401 em texto puro).
#include <stddef.h>
#include <stdint.h>

enum class WebDeny : uint8_t {
  LOGIN_NEXT,     // GET de uma página: /login?next=<ela>, volta para ela depois de entrar
  LOGIN_HOME,     // formulário (POST /save-...): /login, depois a página principal
  UNAUTHORIZED,   // chamada do JavaScript (fotos): 401, a própria página mostra o erro
};
WebDeny webDenyAction(bool isGet, const char *uri);

enum class WebMissing : uint8_t {
  NOT_FOUND,      // arquivo que o navegador pede sozinho (favicon.ico...): 404 simples
  TO_HOME,        // com sessão: página principal
  TO_LOGIN,       // sem sessão: login
};
WebMissing webMissingAction(bool loggedIn, const char *uri);

// Aviso de "salvo" entre o POST e o GET seguinte. Vale por WEB_NOTICE_MS: quem abrir a
// página bem depois não vê um aviso velho.
static constexpr uint32_t WEB_NOTICE_MS = 30000;
class WebNotice {
 public:
  void set(const char *msg, uint32_t nowMs);
  // Copia o aviso para out (vazio se não há ou se venceu) e o apaga. true = havia aviso.
  bool take(uint32_t nowMs, char *out, size_t outSize);

 private:
  char msg_[320] = "";
  uint32_t atMs_ = 0;
};
