#pragma once
// Limites de espera do HTTP, sem dependências (testados em shared/test/test_native_http_limits).
#include <stddef.h>
#include <stdint.h>

// Longest wait for data in the MIDDLE of a response. Some reads inside HTTPClient spin
// without yielding until data arrives or the timeout expires (Stream::timedRead() for the
// chunk-size lines, the body copy below). Above the 5 s task watchdog (it watches core 0's
// idle task) a stalled server rebooted the board. The connect timeout and the wait for the
// response headers (HTTPClient yields there) keep the caller's value: apply this with
// http.setTimeout() only after GET()/POST() returned.
static constexpr uint32_t HTTP_MAX_STALL_MS = 3000;
constexpr uint32_t httpStallTimeout(uint32_t requestTimeoutMs) {
  return requestTimeoutMs < HTTP_MAX_STALL_MS ? requestTimeoutMs : HTTP_MAX_STALL_MS;
}

// Priority of the tasks that read the network (worker and web server, both on core 0).
// Several reads in the framework wait for data spinning, at best with yield(), which only
// hands the CPU to tasks of the same or higher priority: an HTTPS header line cut in the
// middle (Stream::timedRead(), up to the request timeout), a request or multipart line
// from a slow browser (WebServer, up to 5 s per line). At priority 1 those spins starve
// core 0's idle task and the 5 s task watchdog reboots the board. At the idle priority,
// FreeRTOS time slicing runs the idle task on every tick even while they spin; real work
// is not slowed, every other task on core 0 (Wi-Fi, lwIP, esp_hosted) already preempts them.
static constexpr unsigned NET_TASK_PRIORITY = 0;   // = tskIDLE_PRIORITY

// Body copy of an HTTPS response. The TLS socket of NetworkClientSecure is non-blocking, so
// with a known Content-Length HTTPClient::writeToStreamDataBlock() loops "read 0 bytes ->
// stream->write(buf, 0) -> delay(0)" for as long as the server sends nothing: setTimeout()
// does not end that loop and delay(0) never lets the idle task run (P4 core dumps: task
// watchdog on Radar/Airport maps and the ESPN scoreboard). The destination stream sees every
// pass, so it decides: it yields on an empty pass and stops the copy after stallMs without
// a single byte.
class HttpStallGuard {
 public:
  HttpStallGuard(uint32_t stallMs, uint32_t nowMs) : stallMs_(stallMs), lastMs_(nowMs) {}
  // One write from the copy loop (n = bytes received in that pass). True = abort the copy.
  bool onWrite(size_t n, uint32_t nowMs) {
    if (n) { lastMs_ = nowMs; return false; }
    if (nowMs - lastMs_ < stallMs_) return false;   // unsigned: survives the millis() wrap
    stalled_ = true;
    return true;
  }
  bool stalled() const { return stalled_; }

 private:
  uint32_t stallMs_, lastMs_;
  bool stalled_ = false;
};
