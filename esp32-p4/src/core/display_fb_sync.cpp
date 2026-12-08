// Cópia entre os framebuffers pelo PPA (acelerador 2D da P4), em segundo plano.
//
// Antes: memcpy na CPU, ~38 ms por quadro cheio (PSRAM->PSRAM a ~48 MB/s, disputando banda
// com a saída de vídeo). Agora: o PPA copia retângulos enquanto o LVGL já desenha o próximo
// quadro; a 1ª faixa desse quadro espera a cópia acabar (fbSyncWait). O driver do PPA faz
// sozinho o write-back/invalidate do cache das duas janelas. Sem PPA: CPU, como antes.
#include "core/display_fb_sync.h"
#include <atomic>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <driver/ppa.h>
#include "core/display_panel.h"
#include "services/app_log.h"

static constexpr uint32_t FB_PX = (uint32_t)PANEL_W * PANEL_H;
static ppa_client_handle_t ppaCopy = nullptr;
static SemaphoreHandle_t copyDone = nullptr;
static std::atomic<int> copyPending{0};             // +1 por cópia na fila, +1 enquanto enfileira

static bool IRAM_ATTR copyDoneCb(ppa_client_handle_t, ppa_event_data_t *, void *) {
  BaseType_t woken = pdFALSE;
  if (copyPending.fetch_sub(1) == 1) xSemaphoreGiveFromISR(copyDone, &woken);
  return woken == pdTRUE;
}

void fbSyncBegin() {
  ppa_client_config_t c = {};
  c.oper_type = PPA_OPERATION_SRM;
  c.max_pending_trans_num = 18;                      // até 16 áreas + quadro inteiro
  c.data_burst_length = PPA_DATA_BURST_LENGTH_128;
  if (ppa_register_client(&c, &ppaCopy) != ESP_OK) { ppaCopy = nullptr; Log.println("Tela: PPA indisponivel, copia na CPU"); return; }
  ppa_event_callbacks_t cb = {};
  cb.on_trans_done = copyDoneCb;
  ppa_client_register_event_callbacks(ppaCopy, &cb);
  copyDone = xSemaphoreCreateBinary();
}

static void copyRectCpu(const uint16_t *front, uint16_t *back, const lv_area_t &a) {
  const int w = lv_area_get_width(&a);
  for (int y = a.y1; y <= a.y2; ++y) memcpy(back + y * PANEL_W + a.x1, front + y * PANEL_W + a.x1, w * 2);
}

static bool copyRectPpa(const uint16_t *front, uint16_t *back, const lv_area_t &a) {
  ppa_srm_oper_config_t op = {};
  op.in.buffer = front; op.in.pic_w = PANEL_W; op.in.pic_h = PANEL_H;
  op.in.block_w = lv_area_get_width(&a); op.in.block_h = lv_area_get_height(&a);
  op.in.block_offset_x = a.x1; op.in.block_offset_y = a.y1;
  op.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
  op.out.buffer = back; op.out.buffer_size = FB_PX * 2;
  op.out.pic_w = PANEL_W; op.out.pic_h = PANEL_H;
  op.out.block_offset_x = a.x1; op.out.block_offset_y = a.y1;
  op.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
  op.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
  op.scale_x = 1.0f; op.scale_y = 1.0f;
  op.mode = PPA_TRANS_MODE_NON_BLOCKING;
  copyPending.fetch_add(1);
  if (ppa_do_scale_rotate_mirror(ppaCopy, &op) == ESP_OK) return true;
  copyPending.fetch_sub(1);                          // nunca chega a 0 aqui: reserva do lote
  return false;
}

void fbSyncCopy(const uint16_t *front, uint16_t *back, const lv_area_t *areas, int count, bool all) {
  uint32_t px = 0;
  for (int i = 0; i < count; ++i) px += lv_area_get_size(&areas[i]);
  // muitas/grandes áreas: uma cópia contínua vence milhares de cópias curtas de linha
  const bool whole = all || px > FB_PX * 2 / 5;
  if (!ppaCopy) {
    if (whole) memcpy(back, front, FB_PX * 2);
    else for (int i = 0; i < count; ++i) copyRectCpu(front, back, areas[i]);
    return;
  }
  xSemaphoreTake(copyDone, 0);
  copyPending.fetch_add(1);                          // reserva do lote: sem "pronto" antecipado
  struct Release { ~Release() { if (copyPending.fetch_sub(1) == 1) xSemaphoreGive(copyDone); } } release;
  if (whole) {
    const lv_area_t full = {0, 0, PANEL_W - 1, PANEL_H - 1};
    if (!copyRectPpa(front, back, full)) memcpy(back, front, FB_PX * 2);
    return;
  }
  for (int i = 0; i < count; ++i)
    if (!copyRectPpa(front, back, areas[i])) copyRectCpu(front, back, areas[i]);   // fila cheia/erro
}

void fbSyncWait() {
  if (copyPending.load() > 0 && xSemaphoreTake(copyDone, pdMS_TO_TICKS(200)) != pdTRUE) {
    Log.println("Tela: copia PPA atrasada");
    copyPending.store(0);
  }
}
