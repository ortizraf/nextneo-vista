#pragma once
// Política da troca de quadro da P4 (display_dsi.cpp), sem dependências: testada no
// computador (esp32-p4/test/test_native_p4).
//
// A cada quadro o flush pede ao DPI para mostrar o buffer de trás e espera o vsync que
// confirma a troca. Se o vsync não vem a tempo, a troca pode ainda estar pendente: copiar
// só as áreas sujas para o outro buffer deixaria os dois framebuffers diferentes (restos de
// quadro antigo = flash/listras). Então, depois de uma falha, a próxima cópia é do quadro
// INTEIRO. Se o vídeo parou de vez (muitas falhas seguidas, ~2 s sem vsync), o painel não
// volta sozinho (tela ciano): reiniciar é melhor que deixar a tela travada.
#include <stdint.h>

class FrameSwapGuard {
 public:
  enum Action : uint8_t { OK, RESYNC_FULL, RESTART };
  explicit FrameSwapGuard(uint16_t restartAfter = 20) : restartAfter_(restartAfter) {}

  // vsyncSeen: o vsync depois do pedido de troca chegou dentro do prazo.
  Action onFrame(bool vsyncSeen) {
    if (vsyncSeen) {
      const bool wasMissed = misses_ > 0;
      misses_ = 0;
      return wasMissed ? RESYNC_FULL : OK;          // 1º quadro bom depois de falhas: cópia cheia
    }
    ++total_;
    if (++misses_ >= restartAfter_) return RESTART;
    return RESYNC_FULL;
  }
  uint16_t consecutiveMisses() const { return misses_; }
  uint32_t totalMisses() const { return total_; }

 private:
  uint16_t restartAfter_;
  uint16_t misses_ = 0;
  uint32_t total_ = 0;
};
