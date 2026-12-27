# Rede, watchdog e reinícios: o que causa, o que foi feito e como investigar

Este documento vale para as duas placas, porque o código de rede fica em `shared/`. Quem
mexer em HTTP, no servidor web ou nas tarefas do núcleo 0 deve ler antes.

## 1. O sintoma

- A tela fica toda **azul ciano** por um instante e a placa **reinicia sozinha**.
- Acontecia ao carregar dados em telas pesadas: Radar e Aeroporto, com o mapa de ruas, e
  Futebol, com o placar da ESPN.
- Não acontecia sempre, só quando um servidor parava de mandar dados no meio da resposta.
  Isso é comum com rede Wi-Fi fraca ou servidor lento.

A tela ciano não é a causa. Ela é o efeito: a CPU fica presa, o painel da P4 perde a troca de
quadro, e então o *task watchdog* reinicia a placa.

## 2. A causa: espera "girando" no núcleo 0

O ESP-IDF tem um *task watchdog* de **5 s** (`CONFIG_ESP_TASK_WDT_TIMEOUT_S=5`). Ele vigia
só a **tarefa ociosa do núcleo 0** (IDLE0). Se ela não roda por 5 s, a placa reinicia
(`Task watchdog got triggered ... IDLE0 (CPU 0)`).

No núcleo 0 rodam a tarefa de rede (`worker`) e o servidor web (`web`). Vários trechos do
framework Arduino esperam dados **girando**, isto é, consultam o socket num laço sem dormir:

| Onde (framework) | Espera girando até | Quando acontece |
|---|---|---|
| `HTTPClient::writeToStreamDataBlock` com Content-Length conhecido (HTTPS) | **sem limite**, enquanto a conexão existir | servidor para de mandar o corpo |
| `Stream::timedRead` / `readStringUntil` (linhas de cabeçalho e de tamanho de *chunk*) | o *timeout* do cliente (até 15 s) | linha cortada no meio |
| `WebServer` (`readLineWithLimit`) | 5 s por linha, 10 s para todos os cabeçalhos | navegador lento manda uma linha pela metade, inclusive no envio de foto |

O pior caso é o primeiro. O socket TLS do `NetworkClientSecure` fica em modo **não
bloqueante**, então a leitura devolve "0 bytes" na hora. O laço do `HTTPClient` faz
`ler 0 → stream->write(buf, 0) → delay(0)` sem fim. `delay(0)` e `yield()` só cedem a CPU
para tarefas de prioridade **igual ou maior**, e a ociosa tem prioridade 0. Com a tarefa
`worker` na prioridade 1, a ociosa nunca rodava. O `http.setTimeout()` não interrompe esse
laço.

O HTTP puro, usado pelos Servidores (Beszel na rede local), não tem esse problema:
`NetworkClient::readBytes` faz `delay(2)` enquanto espera.

## 3. O que foi feito (dez/2026)

| Camada | Arquivo | O que faz |
|---|---|---|
| Prioridade das tarefas de rede | `shared/src/services/http_limits.h` (`NET_TASK_PRIORITY = 0`), `core/net_worker.cpp`, `core/web_config.cpp` | `worker` e `web` rodam na prioridade da tarefa ociosa. Com a divisão de tempo do FreeRTOS (`configUSE_TIME_SLICING`), a ociosa roda a cada tick mesmo durante uma espera girando, e o watchdog não dispara. Wi-Fi, lwIP e ESP-Hosted têm prioridade maior e continuam interrompendo essas tarefas como antes. **É a proteção geral, que cobre os três casos da tabela.** |
| Corpo da resposta HTTPS | `shared/src/services/https_fetch.cpp` (`StallGuardStream`) e `http_limits.h` (`HttpStallGuard`) | O destino da cópia recebe cada volta do laço. Numa volta vazia ele cede a CPU por 1 ms (`vTaskDelay(1)`); depois de 3 s sem nenhum byte ele marca erro de escrita e o `HTTPClient` desiste (`HTTPC_ERROR_STREAM_WRITE`). Log: `[http] sem dados por 3s, abortado (N bytes): <url>`. |
| Limite de espera no meio da resposta | `http_limits.h` (`httpStallTimeout()`, `HTTP_MAX_STALL_MS = 3000`) | Depois que os cabeçalhos chegam, o *timeout* do cliente cai para 3 s. Isso limita `timedRead` nas linhas de *chunk*. A conexão e a espera pelos cabeçalhos mantêm o prazo do pedido, porque o servidor do mapa pode levar alguns segundos para gerar a imagem. |
| Servidor web | `core/web_config.cpp` (`webTask`) e `core/app_core.h` (`UiLock`) | O servidor web roda na própria tarefa, no núcleo 0. Antes ele rodava no laço do LVGL, e um envio de foto congelava a tela. Os *handlers* não chamam LVGL; o que eles mudam no estado da interface passa pelo mutex `uiMtx` (`UiLock`), o mesmo que o laço do LVGL segura em `lv_timer_handler`. |

Testes no computador: `shared/test/test_native_http_limits/` (seção 10.7 do README).

### Tentado e desfeito

- **Leitor próprio do corpo HTTP, com decodificador de *chunked* próprio:** quebrou o
  carregamento de Aeroporto, Radar, Céu e F1. Foi revertido; o `writeToStream` do framework
  continua lendo, e só o destino (`StallGuardStream`) mudou.
- **Ler em blocos de 8 KB em vez dos ~1,4 KB do `writeToStream`:** um mapa de 421 KB levou o
  mesmo tempo. O limite é o Wi-Fi mais a decriptação TLS, não a cópia.

## 4. Outras decisões de rede ligadas a isso

- **gzip só na P4** (`https_fetch.cpp`, `services/gzip_header.*`): os pedidos levam
  `Accept-Encoding: gzip`. O JSON chega 5 a 10× menor (ADSB.lol, Open-Meteo, ESPN...) e é
  descompactado pelo decodificador *deflate* da ROM, em blocos de 8 KB, cedendo a CPU entre
  eles. Um bloco grande de uma vez deixa a tela ciano. A S3 pede `identity`: não tem RAM
  interna nem CPU sobrando.
- **Mapas de ruas (Esri World Street Map, JPEG):**

  | Tela | Placa | Tamanho pedido | Área | PSRAM |
  |---|---|---|---|---|
  | Radar | P4 | 666×666 (1:1 com o escopo) | raio configurado (5 a 50 km) | 0,89 MB × 2 |
  | Aeroporto | P4 | **768×768** (era 1024) | 5×5 km | 1,1 MB |
  | Aeroporto | S3 | 1024×1024 | 5×5 km | 2 MB |

  O Aeroporto da P4 passou para 768 px (cerca de 44% menos dados). As ruas desse mapa
  aparecem fracas de propósito, então a perda de nitidez quase não se vê. O Radar ficou
  como estava. Constante: `BASE_PX` em `shared/src/modules/flight_airport/airport_internal.h`.
  Ideia ainda não feita: guardar o JPEG na flash, porque ele só depende do local e do raio.

### Rede parada sem reiniciar: o vigia da rede (dez/2026)

**Sintoma:** a P4 ficou o dia no Clima, aba Horas, com os dados do dia anterior. Sair e entrar
na tela não resolveu; só desligar e ligar. O Clima já pedia dados a cada 10 min.

**Causas possíveis no código** (o log se perdeu ao desligar, então não dá para dizer qual foi):

- a tarefa `worker` presa numa chamada que não volta. O watchdog não pega isso se a tarefa
  espera *dormindo*. A marca "pedido em andamento" nunca é limpa e todo pedido novo da tela é
  descartado;
- todas as conexões falhando com o Wi-Fi "conectado". Só havia reconexão com o Wi-Fi caído.

**O que foi feito** (`shared/src/core/net_watch.*`, regras puras em `net_watch_policy.h`):

| Situação | Ação |
|---|---|
| `worker` sem dar sinal por 3 min | reinicia a placa |
| conexões HTTPS só falhando há 5 min (3 ou mais tentativas) | reconecta o Wi-Fi |
| idem, há 20 min | reinicia a placa, **uma vez por queda** (a internet pode estar fora) |
| Wi-Fi salvo fora do ar há 20 min | reinicia a placa, uma vez por queda |

Depois desse reinício a placa volta à **mesma tela**, e o log do boot mostra
`Reinício de recuperação da rede: <motivo>` (guardado na RAM do RTC). Uma resposta de servidor,
mesmo de erro (HTTP 429, 500), conta como rede funcionando. A tela Servidores (HTTP local) não
entra na conta de falhas.

Também mudou o descarte de pedidos repetidos (`screen_manager.cpp`): ele vale por visita. Um
pedido que sobrou da visita anterior não bloqueia mais o da visita nova.

Código novo que ocupe a tarefa de rede por mais de 3 min sem usar `httpsFetch()` precisa chamar
`netWatchBeat()`.

Testes: `shared/test/test_native_net_watch/`. Na placa (S3), com falha provocada e tempos curtos,
os dois casos se recuperaram.

## 5. Como investigar um reinício

### 5.1 O motivo no log

Na P4, o log do boot (página `/log`) mostra `Reset anterior: <motivo>`:

- `TASK_WDT`: watchdog de tarefa.
- `PANIC`: erro fatal.
- `software`: reinício pedido pelo app.
- `power-on`: ligada na energia.

Se o app reiniciou de propósito, por exemplo por causa da proteção da troca de quadro, também
aparece `Antes do reinício: ...`.

### 5.2 Ler o core dump

As duas placas gravam um *core dump* (ELF) na flash a cada travamento:

| Placa | Partição `coredump` |
|---|---|
| P4 | `0x1FF0000`, 64 KB |
| S3 | `0x7f0000`, 64 KB |

Ler a partição **reinicia a placa** (o esptool usa o reset):

```bash
esptool --chip esp32p4 -p /dev/cu.usbmodemXXXX read-flash 0x1FF0000 0x10000 coredump.bin
```

```bash
strings -n 6 coredump.bin | grep -A3 "ESP_PANIC_DETAILS"
```

Se a partição estiver toda `0xFF`, não houve travamento desde que ela foi apagada. Os
`strings` já mostram o motivo (`Task watchdog got triggered ... IDLE0`) e os textos que
estavam na memória, como a URL que estava sendo baixada.

### 5.3 Backtrace

Se o ELF do build é exatamente o gravado, use o `esp-coredump` (pacote pip `esp-coredump`):

```bash
esp-coredump info_corefile -t raw -c coredump.bin esp32-p4/.pio-docker/build/nextneo-vista/nextneo-vista.elf
```

Se ele recusar porque o SHA é diferente, a pilha ainda tem os endereços de retorno.
Extraia-os com `tools/coredump_scan.py` (precisa de `pyelftools`) e traduza com o
`addr2line` do toolchain, que está no volume Docker:

```bash
python tools/coredump_scan.py esp32-p4/.pio-docker/build/nextneo-vista/nextneo-vista.elf coredump.bin
```

```bash
docker run --rm -v nnv-platformio:/opt/platformio -v "$PWD/esp32-p4/.pio-docker/build/nextneo-vista":/b nextneo-vista-pio:<tag> sh -c '/opt/platformio/packages/toolchain-riscv32-esp*/bin/riscv32-esp-elf-addr2line -pfiaC -e /b/nextneo-vista.elf <endereços da 2ª linha SEG>'
```

Na S3 o toolchain é o `toolchain-xtensa-esp32s3` e o `addr2line` é o
`xtensa-esp32s3-elf-addr2line`. A tarefa que estava rodando costuma ser a primeira pilha
longa: nela aparecem `_panic_handler` e o caminho até o travamento (por exemplo
`workerTask → footballFetch → fetchOnce → HTTPClient::writeToStream → ... → lwip_recv`).

### 5.4 Depois de investigar

Apague a partição para o próximo dump ser só do travamento novo:

```bash
esptool --chip esp32p4 -p /dev/cu.usbmodemXXXX erase-region 0x1FF0000 0x10000
```

## 6. Regras para código novo

1. Toda chamada HTTPS passa por `httpsFetch()` (`services/https_fetch.h`). Não crie um
   `HTTPClient` com `NetworkClientSecure` por fora: a proteção do corpo fica lá.
2. Tarefa nova que lê rede ou fica num laço no núcleo 0: use `NET_TASK_PRIORITY`, ou durma
   (`vTaskDelay`) a cada volta. `yield()` e `delay(0)` **não** deixam a ociosa rodar.
3. Processamento longo no núcleo 0 (descompactar, decodificar imagem, montar JSON grande):
   ceda a CPU em blocos (`vTaskDelay(1)`), como o `gunzipBody`.
4. *Handler* da página web que mexe em estado da interface: envolva em `UiLock`.
