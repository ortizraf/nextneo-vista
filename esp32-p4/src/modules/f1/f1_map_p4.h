#pragma once
// F1 da P4: interface entre o desenho do circuito (f1_map.cpp) e a tela (f1_screen.cpp).
#include <stdint.h>
#include "modules/f1/f1_internal.h"

namespace f1map {
struct MapLabel { int x, y; const char *t; uint32_t col; };
static constexpr int MAX_LABELS = 48;

extern f1::F1Data *ui;               // cópia da thread de UI (lida pelo mapa e pela tela)
extern uint16_t *mapBuf;             // MAP_W x MAP_H RGB565 (buffer do canvas)
extern int trkN;                     // pontos do traçado (0 = ainda baixando)
extern bool showCorners;             // nomes das curvas ligados (toque no mapa)
extern MapLabel mapLabels[MAX_LABELS];
extern int mapLabelN;                // rótulos que a tela escreve por cima do mapa

void renderMap(const f1::Race *race);
const char *sessionName(int i);      // TL1 .. Corrida, no idioma atual
uint32_t teamColor(const char *id);
}  // namespace f1map
