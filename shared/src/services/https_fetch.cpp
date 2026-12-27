#include "services/app_log.h"
#include "services/https_fetch.h"
#include "core/net_watch.h"
#include <HTTPClient.h>
#if CONFIG_IDF_TARGET_ESP32P4
#include <miniz.h>
#include "services/gzip_header.h"

// P4 only: responses are requested gzip-compressed (JSON shrinks 5-10x: ADSB.lol, Open-Meteo,
// ESPN...) and inflated with the deflate decoder in ROM. The S3 keeps "identity": it has no
// spare internal RAM/CPU budget for this.
static constexpr bool kGzip = true;

// Inflates a gzip member in `body` (in place, via PSRAM). Returns false on a bad stream.
static bool gunzipBody(PsramBuffer &body) {
  const uint8_t *g = body.data();
  const size_t n = body.length();
  GzipMember m;
  if (!gzipParse(g, n, m, 8u * 1024 * 1024)) return false;
  const size_t pos = m.deflatePos, outLen = m.isize;
  uint8_t *out = (uint8_t *)psramMalloc(outLen + 1);
  tinfl_decompressor *d = (tinfl_decompressor *)psramMalloc(sizeof(tinfl_decompressor));   // ~11 KB: not on the stack
  bool ok = false;
  if (out && d) {
    // Inflate straight from the body in 8 KB input blocks, yielding between blocks: one
    // burst of hundreds of KB of PSRAM traffic starves the DPI refresh (screen goes cyan).
    tinfl_init(d);
    const uint8_t *in = g + pos;
    size_t inLeft = m.deflateLen, done = 0;
    tinfl_status st = TINFL_STATUS_NEEDS_MORE_INPUT;
    while (st > TINFL_STATUS_DONE) {
      size_t inBytes = inLeft < 8192 ? inLeft : 8192, outBytes = outLen - done;
      st = tinfl_decompress(d, in, &inBytes, out, out + done, &outBytes,
                            TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF | (inLeft > inBytes ? TINFL_FLAG_HAS_MORE_INPUT : 0));
      in += inBytes; inLeft -= inBytes; done += outBytes;
      if (st == TINFL_STATUS_NEEDS_MORE_INPUT && !inLeft) break;
      vTaskDelay(1);
    }
    if (st == TINFL_STATUS_DONE && done == outLen) { body.adopt(out, outLen, outLen); out = nullptr; ok = true; }
  }
  heap_caps_free(out); heap_caps_free(d);
  return ok;
}
#else
static constexpr bool kGzip = false;
#endif

// Destination of the body copy: forwards to the buffer, yields on the passes that received
// nothing and ends the copy after a stall (HttpStallGuard, http_limits.h).
class StallGuardStream : public Stream {
 public:
  StallGuardStream(PsramBuffer &dst, uint32_t stallMs) : dst_(dst), guard_(stallMs, millis()) {}
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *buf, size_t size) override {
    if (guard_.onWrite(size, millis())) { setWriteError(); return 0; }   // HTTPClient: HTTPC_ERROR_STREAM_WRITE
    if (!size) { vTaskDelay(1); return 0; }
    netWatchBeat();                              // a slow but moving download is not a stuck task
    return dst_.write(buf, size);
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  bool stalled() const { return guard_.stalled(); }

 private:
  PsramBuffer &dst_;
  HttpStallGuard guard_;
};

bool tlsMemoryAvailable(const char *tag) {
  const size_t block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  if (block >= TLS_MIN_INTERNAL_BLOCK) return true;
  logInternalHeap(tag);
  Log.printf("[tls] %s: memória interna insuficiente para handshake (%u < %u)\n", tag,
                (unsigned)block, (unsigned)TLS_MIN_INTERNAL_BLOCK);
  return false;
}

// One request on `client` (already connected = keep-alive reuse, or a new connection).
static int fetchOnce(WiFiClientSecure &client, const char *url, PsramBuffer &body,
                     uint32_t timeoutMs, bool reuse, const char *postBody, const char *contentType,
                     const HttpsFetchOptions &options) {
  body.clear();
  if (!client.connected() && !tlsMemoryAvailable(url)) return HTTPC_ERROR_TOO_LESS_RAM;
  HTTPClient http;
  http.setTimeout(timeoutMs);                      // waiting for the headers: HTTPClient yields here
  http.setConnectTimeout(timeoutMs);
  http.setReuse(reuse);
  http.useHTTP10(false);
  http.setUserAgent(options.userAgent);
  if (options.followRedirects) http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(client, url)) return HTTPC_ERROR_CONNECTION_REFUSED;
  const char *responseHeaders[] = {"Retry-After", "Content-Encoding"};
  if (options.retryAfterSeconds) *options.retryAfterSeconds = 0;
#if CONFIG_IDF_TARGET_ESP32P4
  http.collectHeaders(responseHeaders, 2);
#else
  if (options.retryAfterSeconds) http.collectHeaders(responseHeaders, 1);
#endif
  if (options.noCache) {
    http.addHeader("Cache-Control", "no-cache, no-store, max-age=0");
    http.addHeader("Pragma", "no-cache");
  }
  if (reuse) http.addHeader("Connection", "keep-alive");
  http.addHeader("Accept-Encoding", kGzip ? "gzip" : "identity");
  int status;
  if (postBody) {
    http.addHeader("Content-Type", contentType);
    status = http.POST((uint8_t *)postBody, strlen(postBody));
  } else {
    status = http.GET();
  }
  if (status == HTTP_CODE_OK || status == HTTP_CODE_NOT_FOUND) {
    const int size = http.getSize();
    if (size > 0) body.reserve((size_t)size);
    http.setTimeout(httpStallTimeout(timeoutMs));    // chunk-size lines are read with timedRead(): spins
    // (Tried: reading in 8 KB blocks instead of writeToStream's ~1.4 KB. A 421 KB map took
    // the same time: the limit is Wi-Fi + TLS decryption on the ESP32, not the copy.)
    StallGuardStream sink(body, httpStallTimeout(timeoutMs));
    const int written = http.writeToStream(&sink);
    if (sink.stalled())
      Log.printf("[http] sem dados por %lus, abortado (%u bytes): %.60s\n",
                 (unsigned long)(httpStallTimeout(timeoutMs) / 1000), (unsigned)body.length(), url);
    if (written < 0 || body.overflowed()) {
      status = written < 0 ? written : HTTPC_ERROR_STREAM_WRITE;
    }
#if CONFIG_IDF_TARGET_ESP32P4
    else if (http.header("Content-Encoding") == "gzip") {
      const size_t zipped = body.length();
      if (!gunzipBody(body)) { body.clear(); status = HTTPC_ERROR_STREAM_WRITE; Log.printf("[http] gzip inválido: %.60s\n", url); }
      else LogV.printf("[http] gzip %u -> %u bytes\n", (unsigned)zipped, (unsigned)body.length());
    }
#endif
  }
  if (options.retryAfterSeconds && status > 0) *options.retryAfterSeconds = (uint32_t)http.header("Retry-After").toInt();
  http.end();
  // Never keep a broken/one-shot session, nor one with an unread error body.
  if (status <= 0 || !reuse || (status != HTTP_CODE_OK && status != HTTP_CODE_NOT_FOUND)) client.stop();
  return status;
}

static int fetchWithReuse(WiFiClientSecure &client, const char *url, PsramBuffer &body,
                          uint32_t timeoutMs, bool reuse, const char *postBody, const char *contentType,
                          const HttpsFetchOptions &options) {
  // A kept-alive session may have been closed by the server while idle (ADSB.lol does
  // it between radar polls): the request then hangs until the timeout (seen: 2 s -> 11 s).
  // So a reused session gets a short timeout, and on a transport error the request is
  // repeated once on a new connection.
  const bool reused = reuse && client.connected();
  if (!reused) return fetchOnce(client, url, body, timeoutMs, reuse, postBody, contentType, options);
  const uint32_t t0 = millis();
  const int status = fetchOnce(client, url, body, timeoutMs < REUSED_TIMEOUT_MS ? timeoutMs : REUSED_TIMEOUT_MS,
                               reuse, postBody, contentType, options);
  if (status > 0) return status;
  client.stop();
  LogV.printf("[http] keep-alive expirada (%d em %lums); nova conex\xC3\xA3o\n", status, (unsigned long)(millis() - t0));
  return fetchOnce(client, url, body, timeoutMs, reuse, postBody, contentType, options);
}

int httpsFetch(WiFiClientSecure &client, const char *url, PsramBuffer &body,
               uint32_t timeoutMs, bool reuse, const char *postBody, const char *contentType,
               const HttpsFetchOptions &options) {
  netWatchBeat();
  const int status = fetchWithReuse(client, url, body, timeoutMs, reuse, postBody, contentType, options);
  netWatchHttpResult(status);
  return status;
}
