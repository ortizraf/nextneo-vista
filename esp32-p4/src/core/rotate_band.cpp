// Ver rotate_band.h. Dois pixels por escrita de 32 bits quando o destino está alinhado.
#include "core/rotate_band.h"

void rotateBand270(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx, int dstStridePx) {
  if ((h & 1) || ((uintptr_t)dst & 3) || (dstStridePx & 1)) {   // ímpar/desalinhado: versão simples
    for (int x = 0; x < w; ++x) {
      uint16_t *d = dst + x * dstStridePx;
      const uint16_t *sp = src + x;
      for (int y = 0; y < h; ++y, sp += srcStridePx) d[h - 1 - y] = *sp;
    }
    return;
  }
  for (int x = 0; x < w; ++x) {
    uint32_t *d = (uint32_t *)(dst + x * dstStridePx);
    const uint16_t *sp = src + (h - 1) * srcStridePx + x;   // última linha -> 1º pixel do destino
    for (int i = 0; i < h / 2; ++i, sp -= 2 * srcStridePx)
      d[i] = (uint32_t)sp[0] | ((uint32_t)sp[-srcStridePx] << 16);
  }
}

void rotateBand90(const uint16_t *src, uint16_t *dst, int w, int h, int srcStridePx, int dstStridePx) {
  if ((h & 1) || ((uintptr_t)dst & 3) || (dstStridePx & 1)) {
    for (int x = 0; x < w; ++x) {
      uint16_t *d = dst + (w - 1 - x) * dstStridePx;
      const uint16_t *sp = src + x;
      for (int y = 0; y < h; ++y, sp += srcStridePx) d[y] = *sp;
    }
    return;
  }
  for (int x = 0; x < w; ++x) {
    uint32_t *d = (uint32_t *)(dst + (w - 1 - x) * dstStridePx);
    const uint16_t *sp = src + x;                          // 1ª linha -> 1º pixel do destino
    for (int i = 0; i < h / 2; ++i, sp += 2 * srcStridePx)
      d[i] = (uint32_t)sp[0] | ((uint32_t)sp[srcStridePx] << 16);
  }
}

void alignBandRows(int &y1, int &y2, int off, int maxY) {
  const int a = y1 - ((y1 - off) % 32 + 32) % 32;
  const int b = y2 + (31 - ((y2 - off) % 32 + 32) % 32);
  y1 = a < 0 ? 0 : a;
  y2 = b > maxY ? maxY : b;
}
