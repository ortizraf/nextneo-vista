#pragma once
// Escala dos layouts portados da S3 (480x320) para a tela da P4 (1280x720).
// u() é só para medidas de layout (posições, tamanhos, fontes, raios, espessuras):
// nunca para índices de vetor, contagens, opacidades ou ângulos.
#include <math.h>

static constexpr float U = 2.25f;
static inline int u(float v) { return (int)lroundf(v * U); }
