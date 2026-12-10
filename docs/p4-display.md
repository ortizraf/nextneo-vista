# P4 5": display, desempenho e o que já foi tentado

Notas da placa **Waveshare ESP32-P4-WIFI6-Touch-LCD-5** (`esp32-p4/`). Explicam como um quadro
chega à tela, onde o tempo vai, o que foi otimizado (com números) e o que **não** funcionou.
Leia isto antes de mexer em `esp32-p4/src/core/display_*`.

## 1. Por que a P4 não é "automaticamente" mais rápida que a S3

- **Mais pixels:** 1280×720 = 921 mil pixels, 3,7× os 480×320 da S3.
- **Painel em pé:** o HX8394 é fisicamente 720×1280 e varre linhas de 720 px. A interface é
  deitada, então **cada quadro precisa ser girado 90°**. O controlador, no modo vídeo MIPI,
  só espelha, não gira. Desenhar a interface em pé eliminaria a rotação, mas exigiria refazer
  todas as telas para 720×1280.
- **PSRAM compartilhada:** os dois framebuffers (1,8 MB cada) ficam na PSRAM. A saída de vídeo
  (DPI, 48 MHz) lê ~90 MB/s dela o tempo todo. Cópias PSRAM→PSRAM pela CPU rendem só
  **~48 MB/s** (medido), porque disputam essa banda e passam por um cache L2 pequeno.
- **Cintilação azul/ciano:** é a saída de vídeo ficando sem dados quando a PSRAM está ocupada
  demais. Tráfego extra de memória, como redesenhos inteiros, cópias ou acesso à flash, a
  provoca.

## 2. Como um quadro chega à tela

```
LVGL desenha uma faixa (64 linhas, RAM interna)
   └─ flush_cb ─ rotate270Band ─> framebuffer de trás (PSRAM, em pé)      [display_rotate]
última faixa do quadro:
   esp_lcd_panel_draw_bitmap(back)  -> o painel troca para ele no próximo vsync
   espera um vsync POSTERIOR ao pedido
   fbSyncCopy(front -> novo back)   -> PPA copia as áreas alteradas em 2º plano [display_fb_sync]
1ª faixa do quadro seguinte:
   fbSyncWait()                     -> garante que a cópia terminou
```

| arquivo (`esp32-p4/src/core/`) | responsabilidade |
|---|---|
| `display_dsi.cpp` | liga o painel (energia, DSI, HX8394), cria o display/indev do LVGL, `flush_cb`, backlight |
| `display_panel.h` | `PANEL_W`/`PANEL_H` e `PANEL_ROT` |
| `display_rotate.*` | rotação 270° das faixas e alinhamento das áreas à linha de cache |
| `display_fb_sync.*` | cópia entre os framebuffers pelo PPA (com fallback na CPU) |
| `display_perf.*` | medição opcional (`NNV_DISPLAY_PERF`) |
| `touch_gt911.*` | touch GT911 (o 2º dedo é publicado em `display_touch.h`) |

## 3. O que foi feito (dez/2026)

Tempos por quadro com a tela inteira mudando (~900 mil pixels), medidos com `NNV_DISPLAY_PERF`:

| etapa | antes | depois | como |
|---|---|---|---|
| cópia entre framebuffers (syncBack) | ~38 ms (CPU, bloqueando) | **~0,3 ms + 1 a 5 ms de espera** | PPA em segundo plano (`display_fb_sync`) |
| rotação | ~41 ms | ~35 ms (−15%) | escrita de 2 px por vez e faixas alinhadas a 64 B (`display_rotate`) |
| varredura na troca de tela | aparecia | **some** | pedir a troca antes de esperar o vsync (ver abaixo) |

Detalhes que importam para quem mexer:

- **Alinhamento das faixas:** cada coluna de uma faixa vira um trecho de `h` pixels numa linha
  do painel. Se o trecho não cobre linhas de cache inteiras, o cache **lê** da PSRAM a linha
  que vai sobrescrever. Por isso, `displayAlignInvalidated` arredonda as áreas para bordas onde
  `y % 32 == PANEL_W % 32`, e o buffer de desenho tem altura múltipla de 32.
- **Cópia pelo PPA:** usa o PPA só como copiador de retângulos (SRM com escala 1, sem
  rotação). O driver faz sozinho o write-back e o invalidate do cache das duas janelas. Um
  contador atômico com reserva do lote evita o sinal de "pronto" antes de todas as cópias
  serem enfileiradas.
- **Ordem da troca:** `draw_bitmap` primeiro, depois limpar o sinal e esperar o vsync. Na
  ordem antiga, um vsync entre limpar e pedir a troca "confirmava" uma troca que ainda não
  tinha acontecido. A cópia caía no buffer que ainda estava na tela e aparecia como uma
  varredura da direita para a esquerda.

Outros ajustes da P4 no mesmo período:

- **Arte:**
  - desenhada em 1280×720 nativo, com brilho (bloom) calculado a 1/4 da resolução;
  - ritmo adaptativo: a arte usa no máximo ~metade do tempo, para o toque e os botões
    responderem;
  - congela com o painel de opções aberto;
  - o tap é reconhecido pela distância do toque.
- **Menu:** o snap das páginas passou de `START` para `CENTER`. As grades são centralizadas,
  e `START` puxava os ícones ~50 px para a esquerda no primeiro toque.
- **Radar:** indicativo com `@` (preenchimento do ADS-B) ou outros caracteres especiais fica
  vazio, e a lista mostra a matrícula ou o hex (`shared/.../flight_parser.cpp`, só na P4).

### Orientação, proteção da troca e relógio do painel

- **Orientação escolhida na página web** (card "Orientação da tela"): USB à direita é a
  rotação de 270°, o padrão; USB à esquerda é 90°. Fica em `prefs` (`panelRot`) e vale no
  próximo boot, porque a página reinicia a placa. As duas rotações são funções puras em
  `rotate_band.*`, com o mesmo custo; `bandAlignOffset()` muda o alinhamento ao cache
  conforme o lado. O 2º dedo do touch é espelhado junto (`touch_gt911.cpp`).
- **Proteção da troca de quadro** (`frame_swap_guard.h`): se o vsync não confirma a troca,
  o quadro seguinte copia a tela inteira para o outro buffer, e não só a área suja. Depois de
  20 falhas seguidas, a placa registra o motivo na RAM que sobrevive ao reset
  (`Antes do reinício: ...` no próximo boot) e reinicia, em vez de ficar travada.
- **Relógio DPI fixo em 48 MHz** (~46 Hz):
  - a 58 MHz o painel piscava azul-claro quando Wi-Fi, gravação na flash e redesenho
    disputavam a PSRAM;
  - a **42 MHz** o HX8394 mostra uma faixa azul no topo da tela. Não use.
- **Tela ciano seguida de reinício** não é problema do display: é o *task watchdog* do
  núcleo 0. Veja [`rede-e-watchdog.md`](rede-e-watchdog.md).

### LVGL: objetos pequenos e tela antes dos dados

- **Barras de rolagem dentro de objetos pequenos.** Um `lv_obj_create` simples herda o
  padding do tema. Numa barra ou num ponto menor que esse padding, a área interna fica
  negativa e o LVGL desenha as duas barras de rolagem dentro do objeto (apareciam como dois
  tracinhos nas barras de chuva da aba Horas). Para barras, pontos, linhas e destaques feitos
  de `lv_obj`, use `plainDeco()` (`weather_screen.cpp`): padding 0, sem `SCROLLABLE` e
  `LV_SCROLLBAR_MODE_OFF`.
- **Antes da primeira resposta da API**, gráficos e cartões posicionados pelos dados ficam
  empilhados no canto. No Clima, as abas Horas e Dias ficam escondidas atrás de
  "Carregando previsão..." (ou "Configure o Wi-Fi") até `wx.haveWeather`.

## 4. O que foi tentado e NÃO funcionou

| tentativa | resultado | por quê |
|---|---|---|
| Rotação pelo PPA, **síncrona** | pior | a CPU ficava esperando cada faixa |
| `LV_USE_PPA` (unidade de desenho PPA do LVGL 9.6) | +6% e um bug visual no Radar | o PPA só pega preenchimentos e imagens opacos e simples, e quase tudo na interface tem transparência, gradiente ou cantos. Precisou de um shim para o ESP-IDF 5.5. Removido |
| Relógio DPI a 42 MHz (menos tráfego na PSRAM) | faixa azul no topo da tela | o HX8394 não fecha a linha nessa frequência; voltou para 48 MHz |
| Cache L2 256 KB / linha 128 B (`custom_sdkconfig`) | cópias de 48 → 76 MB/s, mas **sem Wi-Fi** | recompilar o framework baixa o ESP-Hosted 2.13.x, que não conversa com o firmware do C6. Fixar a versão com `custom_component_*` quebra os headers de Wi-Fi do Arduino. O framework no volume Docker ficou contaminado e precisou ser apagado (ver abaixo) |

Se um dia valer a pena o cache maior: compilar a P4 em **ESP-IDF puro com o Arduino como
componente**, com controle das versões do ESP-Hosted.

Para limpar o framework do Docker depois de um teste com `custom_sdkconfig`:

```bash
docker run --rm -v nnv-platformio:/opt/platformio nextneo-vista-pio:<tag> bash -c 'rm -rf /opt/platformio/packages/framework-arduinoespressif32*'
```

Depois disso, rode `rm -rf esp32-p4/.pio-docker` e faça um build normal.

## 5. Como medir

1. Em `esp32-p4/platformio.ini`, descomente `-DNNV_DISPLAY_PERF=1`.
2. Grave e leia o serial. A cada 5 s aparece:
   ```
   [disp] 3.5 fps | por quadro: render 84 ms, rotacao 37 ms, vsync 9 ms, copia 0.3 ms (espera 2) | 15 faixas, 921 kpx, 0 cheios
   ```
   - **render:** da 1ª à última faixa, rotação incluída.
   - **vsync:** espera da troca.
   - **copia / espera:** enfileirar a cópia pelo PPA e esperar por ela no quadro seguinte.
3. Nos primeiros 15 s também saem linhas `[mem]` com clocks, cache L2 e velocidade de cópia.
   O teste aloca 1 MB de PSRAM por alguns instantes.
4. Desligada (padrão), a medição não custa nada: as funções viram vazias.

Gravar pelo cabo reinicia só a P4. O C6 (Wi-Fi) pode perder a sincronia, e o log mostra
`rpc_core: Response not received`. Tire a placa da energia por ~10 s.

## 6. Próximos passos, por ganho esperado

1. **Animações que redesenham áreas grandes** (nuvens e neblina do Relógio, Clima, Radar):
   hoje o desenho do LVGL é o maior custo, 50 a 100 ms por quadro. Opções: menos quadros por
   segundo nesses efeitos, áreas menores, pré-combinar camadas fixas numa imagem.
2. **Rotação pelo PPA em paralelo** (não síncrona): exige dois buffers de desenho, mas tira
   ~35 ms da CPU.
3. **Não bloquear no vsync** (~10 ms por quadro), sem reintroduzir a varredura da seção 3.
4. **Arte direto no framebuffer:** evita 3 a 4 cópias de tela cheia por quadro.
