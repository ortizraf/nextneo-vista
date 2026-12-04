// Medição do display (ver display_perf.h). Só compila com NNV_DISPLAY_PERF=1.
#include "core/display_perf.h"
#if NNV_DISPLAY_PERF
#include <Arduino.h>
#include <esp_timer.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <sdkconfig.h>
#include "services/app_log.h"

static struct { uint32_t frames, bands, full; uint64_t rotUs, vsyncUs, syncUs, renderUs, waitUs, px; int64_t lastLog; } perf;
static const void *gFb0 = nullptr, *gFb1 = nullptr;

static float mbps(void *dst, const void *src, size_t n, int reps) {
  const int64_t t = esp_timer_get_time();
  for (int i = 0; i < reps; ++i) memcpy(dst, src, n);
  const int64_t us = esp_timer_get_time() - t;
  return us ? (float)n * reps / us : 0;
}
static void memDiag() {
  Log.printf("[mem] CPU %lu MHz", (unsigned long)getCpuFrequencyMhz());
#ifdef CONFIG_SPIRAM_SPEED
  Log.printf(" | PSRAM %d MHz", CONFIG_SPIRAM_SPEED);
#endif
#ifdef CONFIG_CACHE_L2_CACHE_SIZE
  Log.printf(" | L2 %d KB", CONFIG_CACHE_L2_CACHE_SIZE / 1024);
#endif
#ifdef CONFIG_CACHE_L2_CACHE_LINE_SIZE
  Log.printf(" linha %d", CONFIG_CACHE_L2_CACHE_LINE_SIZE);
#endif
#ifdef CONFIG_SPIRAM_XIP_FROM_PSRAM
  Log.printf(" | XIP PSRAM");
#endif
#ifdef CONFIG_COMPILER_OPTIMIZATION_PERF
  Log.printf(" | -O2 IDF");
#endif
  Log.println();
  const size_t n = 512 * 1024;
  void *a = heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM), *b = heap_caps_aligned_alloc(64, n, MALLOC_CAP_SPIRAM);
  void *ia = heap_caps_malloc(32 * 1024, MALLOC_CAP_INTERNAL), *ib = heap_caps_malloc(32 * 1024, MALLOC_CAP_INTERNAL);
  if (a && b && ia && ib) {
    memset(a, 1, n); memset(b, 2, n);
    Log.printf("[mem] memcpy MB/s: PSRAM->PSRAM %.0f | PSRAM->int %.0f | int->PSRAM %.0f | int->int %.0f",
               mbps(b, a, n, 4), mbps(ia, a, 32 * 1024, 32), mbps(b, ia, 32 * 1024, 32), mbps(ib, ia, 32 * 1024, 64));
    if (gFb0 && gFb1) Log.printf(" | fb->fb %.0f (fb %s cache)", mbps((void *)gFb1, gFb0, n, 4),
                                     esp_ptr_external_ram(gFb0) ? "PSRAM" : "?");
    Log.println();
  }
  heap_caps_free(a); heap_caps_free(b); heap_caps_free(ia); heap_caps_free(ib);
}


int64_t perfNow() { return esp_timer_get_time(); }
void perfWait(int64_t us) { perf.waitUs += us; }
void perfBand(int64_t rotUs, uint32_t px) { perf.rotUs += rotUs; perf.bands++; perf.px += px; }

void perfFrame(int64_t renderUs, int64_t vsyncUs, int64_t syncUs, bool full) {
  perf.renderUs += renderUs; perf.vsyncUs += vsyncUs; perf.syncUs += syncUs; perf.frames++;
  if (full) perf.full++;
  const int64_t now = esp_timer_get_time();
  if (now - perf.lastLog < 5000000) return;
  const float s = (now - perf.lastLog) / 1e6f, f = perf.frames ? perf.frames : 1;
  Log.printf("[disp] %.1f fps | por quadro: render %lu us, rotacao %lu us, vsync %lu us, copia %lu us (espera %lu) | %lu faixas, %lu kpx, %lu cheios\n",
             perf.frames / s, (unsigned long)(perf.renderUs / f), (unsigned long)(perf.rotUs / f),
             (unsigned long)(perf.vsyncUs / f), (unsigned long)(perf.syncUs / f), (unsigned long)(perf.waitUs / f),
             (unsigned long)(perf.bands / f), (unsigned long)(perf.px / f / 1000), (unsigned long)perf.full);
  perf = {}; perf.lastLog = now;
  static int diagLeft = 3; if (diagLeft-- > 0) memDiag();   // repete: o USB perde as linhas do boot
}

void perfMemDiag(const void *fb0, const void *fb1) { gFb0 = fb0; gFb1 = fb1; memDiag(); }
#endif
