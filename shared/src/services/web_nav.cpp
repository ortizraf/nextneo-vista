#include "services/web_nav.h"
#include <string.h>

static bool startsWith(const char *s, const char *p) { return s && strncmp(s, p, strlen(p)) == 0; }

WebDeny webDenyAction(bool isGet, const char *uri) {
  if (isGet) return WebDeny::LOGIN_NEXT;
  if (startsWith(uri, "/save-")) return WebDeny::LOGIN_HOME;
  return WebDeny::UNAUTHORIZED;
}

WebMissing webMissingAction(bool loggedIn, const char *uri) {
  // the browser asks for these by itself: answering with a whole page would be wasted work
  static const char *const kAssets[] = {".ico", ".png", ".jpg", ".svg", ".js", ".css", ".map", ".json", ".txt", ".xml", ".webmanifest"};
  const char *dot = uri ? strrchr(uri, '.') : nullptr;
  const char *slash = uri ? strrchr(uri, '/') : nullptr;
  if (dot && (!slash || dot > slash))
    for (const char *ext : kAssets) if (strcmp(dot, ext) == 0) return WebMissing::NOT_FOUND;
  return loggedIn ? WebMissing::TO_HOME : WebMissing::TO_LOGIN;
}

void WebNotice::set(const char *msg, uint32_t nowMs) {
  strncpy(msg_, msg ? msg : "", sizeof msg_ - 1);
  msg_[sizeof msg_ - 1] = 0;
  atMs_ = nowMs;
}

bool WebNotice::take(uint32_t nowMs, char *out, size_t outSize) {
  const bool valid = msg_[0] && nowMs - atMs_ <= WEB_NOTICE_MS;   // unsigned: survives the millis() wrap
  if (outSize) {
    if (valid) { strncpy(out, msg_, outSize - 1); out[outSize - 1] = 0; }
    else out[0] = 0;
  }
  msg_[0] = 0;
  return valid;
}
