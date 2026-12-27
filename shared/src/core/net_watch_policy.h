#pragma once
// Quando a rede para de funcionar e o que fazer. Sem dependências: testado em
// shared/test/test_native_net_watch. Quem usa é core/net_watch.cpp.
#include <stdint.h>

// The network task has not moved for this long -> it is stuck (every blocking call it makes
// has a timeout well below this; httpsFetch() and the body copy also count as progress).
static constexpr uint32_t NET_STUCK_MS = 3UL * 60UL * 1000UL;
constexpr bool netTaskStuck(uint32_t lastBeatMs, uint32_t nowMs) {
  // signed: the task may beat (on the other core) after nowMs was read
  return (int32_t)(nowMs - lastBeatMs) >= (int32_t)NET_STUCK_MS;   // survives the millis() wrap
}

// A run of failures with no success in between: first reconnect the Wi-Fi, then ask for a
// restart. Only attempts count, so an app sitting on a screen without network never escalates.
class NetOutage {
 public:
  enum Action : uint8_t { NONE, RECONNECT, RESTART };
  static constexpr uint32_t MIN_FAILURES = 3;
  static constexpr uint32_t RECONNECT_AFTER_MS = 5UL * 60UL * 1000UL;
  static constexpr uint32_t RESTART_AFTER_MS = 20UL * 60UL * 1000UL;
  static constexpr uint32_t MAX_GAP_MS = 15UL * 60UL * 1000UL;   // older failures say nothing about now

  void onSuccess() { count_ = 0; }
  Action onFailure(uint32_t nowMs) {
    if (count_ && nowMs - lastMs_ > MAX_GAP_MS) count_ = 0;
    if (!count_) { firstMs_ = nowMs; reconnected_ = false; }
    count_++;
    lastMs_ = nowMs;
    if (count_ < MIN_FAILURES) return NONE;
    const uint32_t age = nowMs - firstMs_;
    if (age >= RESTART_AFTER_MS) return RESTART;
    if (age >= RECONNECT_AFTER_MS && !reconnected_) { reconnected_ = true; return RECONNECT; }
    return NONE;
  }
  uint32_t failures() const { return count_; }

 private:
  uint32_t count_ = 0, firstMs_ = 0, lastMs_ = 0;
  bool reconnected_ = false;
};
