// Tela 5" da Waveshare ESP32-P4-WIFI6-Touch-LCD-5 ligada ao LVGL, em PAISAGEM (1280x720).
//
// Hardware (BSP oficial da Waveshare, conferido no firmware de fábrica):
//   - painel HX8394 720x1280 (em pé) por MIPI-DSI, 2 lanes a 700 Mbps, RGB565, reset no GPIO 27;
//     PHY do DSI alimentado pelo LDO interno 3 (2,5 V).
//   - chip de energia no I2C 0x45 (SDA 7 / SCL 8): liga o painel (registradores 0x95/0x96).
//   - backlight por PWM no GPIO 26.
//   - touch GT911 no mesmo I2C (0x5D ou 0x14), sem pinos de reset/interrupção.
// O LVGL desenha deitado (SCR_W x SCR_H = 1280x720) e flush_cb gira cada área 90° direto
// no framebuffer de trás. Dois framebuffers: no fim de cada quadro o painel troca para o de
// trás no vsync (sem tearing ao arrastar) e as áreas novas são copiadas para o outro. O LVGL também gira os toques (o GT911 dá coordenadas
// do painel em pé). PANEL_ROT escolhe qual lado da placa fica para cima.
#include <Arduino.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esp_ldo_regulator.h>
#include <esp_memory_utils.h>
#include <esp_lcd_mipi_dsi.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <lvgl.h>
#include "app_screens.h"
#include "core/board.h"
#include "core/display_dsi.h"
#include "core/display_touch.h"
#include "core/fonts_p4.h"
#include "core/vendor/hx8394/esp_lcd_hx8394.h"
#include "services/app_log.h"

static const int PANEL_W = 720, PANEL_H = 1280;           // painel físico, em pé
static const int PIN_SDA = 7, PIN_SCL = 8, PIN_BL = 26, PIN_LCD_RST = 27;
static const uint8_t PWR_ADDR = 0x45;
#ifndef PANEL_ROT
#define PANEL_ROT LV_DISPLAY_ROTATION_270
#endif

static esp_lcd_panel_handle_t panel = nullptr;
static uint16_t *fbs[2] = {nullptr, nullptr};             // framebuffers do painel (em pé)
static int backFb = 1;                                    // onde o LVGL desenha agora
static SemaphoreHandle_t fbSwapped = nullptr;             // dado no vsync após a troca
static lv_area_t dirty[16];                               // áreas (no painel) do quadro atual
static int dirtyCount = 0;
static bool dirtyAll = false;
static uint8_t touchAddr = 0;
volatile uint8_t gTouchCount = 0;
volatile int16_t gTouch2X = 0, gTouch2Y = 0;

static bool pwrWrite(uint8_t reg, uint8_t v) {
  Wire.beginTransmission(PWR_ADDR); Wire.write(reg); Wire.write(v);
  return Wire.endTransmission() == 0;
}

// Liga o painel pelo chip 0x45 (mesma sequência do driver da Waveshare).
static bool panelPowerOn() {
  bool ok = pwrWrite(0x95, 0x11) && pwrWrite(0x95, 0x17) && pwrWrite(0x96, 0x00);
  delay(100);
  ok = pwrWrite(0x96, 0xFF) && ok;
  delay(300);
  return ok;
}

static bool panelBegin() {
  esp_ldo_channel_handle_t ldo = nullptr;
  esp_ldo_channel_config_t ldoCfg = {};
  ldoCfg.chan_id = 3; ldoCfg.voltage_mv = 2500;
  if (esp_ldo_acquire_channel(&ldoCfg, &ldo) != ESP_OK) { Log.println("Tela: falha no LDO do DSI"); return false; }

  esp_lcd_dsi_bus_handle_t bus = nullptr;
  esp_lcd_dsi_bus_config_t busCfg = {};
  busCfg.bus_id = 0; busCfg.num_data_lanes = 2;
  busCfg.phy_clk_src = (mipi_dsi_phy_clock_source_t)0;
  busCfg.lane_bit_rate_mbps = 700;
  if (esp_lcd_new_dsi_bus(&busCfg, &bus) != ESP_OK) { Log.println("Tela: falha no barramento DSI"); return false; }

  esp_lcd_panel_io_handle_t io = nullptr;
  esp_lcd_dbi_io_config_t dbiCfg = {};
  dbiCfg.virtual_channel = 0; dbiCfg.lcd_cmd_bits = 8; dbiCfg.lcd_param_bits = 8;
  if (esp_lcd_new_panel_io_dbi(bus, &dbiCfg, &io) != ESP_OK) { Log.println("Tela: falha no IO DBI"); return false; }

  // = HX8394_720_1280_PANEL_30HZ_DPI_CONFIG (a macro usa inicializadores de C), sem DMA2D:
  // draw_bitmap copia de forma síncrona
  esp_lcd_dpi_panel_config_t dpiCfg = {};
  dpiCfg.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT;
  // 48 MHz = ~46 Hz (800 x 1318 per frame). The DPI DMA reads the framebuffer from PSRAM
  // all the time; at 58 MHz (~55 Hz) the panel flashed light blue when Wi-Fi, flash writes
  // (photo upload) and full-screen redraws competed for PSRAM bandwidth.
  dpiCfg.dpi_clock_freq_mhz = 48;
  dpiCfg.virtual_channel = 0;
  dpiCfg.in_color_format = LCD_COLOR_FMT_RGB565;
  dpiCfg.num_fbs = 2;
  dpiCfg.video_timing.h_size = PANEL_W; dpiCfg.video_timing.v_size = PANEL_H;
  dpiCfg.video_timing.hsync_back_porch = 20; dpiCfg.video_timing.hsync_pulse_width = 20;
  dpiCfg.video_timing.hsync_front_porch = 40; dpiCfg.video_timing.vsync_back_porch = 10;
  dpiCfg.video_timing.vsync_pulse_width = 4; dpiCfg.video_timing.vsync_front_porch = 24;
  hx8394_vendor_config_t vendor = {};
  vendor.mipi_config.dsi_bus = bus; vendor.mipi_config.dpi_config = &dpiCfg; vendor.mipi_config.lane_num = 2;
  esp_lcd_panel_dev_config_t devCfg = {};
  devCfg.bits_per_pixel = 16;
  devCfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
  devCfg.reset_gpio_num = PIN_LCD_RST;
  devCfg.vendor_config = &vendor;
  devCfg.flags.reset_active_high = 1;
  if (esp_lcd_new_panel_hx8394(io, &devCfg, &panel) != ESP_OK) { Log.println("Tela: falha no HX8394"); return false; }
  esp_lcd_panel_reset(panel);
  if (esp_lcd_panel_init(panel) != ESP_OK) { Log.println("Tela: falha ao iniciar o painel"); return false; }
  void *f0 = nullptr, *f1 = nullptr;
  if (esp_lcd_dpi_panel_get_frame_buffer(panel, 2, &f0, &f1) != ESP_OK) { Log.println("Tela: sem framebuffers"); return false; }
  fbs[0] = (uint16_t *)f0; fbs[1] = (uint16_t *)f1;
  memset(f0, 0, PANEL_W * PANEL_H * 2); memset(f1, 0, PANEL_W * PANEL_H * 2);
  fbSwapped = xSemaphoreCreateBinary();
  esp_lcd_dpi_panel_event_callbacks_t cbs = {};
  cbs.on_vsync = [](esp_lcd_panel_handle_t, esp_lcd_dpi_panel_event_data_t *, void *) -> bool {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(fbSwapped, &woken);
    return woken == pdTRUE;
  };
  esp_lcd_dpi_panel_register_event_callbacks(panel, &cbs, nullptr);
  return true;
}

// Copia as áreas do quadro que acabou de ir para a tela (front) para o outro buffer, que
// passa a ser o de trás: assim ele fica igual à tela antes do próximo quadro.
// ---- measurement: where the frame time goes (logged every 5 s)
#include <esp_timer.h>
static struct { uint32_t frames, chunks, full; uint64_t rotUs, vsyncUs, syncUs, renderUs, px; int64_t frameStart, lastLog; } perf;
static void memDiag();
static void perfLog() {
  const int64_t now = esp_timer_get_time();
  if (now - perf.lastLog < 5000000) return;
  const float s = (now - perf.lastLog) / 1e6f, f = perf.frames ? perf.frames : 1;
  Log.printf("[disp] %.1f fps | por quadro: render %lu us, rotacao %lu us, vsync %lu us, syncBack %lu us | %lu faixas, %lu kpx, %lu cheios\n",
             perf.frames / s, (unsigned long)(perf.renderUs / f), (unsigned long)(perf.rotUs / f),
             (unsigned long)(perf.vsyncUs / f), (unsigned long)(perf.syncUs / f),
             (unsigned long)(perf.chunks / f), (unsigned long)(perf.px / f / 1000), (unsigned long)perf.full);
  const int64_t keep = now; perf = {}; perf.lastLog = keep;
  static int diagLeft = 4; if (diagLeft-- > 0) memDiag();   // repeat after boot: USB serial misses the boot lines
}

static void syncBack(const uint16_t *front, uint16_t *back) {
  if (dirtyAll) { memcpy(back, front, PANEL_W * PANEL_H * 2); return; }
  for (int i = 0; i < dirtyCount; ++i) {
    const lv_area_t &a = dirty[i];
    const int w = lv_area_get_width(&a);
    for (int y = a.y1; y <= a.y2; ++y)
      memcpy(back + y * PANEL_W + a.x1, front + y * PANEL_W + a.x1, w * 2);
  }
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
  if (!panel || !fbs[0]) { lv_display_flush_ready(disp); return; }
  lv_area_t a = *area;
  const int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
  const int64_t t0 = esp_timer_get_time();
  if (!perf.frameStart) perf.frameStart = t0;
  lv_display_rotate_area(disp, &a);                       // área no sistema do painel em pé
  uint16_t *back = fbs[backFb];
  const uint32_t srcStride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
  lv_draw_sw_rotate(px, back + a.y1 * PANEL_W + a.x1, w, h, srcStride, PANEL_W * 2,
                    lv_display_get_rotation(disp), LV_COLOR_FORMAT_RGB565);
  const int64_t t1 = esp_timer_get_time();
  perf.rotUs += t1 - t0; perf.chunks++; perf.px += (uint32_t)(w * h);
  if (dirtyCount < (int)(sizeof dirty / sizeof dirty[0])) dirty[dirtyCount++] = a; else dirtyAll = true;
  if (lv_display_flush_is_last(disp)) {
    // buffer que é framebuffer: o driver só grava o cache e troca no próximo vsync
    if (dirtyAll) perf.full++;
    perf.renderUs += t1 - perf.frameStart;           // 1st flush -> last flush (includes rotation)
    xSemaphoreTake(fbSwapped, 0);
    esp_lcd_panel_draw_bitmap(panel, 0, 0, PANEL_W, PANEL_H, back);
    xSemaphoreTake(fbSwapped, pdMS_TO_TICKS(100));
    const int64_t t2 = esp_timer_get_time();
    backFb ^= 1;
    syncBack(back, fbs[backFb]);
    const int64_t t3 = esp_timer_get_time();
    perf.vsyncUs += t2 - t1; perf.syncUs += t3 - t2; perf.frames++; perf.frameStart = 0;
    perfLog();
    dirtyCount = 0; dirtyAll = false;
  }
  lv_display_flush_ready(disp);
}

// GT911: status em 0x814E (bit7 = pronto, bits 0-3 = nº de toques); 1º ponto em 0x8150.
static bool gtRead(uint16_t reg, uint8_t *buf, uint8_t n) {
  Wire.beginTransmission(touchAddr); Wire.write(reg >> 8); Wire.write(reg & 0xFF);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)touchAddr, (int)n) != n) return false;
  for (uint8_t i = 0; i < n; ++i) buf[i] = Wire.read();
  return true;
}
static void gtClear() {
  Wire.beginTransmission(touchAddr); Wire.write(0x81); Wire.write(0x4E); Wire.write(0); Wire.endTransmission();
}
static void touch_cb(lv_indev_t *, lv_indev_data_t *data) {
  static int16_t lastX = 0, lastY = 0;
  static bool pressed = false;
  uint8_t st;
  if (touchAddr && gtRead(0x814E, &st, 1) && (st & 0x80)) {
    pressed = false;
    const uint8_t n = st & 0x0F;
    gTouchCount = n <= 5 ? n : 0;
    if (n >= 2) {                                           // 2nd point: 8 bytes after the 1st (0x8158)
      uint8_t q[4];
      if (gtRead(0x8158, q, 4)) {
        const int px = q[0] | q[1] << 8, py = q[2] | q[3] << 8;
        // same transform LVGL applies to the 1st finger for the 270 degree rotation
        gTouch2X = (int16_t)constrain(SCR_W - 1 - py, 0, SCR_W - 1);
        gTouch2Y = (int16_t)constrain(px, 0, SCR_H - 1);
      }
    }
    if (n > 0) {
      uint8_t p[4];
      if (gtRead(0x8150, p, 4)) {
        lastX = (int16_t)(p[0] | p[1] << 8); lastY = (int16_t)(p[2] | p[3] << 8);
        if (lastX >= PANEL_W) lastX = PANEL_W - 1;
        if (lastY >= PANEL_H) lastY = PANEL_H - 1;
        pressed = true;
      }
    }
    gtClear();
  }
  data->point.x = lastX; data->point.y = lastY;            // coordenadas do painel; o LVGL gira
  data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void touchBegin() {
  for (uint8_t a : {(uint8_t)0x5D, (uint8_t)0x14}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { touchAddr = a; break; }
  }
  Log.printf("Touch GT911: %s\n", touchAddr ? (touchAddr == 0x5D ? "0x5D" : "0x14") : "não encontrado");
}

void displaySetBrightness(uint8_t percent) {
  if (percent > 100) percent = 100;
  ledcWrite(PIN_BL, (1023u * percent) / 100u);
}

// Boot diagnostics: clocks, cache and raw memory bandwidth (investigating slow PSRAM).
#include <sdkconfig.h>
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
    if (fbs[0] && fbs[1]) Log.printf(" | fb->fb %.0f (fb %s cache)", mbps(fbs[1], fbs[0], n, 4),
                                     esp_ptr_external_ram(fbs[0]) ? "PSRAM" : "?");
    Log.println();
  }
  heap_caps_free(a); heap_caps_free(b); heap_caps_free(ia); heap_caps_free(ib);
}

void displayDsiBegin() {
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  ledcAttach(PIN_BL, 5000, 10);
  ledcWrite(PIN_BL, 0);                                   // apagado até o 1º quadro
  if (!panelPowerOn()) Log.println("Tela: chip de energia 0x45 não respondeu");
  const bool ok = panelBegin();
  Log.printf("Tela DSI HX8394: %s\n", ok ? "ok" : "FALHOU");
  touchBegin();
  memDiag();

  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return millis(); });
  lv_display_t *disp = lv_display_create(PANEL_W, PANEL_H);
  lv_display_set_rotation(disp, PANEL_ROT);               // a partir daqui: SCR_W x SCR_H
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_dpi(disp, kBoard.dpi);                   // theme paddings (LV_DPX) at the real density
  // Buffer parcial de 40 linhas na RAM interna (rasterizar na PSRAM é bem mais lento),
  // só se sobrar folga para os handshakes TLS; senão, 1/8 da tela na PSRAM.
  size_t bufBytes = SCR_W * 40 * sizeof(uint16_t);
  void *buf = nullptr;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > bufBytes + 160 * 1024)
    buf = heap_caps_aligned_alloc(64, bufBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!buf) {
    bufBytes = SCR_W * (SCR_H / 8) * sizeof(uint16_t);
    buf = heap_caps_aligned_alloc(64, bufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  Log.printf("Tela: buffer de desenho %u KB na %s\n", (unsigned)(bufBytes / 1024),
             buf && esp_ptr_internal(buf) ? "RAM interna" : "PSRAM");
  if (!buf) Log.println("ERRO: sem PSRAM para o buffer da tela");
  lv_display_set_buffers(disp, buf, NULL, bufBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(disp, flush_cb);
  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touch_cb);
  lv_indev_set_display(indev, disp);
  fontsP4Begin();
  // default theme with the P4 text font: buttons, dropdowns and lists not styled by hand
  lv_display_set_theme(disp, lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
                                                   lv_palette_main(LV_PALETTE_RED), true, FONT_S));
  displaySetBrightness(80);
}
