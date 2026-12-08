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
// trás no vsync (sem tearing ao arrastar) e as áreas novas são copiadas para o outro.
//
// Peças (esp32-p4/src/core/):
//   display_panel.h    dimensões do painel e PANEL_ROT
//   display_rotate.*   rotação 270° das faixas, alinhada à linha de cache
//   display_fb_sync.*  cópia front -> back pelo PPA, em segundo plano
//   display_perf.*     medição opcional (NNV_DISPLAY_PERF)
//   touch_gt911.*      touch
// Detalhes e números: docs/p4-display.md.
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
#include "core/app_core.h"
#include "core/board.h"
#include "core/display_dsi.h"
#include "core/display_fb_sync.h"
#include "core/display_panel.h"
#include "core/display_perf.h"
#include "core/display_rotate.h"
#include "core/frame_swap_guard.h"
#include "core/touch_gt911.h"
#include "core/fonts_p4.h"
#include "core/vendor/hx8394/esp_lcd_hx8394.h"
#include "services/app_log.h"
#include "audio_boot.h"

static const int PIN_SDA = 7, PIN_SCL = 8, PIN_BL = 26, PIN_LCD_RST = 27;
static const uint8_t PWR_ADDR = 0x45;

static esp_lcd_panel_handle_t panel = nullptr;
static uint16_t *fbs[2] = {nullptr, nullptr};             // framebuffers do painel (em pé)
static int backFb = 1;                                    // onde o LVGL desenha agora
// Sobrevive ao esp_restart(): o log da página fica na PSRAM e se perde no reinício, então
// o motivo de um reinício de recuperação é guardado aqui e mostrado no boot seguinte.
static RTC_NOINIT_ATTR uint32_t gFatalMagic;
static RTC_NOINIT_ATTR char gFatalMsg[64];
static constexpr uint32_t FATAL_MAGIC = 0x4E4E5646;   // "NNVF"
static void rememberFatal(const char *msg) {
  snprintf(gFatalMsg, sizeof gFatalMsg, "%s", msg);
  gFatalMagic = FATAL_MAGIC;
}

static SemaphoreHandle_t fbSwapped = nullptr;             // dado no vsync após a troca
static lv_area_t dirty[16];                               // áreas (no painel) do quadro atual
static int dirtyCount = 0;
static bool dirtyAll = false;
static bool frameStarted = false;                         // já veio a 1ª faixa deste quadro
static int64_t frameStartUs = 0;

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
  // (photo upload) and full-screen redraws competed for PSRAM bandwidth. 42 MHz is NOT an
  // option: the HX8394 then shows a blue band at the top of the screen (end of each panel line).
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

// Cada faixa desenhada pelo LVGL: gira para o framebuffer de trás. Na última faixa do
// quadro: troca o painel para ele no vsync e manda copiar o quadro para o outro buffer.
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px) {
  if (!panel || !fbs[0]) { lv_display_flush_ready(disp); return; }
  if (!frameStarted) {                                    // 1ª faixa: o buffer de trás precisa
    const int64_t w0 = perfNow();                         // estar sincronizado (cópia do PPA)
    fbSyncWait();
    perfWait(perfNow() - w0);
    frameStarted = true;
    frameStartUs = perfNow();
  }
  lv_area_t a = *area;
  const int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
  const int64_t t0 = perfNow();
  lv_display_rotate_area(disp, &a);                       // área no sistema do painel em pé
  uint16_t *back = fbs[backFb];
  const uint32_t srcStride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
  if (lv_display_get_rotation(disp) == LV_DISPLAY_ROTATION_270)
    rotate270Band((const uint16_t *)px, back + a.y1 * PANEL_W + a.x1, w, h, srcStride / 2);
  else if (lv_display_get_rotation(disp) == LV_DISPLAY_ROTATION_90)
    rotate90Band((const uint16_t *)px, back + a.y1 * PANEL_W + a.x1, w, h, srcStride / 2);
  else
    lv_draw_sw_rotate(px, back + a.y1 * PANEL_W + a.x1, w, h, srcStride, PANEL_W * 2,
                      lv_display_get_rotation(disp), LV_COLOR_FORMAT_RGB565);
  const int64_t t1 = perfNow();
  perfBand(t1 - t0, (uint32_t)(w * h));
  if (dirtyCount < (int)(sizeof dirty / sizeof dirty[0])) dirty[dirtyCount++] = a; else dirtyAll = true;
  if (lv_display_flush_is_last(disp)) {
    // Pede a troca PRIMEIRO e só depois espera um vsync que com certeza vem depois do pedido:
    // limpar o sinal antes deixava um vsync no meio "confirmar" uma troca que ainda não tinha
    // acontecido, e a cópia no buffer ainda na tela aparecia como uma varredura.
    esp_lcd_panel_draw_bitmap(panel, 0, 0, PANEL_W, PANEL_H, back);
    xSemaphoreTake(fbSwapped, 0);
    const bool vsyncSeen = xSemaphoreTake(fbSwapped, pdMS_TO_TICKS(100)) == pdTRUE;
    static FrameSwapGuard swapGuard;
    const FrameSwapGuard::Action act = swapGuard.onFrame(vsyncSeen);
    if (!vsyncSeen && (swapGuard.consecutiveMisses() == 1 || swapGuard.consecutiveMisses() % 5 == 0))
      Log.printf("Tela: vsync não veio (%u seguidas, %u no total)\n", swapGuard.consecutiveMisses(),
                 (unsigned)swapGuard.totalMisses());
    if (act == FrameSwapGuard::RESTART) {
      Log.println("Tela: vídeo parado (~2 s sem vsync); reiniciando para recuperar o painel");
      rememberFatal("tela: video parado (~2 s sem vsync)");
      delay(200);                                         // deixa o log chegar à página/serial
      esp_restart();
    }
    const int64_t t2 = perfNow();
    backFb ^= 1;
    // Depois de um vsync perdido, os dois buffers podem ter divergido: cópia do quadro inteiro.
    fbSyncCopy(back, fbs[backFb], dirty, dirtyCount, dirtyAll || act == FrameSwapGuard::RESYNC_FULL);
    perfFrame(t1 - frameStartUs, t2 - t1, perfNow() - t2, dirtyAll);
    static bool chimed = false;                           // som de boot só depois do 1º quadro na tela
    if (!chimed) { chimed = true; audioBootChime(); }
    dirtyCount = 0; dirtyAll = false; frameStarted = false;
  }
  lv_display_flush_ready(disp);
}

void displaySetBrightness(uint8_t percent) {
  if (percent > 100) percent = 100;
  ledcWrite(PIN_BL, (1023u * percent) / 100u);
}

lv_display_rotation_t gPanelRot = LV_DISPLAY_ROTATION_270;

void displayDsiBegin() {
  if (gFatalMagic == FATAL_MAGIC) { gFatalMsg[sizeof gFatalMsg - 1] = 0; Log.printf("Antes do reinício: %s\n", gFatalMsg); }
  gFatalMagic = 0;
  gPanelRot = prefs.getUChar("panelRot", 0) == 1 ? LV_DISPLAY_ROTATION_90 : LV_DISPLAY_ROTATION_270;
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  ledcAttach(PIN_BL, 5000, 10);
  ledcWrite(PIN_BL, 0);                                   // apagado até o 1º quadro
  if (!panelPowerOn()) Log.println("Tela: chip de energia 0x45 não respondeu");
  const bool ok = panelBegin();
  Log.printf("Tela DSI HX8394: %s\n", ok ? "ok" : "FALHOU");
  touchGt911Begin();
  fbSyncBegin();
  perfMemDiag(fbs[0], fbs[1]);

  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return millis(); });
  lv_display_t *disp = lv_display_create(PANEL_W, PANEL_H);
  lv_display_set_rotation(disp, PANEL_ROT);               // a partir daqui: SCR_W x SCR_H
  lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_dpi(disp, kBoard.dpi);                   // theme paddings (LV_DPX) at the real density
  // Buffer de desenho na RAM interna (rasterizar na PSRAM é bem mais lento), só se sobrar
  // folga para os handshakes TLS; senão, na PSRAM. Altura em múltiplos de 32 linhas para
  // as faixas continuarem alinhadas à linha de cache (displayAlignInvalidated).
  size_t bufBytes = 0;
  void *buf = nullptr;
  for (int rows : {64, 32}) {
    bufBytes = SCR_W * rows * sizeof(uint16_t);
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > bufBytes + 160 * 1024)
      buf = heap_caps_aligned_alloc(64, bufBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf) break;
  }
  if (!buf) {
    bufBytes = SCR_W * 96 * sizeof(uint16_t);
    buf = heap_caps_aligned_alloc(64, bufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  Log.printf("Tela: buffer de desenho %u KB na %s\n", (unsigned)(bufBytes / 1024),
             buf && esp_ptr_internal(buf) ? "RAM interna" : "PSRAM");
  if (!buf) Log.println("ERRO: sem PSRAM para o buffer da tela");
  lv_display_set_buffers(disp, buf, NULL, bufBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(disp, flush_cb);
  lv_display_add_event_cb(disp, displayAlignInvalidated, LV_EVENT_INVALIDATE_AREA, NULL);
  lv_indev_t *indev = lv_indev_create();
  lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(indev, touchGt911Read);
  lv_indev_set_display(indev, disp);
  fontsP4Begin();
  // default theme with the P4 text font: buttons, dropdowns and lists not styled by hand
  lv_display_set_theme(disp, lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
                                                   lv_palette_main(LV_PALETTE_RED), true, FONT_S));
  displaySetBrightness(80);
}
