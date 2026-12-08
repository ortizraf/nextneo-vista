// Cartão da página web específico da P4 (kBoardWeb, core/web_ui.h). Por enquanto só mostra
// a placa e os recursos; ajustes de hardware (brilho, áudio...) entram aqui depois.
#include <Arduino.h>
#include <WebServer.h>
#include "core/app_core.h"
#include "core/board.h"
#include "core/web_ui.h"

static void boardCard(String &html) {
  auto yes = [](bool b) { return b ? T("sim", "yes") : T("não", "no"); };
  html += String("<div class=\"card\"><h2>") + T("Placa", "Board") + "</h2><div class=\"muted\">" +
          webEscape(kBoard.name) + " · " + kBoard.width + "x" + kBoard.height + " · " + kBoard.dpi + " dpi<br>" +
          T("Áudio: ", "Audio: ") + yes(kBoard.hasAudio) + " · TF: " + yes(kBoard.hasSdCard) + " · " +
          T("Câmera: ", "Camera: ") + yes(kBoard.hasCamera) + " · " + T("Bateria: ", "Battery: ") + yes(kBoard.hasBattery) +
          "</div></div>\n";
  const bool flip = prefs.getUChar("panelRot", 0) == 1;
  html += String(R"HTML(<form class="card" method="post" action="/save-orientation"><h2>)HTML") +
          T("Orientação da tela", "Screen orientation") + "</h2><div class=\"muted\">" +
          T("Vire a placa para mudar o lado do USB. A placa reinicia ao salvar.",
            "Turn the board over to move the USB side. The board restarts when saved.") +
          "</div><select name=\"rot\"><option value=\"0\"" + (flip ? "" : " selected") + ">" +
          T("USB à direita (padrão)", "USB on the right (default)") + "</option><option value=\"1\"" +
          (flip ? " selected" : "") + ">" + T("USB à esquerda (ponta-cabeça)", "USB on the left (upside down)") +
          "</option></select><button type=\"submit\">" + T("Salvar e reiniciar", "Save and restart") + "</button></form>\n";
}
static void boardRoutes(WebServer &server) {
  server.on("/save-orientation", HTTP_POST, [&server]() { WEB_REQUIRE_LOGIN(server)
    prefs.putUChar("panelRot", server.arg("rot").toInt() == 1 ? 1 : 0);
    server.send(200, "text/html; charset=utf-8",
      String("<meta http-equiv=refresh content='8;url=/'><script>history.replaceState(null,'','/')</script><body style='font-family:sans-serif;background:#0c1728;color:#fff;padding:30px'>") +
      T("Salvo. Reiniciando a placa...", "Saved. Restarting the board...") + "</body>");
    delay(400);
    ESP.restart();
  });
}
const WebSection kBoardWeb = {"board", boardCard, boardRoutes};
