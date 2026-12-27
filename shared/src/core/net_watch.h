#pragma once
// Vigia da rede: percebe a tarefa de rede presa ou todas as conexões falhando e recupera a
// placa (reconecta o Wi-Fi; em último caso reinicia e volta à mesma tela). Regras em
// net_watch_policy.h; explicação em docs/rede-e-watchdog.md.
#include "core/app_core.h"

void netWatchBoot();              // boot: logs why the last recovery restart happened
ScreenID netWatchResumeScreen();  // screen to reopen after a recovery restart (else SCREEN_NONE)

// ---- network task
void netWatchBeat();              // "still moving"
void netWatchHttpResult(int status);   // every httpsFetch(): > 0 = the server answered
void netWatchLink(bool up);       // about once a minute while a saved network is down; any time when up
bool netWatchTakeReconnect();     // true once when the Wi-Fi should be reconnected

// ---- UI thread
void netWatchCheckTask();         // restarts the board when the network task is stuck
