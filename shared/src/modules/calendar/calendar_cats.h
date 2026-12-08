#pragma once
// Gato do fundo do Calendário (escolhido na página web, card "Calendário").
// Lógica pura: testada no computador (test_native_holidays).
#include <stdint.h>

// Os números ficam fixos (são o valor salvo em NVS): opção nova entra no fim.
enum CalendarCat : uint8_t { CAL_CAT_FRAJOLA = 0, CAL_CAT_TRICOLOR, CAL_CAT_LARANJA, CAL_CAT_CINZA,
                             CAL_CAT_RANDOM,          // opção: um gato diferente a cada abertura
                             CAL_CAT_PAIR_FRAJOLA_TRICOLOR,   // dois gatos juntos (só na P4)
                             CAL_CAT_PAIR_LARANJA_CINZA,      // idem
                             CAL_CAT_COUNT };
static constexpr uint8_t CAL_CAT_ART_COUNT = CAL_CAT_RANDOM;   // gatos sozinhos (0..3): os que o aleatório sorteia
static constexpr uint8_t CAL_CAT_MENU_MAX = CAL_CAT_COUNT;

const char *calendarCatName(uint8_t cat);        // "Frajola", ..., "Frajola + tricolor", "Laranja + cinza rajado", "Aleatório"
bool calendarCatIsPair(uint8_t cat);
// Opções da página web na ordem de exibição: os 4 gatos, os pares (se a placa tem a arte)
// e "Aleatório" por último. Devolve quantas escreveu em out (até CAL_CAT_MENU_MAX).
uint8_t calendarCatMenu(bool withPairs, uint8_t *out);
// Índice em kCalendarSprites (calendar_art.c): gatos 0..3, depois os pares 4 e 5. -1 = nenhum.
int calendarCatSprite(uint8_t cat);
// Valor salvo -> valor válido nesta placa (par numa placa sem a arte vira frajola).
uint8_t calendarCatForBoard(uint8_t cat, bool withPairs);
// Gato a mostrar ao abrir a tela: a escolha (gato ou par), ou (aleatório) um dos 4 gatos
// sorteado de rnd que não repete o anterior. rnd = qualquer número aleatório (esp_random()).
uint8_t calendarCatResolve(uint8_t setting, uint8_t previous, uint32_t rnd);
uint8_t calendarCatFromArg(const char *arg);     // texto do formulário -> gato (inválido: frajola)

// Board side (calendar_web.cpp): valor salvo em NVS ("calCat").
uint8_t calendarCat();
void setCalendarCat(uint8_t cat);
uint32_t calendarCatVersion();                   // muda quando o gato é trocado
