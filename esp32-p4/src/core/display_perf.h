#pragma once
// Medição do display (desligada por padrão): com -DNNV_DISPLAY_PERF=1 no platformio.ini da
// P4, loga a cada 5 s "[disp] fps | render / rotação / vsync / cópia por quadro" e, no boot,
// "[mem]" (clocks, cache L2 e velocidade de cópia da memória). Desligada, não custa nada.
#include <stdint.h>
#ifndef NNV_DISPLAY_PERF
#define NNV_DISPLAY_PERF 0
#endif

#if NNV_DISPLAY_PERF
int64_t perfNow();
void perfWait(int64_t us);                           // espera pela cópia no início do quadro
void perfBand(int64_t rotUs, uint32_t px);           // uma faixa girada
void perfFrame(int64_t renderUs, int64_t vsyncUs, int64_t syncUs, bool full);
void perfMemDiag(const void *fb0, const void *fb1);
#else
inline int64_t perfNow() { return 0; }
inline void perfWait(int64_t) {}
inline void perfBand(int64_t, uint32_t) {}
inline void perfFrame(int64_t, int64_t, int64_t, bool) {}
inline void perfMemDiag(const void *, const void *) {}
#endif
