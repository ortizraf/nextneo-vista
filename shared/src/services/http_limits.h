#pragma once
// Limites de espera do HTTP, sem dependências (testados em shared/test/test_native_http_limits).
#include <stdint.h>

// Longest wait for data in the MIDDLE of a response. HTTPClient reads a body with a known
// Content-Length through Stream::timedRead(), which spins without yielding until a byte
// arrives or this timeout expires. Above the 5 s task watchdog (it watches core 0's idle
// task), a stalled server rebooted the board (P4 core dump, Radar map: 15 s timeout). The
// connect timeout and the wait for the response headers (HTTPClient yields there) keep the
// caller's value: apply this with http.setTimeout() only after GET()/POST() returned.
static constexpr uint32_t HTTP_MAX_STALL_MS = 3000;
constexpr uint32_t httpStallTimeout(uint32_t requestTimeoutMs) {
  return requestTimeoutMs < HTTP_MAX_STALL_MS ? requestTimeoutMs : HTTP_MAX_STALL_MS;
}
