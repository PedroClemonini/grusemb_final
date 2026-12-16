# Contexto — Seleção do tipo de lavagem pelo potenciômetro

Projeto: simulador de máquina de lavar em ESP32 + FreeRTOS (ESP-IDF), placa
`Avaliacao_1`. Plano geral em `PLANO_MAQUINA_LAVAR.md`.

## Objetivo da mudança

Antes, o potenciômetro (RV1, GPIO36 = ADC1_CH0) ajustava o **rpm da centrifugação**
(400–1200 rpm), e o **BT1** trocava entre 4 programas (`wash_program_t`:
RAPIDO, NORMAL, PESADO, DELICADO).

Agora:

- O **potenciômetro escolhe o tipo de lavagem**, entre 7 opções (`wash_types_t`).
- O **rpm da centrifugação é fixo por tipo**, definido na tabela `k_programs`.
- O tipo escolhido aparece no **OLED** com uma régua de posição.

## Novo enum (`main/include/app_types.h`)

```c
typedef enum {
    WASH_TYPE_DAY_BY_DAY = 0,
    WASH_TYPE_FAST,
    WASH_TYPE_DELICATE,
    WASH_TYPE_STRONG,
    WASH_TYPE_WHITE_CLOTHES,
    WASH_TYPE_REMOVE_STAIN,
    WASH_TYPE_ECO,
    WASH_TYPE_COUNT
} wash_types_t;
```

Ele substitui o antigo `wash_program_t`. O campo `machine_status_t.program` agora é
`wash_types_t`.

## Faixas do ADC

O ADC é de 12 bits (0..4095), dividido em 7 faixas iguais de 585 contagens
(`(POT_ADC_MAX + 1) / WASH_TYPE_COUNT`).

| Tipo | ADC (raw) | ≈ Tensão | Nome no OLED | Centrifugação |
|---|---|---|---|---|
| DAY_BY_DAY | 0 – 584 | 0,00 – 0,47 V | `DIA A DIA` | 1000 rpm |
| FAST | 585 – 1169 | 0,47 – 0,94 V | `RAPIDO` | 1000 rpm |
| DELICATE | 1170 – 1754 | 0,94 – 1,41 V | `DELICADO` | 600 rpm |
| STRONG | 1755 – 2339 | 1,41 – 1,89 V | `PESADO` | 1200 rpm |
| WHITE_CLOTHES | 2340 – 2924 | 1,89 – 2,36 V | `BRANCAS` | 1000 rpm |
| REMOVE_STAIN | 2925 – 3509 | 2,36 – 2,83 V | `MANCHAS` | 1000 rpm |
| ECO | 3510 – 4095 | 2,83 – 3,30 V | `ECO` | 800 rpm |

### Histerese

Com o botão parado numa fronteira, o ruído do ADC faria o tipo ficar pulando entre
dois valores. Por isso o tipo atual só muda quando a leitura sai da faixa dele
**alargada `POT_HYST` (80) contagens para cada lado**.

Exemplo com o tipo atual `FAST` (585–1169):

- A faixa mantida vai de 505 a 1249.
- Uma leitura de 1200 continua `FAST`. Uma de 1260 passa para `DELICATE`.
- Para voltar a `FAST`, a leitura precisa cair abaixo de 1090.

Na primeira chamada, `current = WASH_TYPE_COUNT` (valor inválido) pula a histerese.
Assim a primeira leitura define o tipo direto pela posição do botão.

A leitura 4095 dá `4095 / 585 = 7`, que está fora do enum. Por isso ela é presa em
`WASH_TYPE_COUNT - 1` (ECO).

## Fluxo de dados

```
sensor_task (100 ms)                      fsm_task (tick 100 ms)              display_task (250 ms)
  potentiometer_read_raw()
  media movel (4 amostras)
  potentiometer_raw_to_type(raw, tipo)
  -> g_status.pot_type  ----------------->  sync_knob(): em IDLE,
     g_status.pot_raw                        se pot_type != fsm.program:
                                             fsm.program = pot_type, BUZ_KEY
                                           publish() -> g_status.program --->  render(): "Prog: X"
                                                                               put_selector(): "[--#----]  3/7"
```

Regra mantida: **só a `fsm_task` altera `fsm.program`**. A `sensor_task` grava só a
posição do botão (`pot_type`), num campo separado. Isso evita que o `publish()` da
FSM e o sensor briguem pelo mesmo campo.

Durante o ciclo, trocar o programa **pausa a máquina** (motor e relé desligados). O BT2
inicia o programa novo do enchimento. A troca só vale com o botão parado por `KNOB_SETTLE_MS` (1 s), para girar por
várias faixas contar como uma troca só. Voltar ao programa original antes disso não muda nada.
Em PAUSADO ou ERRO, a troca também vale, e a máquina continua parada até o BT2.

## O que já foi feito (por arquivo)

| Arquivo | Mudança |
|---|---|
| `app_types.h` | Novo enum `wash_types_t`. Em `machine_status_t`: `program` virou `wash_types_t`, entrou `pot_type`, e o `spin_rpm` do status saiu. |
| `app_rtos.c` | `app_program_name()` com os 7 nomes. `g_status.program` começa em `WASH_TYPE_DAY_BY_DAY`. |
| `potentiometer.h/.c` | `POT_ADC_MAX`, `POT_HYST` e `potentiometer_raw_to_type()` com histerese. `potentiometer_raw_to_rpm()` e `POT_RPM_MIN/MAX` foram removidos. |
| `sensors.c` | `pot_update()` calcula o tipo e grava `pot_type` e `pot_raw` no status. |
| `washer_fsm.c` | `k_programs` com 7 entradas e um rpm fixo por tipo (campo `spin_rpm`). Novos `washer_program_rpm()` e `sync_knob()`, este chamado no início do `tick()`. |
| `washer_fsm.h` | Declaração de `washer_program_rpm()`. |
| `display.c` | Novo `put_selector()`. A tela IDLE mostra programa, régua, tempo, centrifugação e sensores. |

Tela IDLE esperada:

```
MAQUINA DE LAVAR

Prog: MANCHAS
[-----#-]  6/7
Tempo:  02:06
Centr: 1000 rpm
24C  55% umid
BT2 = iniciar
```

## Correções de compilação (feitas)

O projeto compila sem erros no ESP-IDF 6.1. O único aviso é o do driver I2C legado
no `ssd1306_esp32.c`, que já existia antes e não tem relação com esta mudança.

1. **`potentiometer.h`**: incluído `app_types.h`, por causa do `wash_types_t`. Os
   parâmetros ganharam os nomes `adc_raw` e `current_type`.
2. **`potentiometer.c`**: `potentiometer_raw_to_type()` passou a usar os mesmos
   nomes (`adc_raw`, `current_type`) no corpo todo.
3. **`sensors.c`**: saiu o bloco antigo, que gravava `spin_rpm`. Agora há um só
   `app_status_lock()`, que grava `pot_raw` e `pot_type`.
4. **`app_rtos.c`**: saiu `g_status.spin_rpm = 800;`. O `memset` já deixa
   `pot_type = 0` (DAY_BY_DAY), igual ao programa inicial.
5. **`logger.c`**: o relatório mostra `pot=<leitura do ADC>` no lugar de `rpm=`.
   Isso ajuda a calibrar `POT_HYST` com o botão parado.
6. **`washer_fsm.c` / `.h`**: `washer_effective_rpm()` foi removida. A
   centrifugação usa `cfg->spin_rpm` em `motor_target()`, e o display usa
   `washer_program_rpm()` também na tela de ciclo.
7. **`washer_fsm.c`**: `sync_knob()` foi movida para antes do `tick()`.

## Decisões tomadas

- **BT1 não troca mais o programa.** Quem escolhe o programa é o potenciômetro.
  Em `EVT_BTN_PROGRAM` (`washer_fsm.c`), o BT1 só tira a máquina da tela de ciclo
  concluído (DONE → IDLE). Em qualquer outro estado, responde com `BUZ_DENY`. O
  cabeçalho do `main.c` também foi atualizado.
- **`max_rpm` virou `spin_rpm`** em `program_cfg_t`, porque agora é o rpm fixo da
  centrifugação, não um limite.

## Em aberto

- **Ordem no botão**: hoje segue a ordem do enum. Para seguir a intensidade, basta
  reordenar o enum (por exemplo: DELICADO → ECO → RAPIDO → DIA A DIA → BRANCAS →
  PESADO → MANCHAS).

## Como testar na placa

1. Compilar e gravar: `idf.py build flash monitor`.
2. Com a máquina em IDLE, girar o RV1 de ponta a ponta. Os 7 tipos devem aparecer
   em ordem, com um bipe a cada troca, e a régua `[#------]` deve andar.
3. Parar o botão em cima de uma fronteira. O tipo não pode ficar alternando. Se
   alternar, aumentar `POT_HYST`: ele deve ser maior que a oscilação de pico a pico
   do `pot_raw` com o botão parado.
4. Iniciar um ciclo (BT2) e girar o botão. Cerca de 1 s depois de parar, a máquina
   deve pausar, com um bipe, e o BT2 deve iniciar o programa novo do enchimento. Sem mexer
   no botão, o ciclo deve ir até o fim sem pausar.
5. Na centrifugação, o OLED deve mostrar o rpm fixo do programa.

Observação sobre o hardware: com a atenuação de 12 dB e sem calibração, o ADC do
ESP32 lê 0 abaixo de uns 0,1 V e já chega a 4095 por volta de 3,1 V. Por isso as
faixas das pontas (DIA A DIA e ECO) ficam um pouco menores no curso físico do
botão. Se isso incomodar, dá para trocar a divisão por uma tabela de limites
ajustada à mão.

---

# BLE — passo 1: publicar o status (feito)

Objetivo final: uma interface gráfica (página Web Bluetooth) que mostra e controla a
lavadora. Este passo só **publica o status**. Nenhum comando remoto chega à FSM ainda.

## Configuração

- `sdkconfig`: `CONFIG_BT_ENABLED=y`, controlador só BLE
  (`CONFIG_BTDM_CTRL_MODE_BLE_ONLY`) e pilha **NimBLE** (`CONFIG_BT_NIMBLE_ENABLED`),
  sem Bluedroid. As mesmas opções estão em `sdkconfig.defaults`, para o caso de o
  `sdkconfig` ser regenerado.
- `main/CMakeLists.txt`: novo `ble_status.c`, e `bt` + `nvs_flash` nos REQUIRES.
- O firmware passou para ~514 KB e cabe com folga na partição `factory` de 1 MB.

## Arquivos

| Arquivo | O que faz |
|---|---|
| `ble_status.h` | UUIDs, layout do pacote, `ble_status_init()` / `ble_status_start()` |
| `ble_status.c` | Anúncio, serviço GATT, eventos de conexão e a `ble_task` |
| `main.c` | `nvs_init()` (o rádio guarda a calibração na NVS), `ble_status_init()` na inicialização e `ble_status_start()` por último |
| `app_types.h` | `TASK_BLE_PRIO 3`, `TASK_BLE_STACK 3072`, no `CORE_IO` |

## Como funciona

```
ble_task (CORE_IO, a cada 250 ms)
  app_status_get() -> build_packet() -> copia em s_last_packet -> should_notify()? -> ble_gatts_chr_updated()
                                                                       |
host task da NimBLE                                                    v
  leitura / notify -> status_access() copia s_last_packet para o celular  <-+
```

- A `ble_task` só **lê** `g_status`. Como não manda nada pela `q_events`, não
  interfere no controle.
- A `ble_task` e a host task da NimBLE dividem só o último pacote (`s_last_packet`),
  protegido por `s_packet_mux`.
- Quando o celular assina o notify, recebe o estado atual na hora.
- Ao desconectar, a placa volta a anunciar sozinha.

## Protocolo

- Nome no anúncio: **`Lavadora-ESP32`**. O UUID do serviço vai na resposta ao scan,
  porque não cabe junto com o nome nos 31 bytes do anúncio.
- Serviço: `6e5a0001-7d3c-4b8e-9f21-3a1c5d0e8b10`
- Característica **Status**: `6e5a0002-7d3c-4b8e-9f21-3a1c5d0e8b10`, read + notify,
  18 bytes, little-endian:

| Byte | Campo | Tipo |
|---|---|---|
| 0 | versão do protocolo (1) | u8 |
| 1 | estado (`wash_state_t`: 0 ESPERA, 1 ENCHENDO, 2 LAVAGEM, 3 ENXAGUE, 4 CENTRIFUGA, 5 DRENAGEM, 6 CONCLUIDO, 7 PAUSADO, 8 ERRO) | u8 |
| 2 | estado para retomar (em PAUSADO / ERRO) | u8 |
| 3 | programa (`wash_types_t`, 0..6) | u8 |
| 4 | erro (`app_error_t`: 0 nenhum, 1 superaquec., 2 vazamento, 3 sensor, 4 porta) | u8 |
| 5 | flags: bit0 porta travada, bit1 relé ligado, bit2 sensores ok | u8 |
| 6 | motor, % de PWM | u8 |
| 7 | posição do botão (`wash_types_t`) | u8 |
| 8–9 | tempo restante da fase (s) | u16 |
| 10–11 | tempo restante total (s) | u16 |
| 12–13 | temperatura × 10 (°C) | i16 |
| 14–15 | umidade × 10 (%) | u16 |
| 16–17 | leitura do ADC do POT (0..4095) | u16 |

O ruído do ADC muda o `pot_raw` quase sempre, então ele sozinho não dispara envio. A
`should_notify()` só notifica se mudar algum dos outros campos, se o `pot_raw` andar
`BLE_POT_STEP` (40) contagens ou mais, ou se passarem `BLE_HEARTBEAT_MS` (2 s) sem envio. Esse
último caso mantém o gráfico do painel vivo: ele para depois de 3 s sem pacote.

## Como testar (app nRF Connect)

1. Gravar: `idf.py -p /dev/ttyUSB0 flash monitor`. No log deve aparecer
   `BLE: Anunciando como "Lavadora-ESP32"`.
2. No nRF Connect: Scan → `Lavadora-ESP32` → Connect.
3. Abrir o serviço `6E5A0001-…` e tocar na seta tripla da característica
   `6E5A0002-…` para ligar o notify.
4. Girar o POT: o byte 3 (programa) e os bytes 16–17 (ADC) mudam. Travar a porta
   liga o bit 0 do byte 5.

## Próximos passos

2. ~~Página Web Bluetooth com o painel ao vivo~~ (feito, ver abaixo).
3. Característica **Comando** (write) + eventos `EVT_REMOTE_*` na FSM. Antes,
   decidir quem escolhe o programa (POT ou app), porque o `sync_knob()` desfaz
   uma escolha feita pelo app.
4. Extras: gráficos, histórico, editor de programas na NVS.

---

# BLE — passo 2: painel Web Bluetooth (feito)

Uma página só, `web/index.html`, sem dependências externas (funciona offline). Por
enquanto ela **só lê**: não manda comando nenhum para a placa.

## O que mostra

- **Ciclo**: uma **máquina de lavar animada** (detalhes abaixo), o estado atual, o
  tempo restante (em espera, a duração do programa) e a linha do tempo das 5 fases,
  com o tempo de cada uma.
- **Alertas**: faixa vermelha em ERRO, ou em PAUSADO por um motivo (porta aberta etc.).
- **Programas**: os 7 tipos com tempo e rpm. O escolhido fica destacado. Durante o
  ciclo, um contorno tracejado marca a posição atual do botão, quando ela é outra.
- **Sensores**: temperatura e umidade, com barras até os limites (40 °C / 90%), e o
  estado da porta, do relé (válvula ou bomba) e do DHT11.
- **Motor**: PWM atual e um gráfico dos últimos 2 min (motor % e temperatura). Dá para
  ver o bate-e-para da lavagem e a centrifugação.
- **Diagnóstico**: régua do ADC com as 7 faixas, posição do botão, versão do
  protocolo, pacotes por segundo e tempo desde o último pacote.
- **Eventos**: histórico das mudanças de estado, programa, porta e erros.
- **Demonstração**: simula um ciclo acelerado 4x, montando o mesmo pacote de 18 bytes.
  Serve para mexer na interface sem a placa.

## Como abrir

O Web Bluetooth exige **Chrome ou Edge** e um **contexto seguro** (`localhost` ou `https`):

```bash
cd /home/tmribeiro/maquina_de_lavar && python3 -m http.server 8000 -d web
```

Depois abra `http://localhost:8000` no Chrome, clique em **Conectar** e escolha
`Lavadora-ESP32`. Essa configuração também está em `.claude/launch.json`, com o nome
`painel-ble`.

- **Linux**: se aparecer o aviso de que não há Web Bluetooth, ligue
  `chrome://flags/#enable-experimental-web-platform-features` e reinicie o Chrome.
- **Celular Android**: o Chrome do celular não acessa o `localhost` do PC. Há duas saídas:
  - Com o cabo USB, rode `adb reverse tcp:8000 tcp:8000` e abra `http://localhost:8000`
    no celular.
  - Publique a pasta `web/` num endereço `https` (por exemplo, GitHub Pages).
- **iPhone**: o Safari não tem Web Bluetooth.

## Detalhes de implementação

- As constantes do protocolo (UUIDs, flags, nomes dos estados e erros) **espelham**
  `ble_status.h` e `app_types.h`.
- A tabela `PROGRAMS` **espelha** `k_programs` de `washer_fsm.c`, para calcular o
  progresso. Se mudar um, mude o outro. No passo 3, uma característica "Programas"
  pode tirar essa duplicação.
- Ao conectar, a página liga o notify e faz uma leitura, para mostrar o estado na hora.
- Se a conexão cai sem o usuário pedir, a página tenta reconectar (até 3 vezes).
- Um pacote com versão diferente de 1 é mostrado com aviso em "Protocolo".

## Máquina de lavar animada (card Ciclo)

Desenho em SVG, dentro do próprio `index.html`. As animações seguem os **dados reais**
do pacote, não um roteiro fixo. Com a placa, o desenho faz o mesmo que a máquina.

| Parte | Comportamento |
|---|---|
| Botão do painel | Aponta para a leitura real do ADC (`pot_raw`), e a marca do programa da posição acende |
| Visor | Como o OLED: tempo restante e o nome da fase em ASCII; `FIM` no fim; `ERRO` + motivo em vermelho; pisca em PAUSADO |
| 3 LEDs | Mesma lógica da `led_task` (`leds.c`): vermelho = porta aberta / pausa / erro, amarelo pisca mais rápido a cada fase, verde em espera / fim |
| Anel em volta da porta | Progresso do ciclo: azul rodando, âmbar pausado, vermelho em erro, verde concluído |
| Porta e cadeado | Porta travada: cadeado verde fechado. Destravada: o cadeado abre e a porta se abre para o lado |
| Tambor (furos, pás, 3 roupas) | Gira conforme o **PWM real** (`duty`). Na lavagem e no enxágue, inverte o sentido a cada batida (motor 0 → ligado); na centrifugação, gira rápido com rastros. Tem inércia: acelera e freia aos poucos. Em espera / concluído, a roupa assenta no fundo |
| Água | Sobe no enchimento (segue o tempo da fase), fica na lavagem e no enxágue, cai na centrifugação e esvazia na drenagem. Ondas mais agitadas com o motor ligado |
| Espuma / bolhas | Água mais clara e muitas bolhas na lavagem; poucas bolhas no enxágue |
| Gotas | Caem do alto do tambor no enchimento (válvula) e saem pela mangueira na drenagem (bomba) |
| Tremor | A máquina inteira treme na centrifugação |
| Brilhos | Estrelinhas verdes em volta quando o ciclo termina |
| Pausado / erro | Todas as animações congelam onde estavam, e o tambor desacelera até parar |

- As animações em CSS cuidam das ondas, bolhas, gotas, tremor e brilhos. O laço
  `animateWasher()` (`requestAnimationFrame`) cuida do giro do tambor, do nível da
  água e dos LEDs.
- `prefers-reduced-motion`: desliga as animações CSS e reduz o giro do tambor.
- O modo Demonstração mostra todas as etapas, inclusive a porta abrindo na espera.
  Pausa e erro só aparecem com a placa.

## Revisão de legibilidade (comentários e nomes)

Todos os módulos em `main/` (menos a biblioteca do SSD1306) e o JavaScript de `web/index.html` ganharam comentários explicando o porquê de cada trecho e nomes mais descritivos. O comportamento não mudou: o firmware compila sem avisos e tem o mesmo tamanho.

Renomeações que aparecem em mais de um lugar:

| Antes | Depois | Onde |
|---|---|---|
| `m` (contexto da FSM), `m.resume`, `m.duty`, `m.relay` | `fsm`, `fsm.resume_state`, `fsm.motor_pct`, `fsm.relay_on` | washer_fsm.c |
| `st` (ponteiro / cópia do status) | `status` | todos os módulos |
| `dht11_t.dht11_pin` | `dht11_t.pin` | dht11.h, sensors.c |
| `wait_for_state()` / `hold_low()` exportadas | `wait_for_level()` / `hold_low()` `static` | dht11.c (saíram do .h) |
| `k_key`, `k_patterns`, `note_t.ms` | `k_key_sound`, `k_sounds`, `note_t.duration_ms` | buzzer.c |
| `s_mutex`, `s_allowed`, `apply()` | `s_actuators_mutex`, `s_outputs_allowed`, `apply_outputs()` | actuators.c |
| `s_packet`, `put_u16`, `tenths` | `s_last_packet`, `write_u16_le`, `to_tenths` | ble_status.c |
| `ST`, `last`, `anim`, `s` | `STATE`, `lastStatus`, `drumAnim`, `status` | web/index.html |

O `$('btnDemo')` do painel virou opcional (`?.`): com o botão de demonstração comentado no HTML, o erro parava o gráfico e o diagnóstico.
