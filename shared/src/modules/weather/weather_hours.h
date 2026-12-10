#pragma once
// Previsão por hora (Open-Meteo, forecast_hours=24): quais horas cada tela mostra.
// Lógica pura: testada no computador (test_native_weather).
#include <ArduinoJson.h>

static constexpr int WX_HOURS = 24;          // horas guardadas em wx (de hora em hora, a partir de agora)
static constexpr int WX_TAB_HOURS = 8;       // aba "Horas" do Clima: as próximas 8 horas, uma a uma
static constexpr int WX_CLOCK_STEP = 3;      // cartão do Relógio: de 3 em 3 horas (5 colunas = 12 h)

// Índice em wx.hour* da coluna `column` mostrando de `step` em `step` horas; -1 = sem dado.
int wxHourSlot(int column, int step, int count);
// Posição da hora atual ("2026-12-10T14:15" -> o item "2026-12-10T14:00") em hourly.time;
// 0 quando não acha.
int wxFirstHourIndex(JsonArrayConst times, const char *currentTime);
