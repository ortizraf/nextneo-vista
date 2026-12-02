#include "services/app_log.h"
#include "services/https_fetch.h"
#include <HTTPClient.h>
#if CONFIG_IDF_TARGET_ESP32P4
#include <miniz.h>

// P4 only: responses are requested gzip-compressed (JSON shrinks 5-10x: ADSB.lol, Open-Meteo,
// ESPN...) and inflated with the deflate decoder in ROM. The S3 keeps "identity": it has no
// spare internal RAM/CPU budget for this.
static constexpr bool kGzip = true;

// Inflates a gzip member in `body` (in place, via PSRAM). Returns false on a bad stream.
static bool gunzipBody(PsramBuffer &body) {
  const uint8_t *g = body.data();
  const size_t n = body.length();
  if (n < 18 || g[0] != 0x1f || g[1] != 0x8b || g[2] != 8) return false;
  const uint8_t flg = g[3];
  size_t pos = 10;
  if (flg & 4) { if (pos + 2 > n) return false; pos += 2 + (g[pos] | (g[pos + 1] << 8)); }       // FEXTRA
  if (flg & 8) { while (pos < n && g[pos]) pos++; pos++; }                                      // FNAME
  if (flg & 16) { while (pos < n && g[pos]) pos++; pos++; }                                     // FCOMMENT
  if (flg & 2) pos += 2;                                                                        // FHCRC
  if (pos + 8 > n) return false;
  const size_t outLen = g[n - 4] | (g[n - 3] << 8) | (g[n - 2] << 16) | ((size_t)g[n - 1] << 24);   // ISIZE
  if (outLen == 0 || outLen > 8u * 1024 * 1024) return false;
  uint8_t *src = (uint8_t *)psramMalloc(n);
  uint8_t *out = (uint8_t *)psramMalloc(outLen);
  tinfl_decompressor *d = (tinfl_decompressor *)psramMalloc(sizeof(tinfl_decompressor));   // ~11 KB: not on the stack
  bool ok = false;
  if (src && out && d) {
    memcpy(src, g, n);
    tinfl_init(d);
    size_t inBytes = n - 8 - pos, outBytes = outLen;
    const tinfl_status st = tinfl_decompress(d, src + pos, &inBytes, out, out, &outBytes,
                                             TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st == TINFL_STATUS_DONE && outBytes == outLen) {
      body.clear();
      ok = body.write(out, outLen) == outLen;
    }
  }
  heap_caps_free(src); heap_caps_free(out); heap_caps_free(d);
  return ok;
}
#else
static constexpr bool kGzip = false;
#endif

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
  http.setTimeout(timeoutMs);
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
    // (Tried: reading in 8 KB blocks instead of writeToStream's ~1.4 KB. A 421 KB map took
    // the same time: the limit is Wi-Fi + TLS decryption on the ESP32, not the copy.)
    const int written = http.writeToStream(&body);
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

int httpsFetch(WiFiClientSecure &client, const char *url, PsramBuffer &body,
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
