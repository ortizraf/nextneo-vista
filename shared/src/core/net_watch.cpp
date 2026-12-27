#include <Arduino.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_system.h>
#include "core/net_watch.h"
#include "core/net_watch_policy.h"
#include "core/screen_manager.h"
#include "services/app_log.h"

// Survives esp_restart() (the web log lives in PSRAM and is lost).
static constexpr uint32_t WATCH_MAGIC = 0x4E4E5731;   // "NNW1"
static RTC_NOINIT_ATTR uint32_t rtcMagic;
static RTC_NOINIT_ATTR uint32_t rtcScreen;
static RTC_NOINIT_ATTR uint32_t rtcOutageRestart;     // 1 = already restarted for this outage
static RTC_NOINIT_ATTR char rtcReason[80];

static ScreenID resumeScreen = SCREEN_NONE;
static volatile uint32_t lastBeat = 0;
static volatile bool beating = false;                 // set by the first beat (task running)
static NetOutage httpOutage, linkOutage;              // network task only
static bool reconnectWanted = false;                  // network task only

void netWatchBoot() {
  const bool ours = esp_reset_reason() == ESP_RST_SW && rtcMagic == WATCH_MAGIC;
  if (!ours) { rtcMagic = WATCH_MAGIC; rtcOutageRestart = 0; rtcScreen = SCREEN_NONE; rtcReason[0] = 0; return; }
  rtcReason[sizeof rtcReason - 1] = 0;
  if (rtcReason[0]) {
    Log.printf("Reinício de recuperação da rede: %s\n", rtcReason);
    if (rtcScreen < SCREEN_COUNT) resumeScreen = (ScreenID)rtcScreen;
  }
  rtcReason[0] = 0;                                   // a later, normal restart opens the menu
}

ScreenID netWatchResumeScreen() { return resumeScreen; }

static void recoveryRestart(const char *reason) {
  Log.printf("[net] ERRO: %s; reiniciando para recuperar\n", reason);
  snprintf(rtcReason, sizeof rtcReason, "%s", reason);
  rtcScreen = activeScreenId();
  delay(200);                                         // let the log reach the serial port
  esp_restart();
}

void netWatchBeat() { lastBeat = millis(); beating = true; }

static void escalate(NetOutage::Action action, const char *what) {
  if (action == NetOutage::RECONNECT) {
    Log.printf("[net] %s há mais de 5 min; reconectando o Wi-Fi\n", what);
    reconnectWanted = true;
  } else if (action == NetOutage::RESTART && !rtcOutageRestart) {
    rtcOutageRestart = 1;                             // once per outage: the internet itself may be down
    char reason[80];
    snprintf(reason, sizeof reason, "%s ha mais de 20 min", what);
    recoveryRestart(reason);
  }
}

void netWatchHttpResult(int status) {
  netWatchBeat();
  if (status > 0) {
    httpOutage.onSuccess();
    rtcOutageRestart = 0;
  } else if (WiFi.status() == WL_CONNECTED) {
    escalate(httpOutage.onFailure(millis()), "conexoes falhando");
  }
}

void netWatchLink(bool up) {
  if (up) { linkOutage.onSuccess(); return; }
  const NetOutage::Action action = linkOutage.onFailure(millis());
  if (action == NetOutage::RESTART) escalate(action, "Wi-Fi fora");   // the worker already retries the Wi-Fi
}

bool netWatchTakeReconnect() {
  const bool wanted = reconnectWanted;
  reconnectWanted = false;
  return wanted;
}

void netWatchCheckTask() {
  if (beating && netTaskStuck(lastBeat, millis())) recoveryRestart("tarefa de rede presa");
}
