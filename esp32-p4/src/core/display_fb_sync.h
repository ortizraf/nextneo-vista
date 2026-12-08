#pragma once
// Sincroniza os dois framebuffers do painel: depois da troca, o quadro que foi para a tela
// (front) é copiado para o outro (o novo "de trás"), para que o próximo quadro parta dele.
#include <stdint.h>
#include <lvgl.h>

void fbSyncBegin();                                  // registra o cliente do PPA (ou cai para a CPU)
// Enfileira as cópias front -> back das áreas alteradas (coordenadas do painel). `all` ou
// áreas grandes demais: copia o quadro inteiro. Não bloqueia quando o PPA está disponível.
void fbSyncCopy(const uint16_t *front, uint16_t *back, const lv_area_t *areas, int count, bool all);
void fbSyncWait();                                   // antes de escrever de novo no buffer de trás
