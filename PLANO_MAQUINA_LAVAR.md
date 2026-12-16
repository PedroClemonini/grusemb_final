# Plano — Simulador de Máquina de Lavar (ESP32 + FreeRTOS)

Base: projeto `bebedouro_filtro_gu3068935` (ESP-IDF 6.1, alvo `esp32`) e placa
`kicad-av1/Avaliacao_1` (ESP32 DevKit V1, U2).

---

## 1. Pinagem real da placa (extraída do netlist do KiCad)

| Componente | Rede | GPIO | Ligação física | Nível ativo |
|---|---|---|---|---|
| BT1 (botão) | BT1 | **34** | botão → 3,3 V, R13 10k pull-down | **ALTO** |
| BT2 (botão) | BT2 | **35** | botão → 3,3 V, R14 10k pull-down | **ALTO** |
| S1 TL2285EE (botão trava, DPDT on-on com retenção) | BT3 | **39** (SENSOR_VN) | comum → GPIO, posições → 3,3 V / GND | **BAIXO** = travado (definido na bancada) |
| RV1 potenciômetro | POT | **36** (SENSOR_VP) = ADC1_CH0 | divisor 3,3 V–GND | — |
| LED vermelho D2 | LD_R | **18** | 3,3 V → 220 Ω → LED → GPIO | **BAIXO** |
| LED amarelo D5 | LD_Y | **19** | idem | **BAIXO** |
| LED verde D6 | LD_G | **23** | idem | **BAIXO** |
| Buzzer BZ1 (5 V) | BUZ | **4** | R4 → BC547 (Q4) | ALTO |
| DHT11 (J7) | DHT | **27** | R20 10k pull-up | — |
| OLED (J6) | I2C_SDA_DIS / SCL_DIS | **26 / 25** | pull-ups 4k7, **sem pino RST** | — |
| Expansão I2C (J4) | I2C_SDA / SCL | 21 / 22 | pull-ups 4k7 | — |
| Relé K2 12 V (J2) | RELAY_CTRL | **33** | PC817 (U6) → BC547 → bobina | ALTO |
| MOSFET IRF3205 24 V (J3) | MOSFET_CTRL | **32** | PC817 (U7) → gate | ALTO |
| UART externa (J5) | UART_RX / TX | 16 / 17 | conector 4 pinos | — |

> Relé e MOSFET não estão na lista de componentes, mas estão na placa: dá para
> usar o relé como **válvula de água / bomba** e o MOSFET (PWM) como **motor do tambor**.

---

## 2. O que já existe no código e o que precisa mudar

| Arquivo | Estado | O que fazer |
|---|---|---|
| `main.c` | Só pisca GPIO2 | Reescrever: criar filas, mutexes, semáforos e tasks |
| `main.h` | Vazio | Virar `app_types.h` (enums, struct de status, handles compartilhados) |
| `buttons.c/h` | Pinos **36/39**, pull-up interno, ativo **baixo**, leitura por polling | Pinos **34/35**, sem pull interno (34–39 não têm), ativo **alto**, interrupção + fila |
| `button_lock.c` | **Vazio** (mas está no CMake) | Implementar trava em GPIO39 com ISR + semáforo binário |
| `leds.c/h` | Pinos **17/16/4**, enum de temperatura do bebedouro | Pinos **18/19/23** (ativo baixo está certo), API genérica + padrões de pisca |
| `buzzer.c/h` | Pino **23** (é o LED verde!), `buzzer_beep()` bloqueia quem chama | Pino **4**, virar task com fila de sons |
| `potentiometer.c/h` | Canal **ADC1_CH4 (GPIO32 = MOSFET!)**, mapeia 50–1000 ml | Canal **ADC1_CH0 (GPIO36)**, média móvel, mapear para RPM ou nível |
| `dht11.c/h` | Driver funciona, mas sem pino definido e com espera ativa sem proteção | Pino 27, `vTaskDelay` no pulso de 18 ms e seção crítica só na leitura dos bits |
| `ssd1306_esp32.c` + `include/` | SDA **4** / SCL **15** / RST **16**, I2C a **700 kHz** | SDA **26** / SCL **25**, sem RST, 400 kHz, mutex no barramento |
| `include/ssd1306.h` | Tem um **`s` solto** antes de `void ssd1306_init();` | Remover (erro de compilação) |
| `ssd1306_esp32.c` | `#include "ssd1366.h"` (arquivo não existe) | Trocar para `"ssd1306.h"` (erro de compilação) |

Observações:
- Conflitos de pino atuais: OLED (4, 16) colide com LEDs (4, 16); buzzer (23) cai no LED verde da placa; POT (32) cai no controle do MOSFET.
- O driver do OLED usa a API **legada** `driver/i2c.h`. No IDF 6.x o caminho certo é `driver/i2c_master.h` (componente `esp_driver_i2c`); vale migrar junto com a troca de pinos.
- **Errata ESP32 (GPIO36/39):** quando o ADC1 está ligado, GPIO36 e GPIO39 sofrem um pull-down de ~80 ns que gera **interrupções falsas**. Como o POT usa ADC1 (GPIO36) e a trava está em GPIO39, a ISR da trava deve só sinalizar o semáforo, e a task **confirma o nível** depois de ~20 ms antes de agir.

---

## 3. Papel de cada componente na máquina de lavar

| Componente | Função |
|---|---|
| **BT1 (GPIO34)** | **Programa**: alterna Rápido → Normal → Pesado → Delicado (só em espera) |
| **BT2 (GPIO35)** | **Iniciar / Pausar / Retomar**. Pressão longa (> 2 s) = **cancelar** |
| **Botão trava S1 (GPIO39)** | **Porta travada**. Só inicia com a porta travada; destravar no meio do ciclo = pausa imediata, motor e válvula desligados, alarme |
| **POT (GPIO36)** | Em espera: ajusta a **centrifugação (400–1200 rpm)**. Durante a centrifugação: define o duty do PWM do motor (se usar o MOSFET) |
| **DHT11 (GPIO27)** | **Temperatura da água/ambiente** e **umidade**. Temperatura > 40 °C → erro de superaquecimento; umidade > 90 % → alerta de “vazamento” (simulado) |
| **OLED (GPIO26/25)** | Tela de status: programa, fase, tempo restante, rpm, temperatura/umidade, porta, mensagens de erro |
| **LED verde** | Pronta / ciclo concluído |
| **LED amarelo** | Em operação: pisca lento na lavagem, médio no enxágue, rápido na centrifugação |
| **LED vermelho** | Porta destravada, pausa (pisca) ou erro (fixo) |
| **Buzzer (GPIO4)** | Bipe curto a cada tecla, bipe duplo ao iniciar, melodia no fim, alarme intermitente em erro |
| Relé (GPIO33) — opcional | Válvula de entrada / bomba de drenagem |
| MOSFET (GPIO32) — opcional | Motor do tambor com PWM (frequência baixa, ~500 Hz–1 kHz, por causa do PC817) |

### Máquina de estados

```
          BT1 (programa) / POT (rpm)
              ┌──────┐
              ▼      │
 ┌────────┐  BT2 + porta travada  ┌───────────┐   ┌──────────┐   ┌──────────┐   ┌──────────────┐   ┌───────────┐   ┌──────────┐
 │ ESPERA │ ────────────────────► │ ENCHENDO  │──►│ LAVAGEM  │──►│ ENXÁGUE  │──►│ CENTRIFUGAÇÃO│──►│ DRENAGEM  │──►│ CONCLUÍDO│
 └────────┘                       │ relé ON   │   │ motor ↔  │   │ motor ↔  │   │ PWM = POT    │   │ relé ON   │   └────┬─────┘
     ▲                            └───────────┘   └──────────┘   └──────────┘   └──────────────┘   └───────────┘        │
     │                                   │ BT2 ou porta destravada                    │                                 │
     │                                   ▼                                            ▼                                 │
     │                              ┌─────────┐  BT2 + porta travada → volta à fase  ┌──────┐                           │
     │                              │ PAUSADO │ ◄────────────────────────────────── │ ERRO │ (superaquecimento,        │
     │                              └─────────┘                                      └──────┘  vazamento, sensor falhou)│
     └───────────────── BT2 longo (cancelar) / porta destravada após concluir ──────────────────────────────────────────┘
```

Durações simuladas (segundos, para a apresentação):

| Programa | Enchimento | Lavagem | Enxágue | Centrifugação | Drenagem |
|---|---|---|---|---|---|
| Rápido | 5 | 15 | 10 | 10 | 5 |
| Normal | 5 | 30 | 20 | 20 | 5 |
| Pesado | 8 | 45 | 30 | 30 | 8 |
| Delicado | 5 | 20 | 20 | 5 (rpm máx. 600) | 5 |

---

## 4. Arquitetura FreeRTOS

### Tasks

| Task | Prio | Núcleo | Período / gatilho | Responsabilidade |
|---|---|---|---|---|
| `door_task` | 12 | 1 | `sem_door` (ISR GPIO39) | Confirma o nível após 20 ms; se destravou em ciclo, **desliga relé e motor na hora** e envia `EVT_DOOR_OPEN` |
| `input_task` | 10 | 1 | `q_btn_isr` (ISR GPIO34/35) | Debounce de 30 ms, detecta pressão curta/longa, envia `EVT_BTN_*` |
| `fsm_task` | 8 | 1 | `q_events` + `vTaskDelayUntil` 100 ms | Máquina de estados, contagem do tempo, aciona relé/motor, escreve `g_status` |
| `buzzer_task` | 6 | 0 | `q_buzzer` | Toca padrões sem bloquear quem pediu |
| `sensor_task` | 5 | 0 | 100 ms (POT) / 2 s (DHT11) | Lê sensores, atualiza `g_status`, envia `EVT_OVERTEMP` / `EVT_LEAK` |
| `led_task` | 4 | 0 | 50 ms | Lê o status e gera os padrões de pisca |
| `display_task` | 3 | 0 | 250 ms | Copia o status e desenha no OLED |
| `log_task` | 2 | 0 | `q_log` + 10 s | Único escritor dos logs da aplicação; relatório periódico de tasks/stack/heap |

A trava tem a prioridade mais alta de propósito: é a função de segurança e tem que
preemptar qualquer outra task (bom ponto para demonstrar preempção na apresentação).

### Primitivas de sincronização

| Objeto | Tipo | Quem dá / quem pega | Por quê |
|---|---|---|---|
| `mtx_status` | **Mutex** | fsm, sensor (escrevem) / display, led, log (leem) | Protege `machine_status_t`. Herança de prioridade evita inversão. Leitores copiam a struct e soltam o mutex logo |
| `mtx_i2c` | **Mutex** | display (e qualquer driver no J4) | Barramento I2C compartilhado |
| `sem_door` | **Semáforo binário** | ISR GPIO39 → `door_task` | Padrão “ISR adiada”: a ISR só faz `xSemaphoreGiveFromISR` |
| `sem_cycle_done` | **Semáforo binário** | fsm → buzzer/log | Sinaliza fim de ciclo (alternativa: event group) |
| `q_btn_isr` | Fila (`gpio_num_t`) | ISR GPIO34/35 → input | Sabe qual botão disparou |
| `q_events` | Fila (`app_event_t`) | input, door, sensor → fsm | Toda mudança de estado passa por um só lugar |
| `q_buzzer` | Fila (`buzzer_pattern_t`) | qualquer task → buzzer | Som assíncrono |
| `q_log` | Fila (`log_msg_t`) | qualquer task → log | Log centralizado com timestamp, task de origem e nível |
| `eg_machine` (opcional) | Event group | fsm / door / sensor | Bits `DOOR_LOCKED`, `RUNNING`, `ERROR`, `SENSORS_OK` para quem só precisa esperar condição |

```
  GPIO34/35 ISR ──q_btn_isr──► input_task ─┐
  GPIO39 ISR ────sem_door────► door_task ──┼──q_events──► fsm_task ──► relé / motor PWM
                     sensor_task ──────────┘      │            │
                         │                        │            ├──q_buzzer──► buzzer_task
                         └────── mtx_status ──────┴── g_status ┤
                                                               ├──► led_task
                                                  mtx_i2c ─────┴──► display_task ──► OLED
                todas as tasks ──q_log──► log_task ──► UART0 (monitor) [+ UART2 no J5]
```

### Logs

- Cada módulo com sua TAG: `FSM`, `DOOR`, `INPUT`, `SENSOR`, `DISPLAY`, `BUZZER`, `LOG`.
- Níveis usados com critério: `ESP_LOGI` transições de estado, `ESP_LOGW` pausa/porta, `ESP_LOGE` erros, `ESP_LOGD` leituras brutas (ADC, DHT).
- `esp_log_level_set("SENSOR", ESP_LOG_WARN)` para silenciar módulos ruidosos na apresentação.
- `log_task` a cada 10 s imprime: estado atual, `uxTaskGetStackHighWaterMark()` de cada task, `esp_get_free_heap_size()` e, se habilitado, `vTaskList()` / `vTaskGetRunTimeStats()`.
  - Habilitar em `idf.py menuconfig` → Component config → FreeRTOS → Kernel: `configUSE_TRACE_FACILITY`, `configUSE_STATS_FORMATTING_FUNCTIONS` e `configGENERATE_RUN_TIME_STATS` (hoje estão desligados no `sdkconfig`).
- Opcional: espelhar os logs na UART2 (J5, GPIO16/17), já que a `log_task` é a única que escreve nela, então não precisa de mutex.

---

## 5. Estrutura de arquivos proposta

```
main/
  main.c            chama app_rtos_init(), inicializa drivers, cria tasks
  app_types.h       enums (estado, programa, evento), machine_status_t, handles extern
  app_rtos.c        cria filas/mutexes/semaforos/event group; app_status_get/lock/unlock
  washer_fsm.c/h    fsm_task
  buttons.c/h       BT1/BT2: ISR + input_task
  button_lock.c/h   S1: ISR + door_task
  leds.c/h          LEDs + led_task
  buzzer.c/h        PWM LEDC timer0 + buzzer_task
  potentiometer.c/h ADC1_CH0 + média móvel
  dht11.c/h         driver (pino 27)
  sensors.c/h       sensor_task (POT + DHT11)
  display.c/h       display_task sobre o ssd1306
  actuators.c/h     relé GPIO33 + motor PWM GPIO32 (LEDC timer1)
  logger.c/h        log_task + macro APP_LOG()
```

---

## 6. Ordem de implementação

> **Situação em 10/12/2026:** passos 1 a 9 implementados. Ciclo completo testado na placa com
> botões, porta e falhas simulados por software e saídas desligadas. Falta o passo 10 (bancada).
>
> Diferenças em relação ao plano:
> - O OLED continua na API legada `driver/i2c.h`, que funciona no IDF 6.1 (só gera um aviso).
> - A UART2 (J5) e as estatísticas `vTaskList` não foram usadas; o relatório de 10 s mostra a pilha livre de cada task.
> - Para rodar sem relé e motor: `ACTUATORS_ENABLED 0` em `main/actuators.c`.

1. Corrigir os dois erros de compilação do OLED e acertar **todos os pinos** conforme a tabela da seção 1.
2. `app_types.h` + `main.c` criando filas, mutexes e semáforos (ainda sem lógica).
3. `logger` primeiro, para todo o resto já sair logado.
4. `buttons` + `button_lock` com ISR; testar só com logs.
5. `buzzer_task` e `led_task`.
6. `fsm_task` com as fases e os tempos.
7. `sensor_task` (POT, depois DHT11 com seção crítica).
8. `display_task` (migrar para `i2c_master.h` aqui).
9. Atuadores (relé/MOSFET) por último, já com a trava de segurança testada.
10. Testes de apresentação: abrir a porta no meio da centrifugação, aquecer o DHT11 com a mão, girar o POT durante a centrifugação, cancelar com pressão longa.

## 7. A confirmar na bancada

- ~~Posição do S1 que corresponde a “travado”~~: nível **baixo** no GPIO39.
- Se o buzzer é **ativo** (só liga/desliga) ou **passivo** (precisa de PWM em frequência). O driver atual assume passivo.
- Endereço do OLED (0x3C no código; alguns módulos vêm em 0x3D).
