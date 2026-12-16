#include "washer_fsm.h"

#include "actuators.h"
#include "logger.h"

#define TICK_MS          100
#define RPM_AT_FULL     1200   // rpm que corresponde a 100% de PWM
#define RAMP_PCT_TICK      5   // partida suave: no maximo +5% a cada 100 ms
#define KNOB_SETTLE_MS  1000   // em ciclo, a troca de programa so vale com o botao parado por isso

#define PHASE_COUNT (WASH_STATE_DRAINING - WASH_STATE_FILLING + 1)

typedef struct {
    uint8_t phase_s[PHASE_COUNT];  // duracao, em s: enchimento, lavagem, enxague, centrifugacao, drenagem
    uint8_t wash_pct;              // forca do motor na lavagem
    uint8_t rinse_pct;             // forca do motor no enxague
    uint16_t spin_rpm;             // rpm fixo da centrifugacao
} program_cfg_t;

static const program_cfg_t k_programs[WASH_TYPE_COUNT] = {
    //                           ench lav enx cen dre  lav% enx%  rpm
    [WASH_TYPE_DAY_BY_DAY]    = { { 5, 30, 20, 20, 5 }, 60, 40, 1000 },
    [WASH_TYPE_FAST]          = { { 5, 15, 10, 10, 5 }, 60, 40, 1000 },
    [WASH_TYPE_DELICATE]      = { { 5, 20, 20,  5, 5 }, 35, 25,  600 },
    [WASH_TYPE_STRONG]        = { { 8, 45, 30, 30, 8 }, 80, 50, 1200 },
    [WASH_TYPE_WHITE_CLOTHES] = { { 8, 40, 30, 20, 8 }, 70, 45, 1000 },
    [WASH_TYPE_REMOVE_STAIN]  = { { 8, 60, 30, 20, 8 }, 85, 50, 1000 },
    [WASH_TYPE_ECO]           = { { 4, 35, 15, 15, 4 }, 45, 30,  800 },
};

uint16_t washer_program_rpm(wash_types_t program)
{
    return k_programs[program].spin_rpm;
}

static const char *TAG = "FSM";

static struct {
    wash_state_t state;
    wash_state_t resume_state;   // fase para voltar depois de PAUSADO / ERRO
    wash_types_t program;
    app_error_t error;
    uint32_t phase_left_ms;      // quanto falta da fase atual
    uint8_t motor_pct;           // forca do motor agora (sobe aos poucos na partida)
    bool relay_on;
} fsm = { .program = WASH_TYPE_DAY_BY_DAY };

bool washer_is_running(wash_state_t state)
{
    return state >= WASH_STATE_FILLING && state <= WASH_STATE_DRAINING;
}

uint32_t washer_program_total_s(wash_types_t program)
{
    uint32_t total_s = 0;
    for (int phase = 0; phase < PHASE_COUNT; phase++) {
        total_s += k_programs[program].phase_s[phase];
    }
    return total_s;
}

static uint32_t phase_ms(wash_state_t phase)
{
    return k_programs[fsm.program].phase_s[phase - WASH_STATE_FILLING] * 1000u;
}

static void buzz(buzzer_pattern_t pattern)
{
    xQueueSend(q_buzzer, &pattern, 0);
}

static void publish(void)
{
    uint32_t phase_left_s = (fsm.phase_left_ms + 999) / 1000;   // arredonda para cima
    uint32_t total_left_s = 0;

    // Pausado ou em erro, o tempo restante e o da fase onde o ciclo parou
    wash_state_t current_phase = washer_is_running(fsm.state) ? fsm.state : fsm.resume_state;

    if (washer_is_running(current_phase)) {
        // Total = o que falta desta fase + a duracao inteira das fases seguintes
        total_left_s = phase_left_s;
        for (int next_phase = current_phase + 1; next_phase <= WASH_STATE_DRAINING; next_phase++) {
            total_left_s += phase_ms(next_phase) / 1000;
        }
    }

    machine_status_t *status = app_status_lock();
    if (status == NULL) {
        return;
    }
    status->state = fsm.state;
    status->resume_state = fsm.resume_state;
    status->program = fsm.program;
    status->error = fsm.error;
    status->phase_remaining_s = phase_left_s;
    status->total_remaining_s = total_left_s;
    status->relay_on = fsm.relay_on;
    status->motor_duty_pct = fsm.motor_pct;
    app_status_unlock();
}

static void set_state(wash_state_t next_state)
{
    APP_LOGI(TAG, "%s -> %s", app_state_name(fsm.state), app_state_name(next_state));
    fsm.state = next_state;

    if (!washer_is_running(next_state)) {
        // Fora das fases do ciclo nada pode ficar ligado
        fsm.motor_pct = 0;
        fsm.relay_on = false;
        actuators_set(false, 0);
    }
}

static void enter_phase(wash_state_t phase)
{
    fsm.phase_left_ms = phase_ms(phase);
    fsm.motor_pct = 0;
    set_state(phase);
}

static void go_idle(void)
{
    fsm.resume_state = WASH_STATE_IDLE;
    fsm.error = APP_ERR_NONE;
    fsm.phase_left_ms = 0;
    set_state(WASH_STATE_IDLE);
}

static void interrupt_cycle(wash_state_t to_state, app_error_t reason)
{
    if (washer_is_running(fsm.state)) {
        fsm.resume_state = fsm.state;
    }
    fsm.error = reason;
    set_state(to_state);
}

static app_error_t current_fault(const machine_status_t *status)
{
    if (!status->sensors_ok)                        return APP_ERR_SENSOR;
    if (status->temperature_c > WASH_MAX_TEMP_C)    return APP_ERR_OVERTEMP;
    if (status->humidity_pct > WASH_MAX_HUM_PCT)    return APP_ERR_LEAK;
    if (!status->door_locked)                       return APP_ERR_DOOR;
    return APP_ERR_NONE;
}

static void on_start_button(void)
{
    machine_status_t status;

    switch (fsm.state) {
    case WASH_STATE_IDLE:
    case WASH_STATE_PAUSED:
    case WASH_STATE_ERROR: {
        // Antes de (re)comecar, confere se e seguro
        if (!app_status_get(&status)) {
            return;
        }
        app_error_t fault = current_fault(&status);

        if (fsm.state == WASH_STATE_ERROR && (fault == APP_ERR_NONE || fault == APP_ERR_DOOR)) {
            // Causa resolvida: passa por PAUSADO, e outro BT2 retoma
            buzz(BUZ_STOP);
            buzz(BUZ_KEY);
            interrupt_cycle(WASH_STATE_PAUSED, fault);
        } else if (fault != APP_ERR_NONE) {
            APP_LOGW(TAG, "Partida recusada: %s", app_error_name(fault));
            buzz(BUZ_DENY);    // tambem silencia o alarme
        } else if (fsm.state == WASH_STATE_IDLE) {
            APP_LOGI(TAG, "Iniciando programa %s (%lu s)", app_program_name(fsm.program),
                     (unsigned long)washer_program_total_s(fsm.program));
            buzz(BUZ_START);
            enter_phase(WASH_STATE_FILLING);
        } else {
            // Retomando de PAUSADO: volta para a fase guardada, com o tempo que faltava
            fsm.error = APP_ERR_NONE;
            buzz(BUZ_START);
            set_state(fsm.resume_state);    // phase_left_ms ficou congelado durante a pausa
        }
        break;
    }
    case WASH_STATE_DONE:
        buzz(BUZ_KEY);
        go_idle();
        break;
    default:                        // em ciclo: pausa
        buzz(BUZ_KEY);
        interrupt_cycle(WASH_STATE_PAUSED, APP_ERR_NONE);
        break;
    }
}

static void on_fault(app_error_t reason, int32_t value_x10)
{
    if (washer_is_running(fsm.state) || fsm.state == WASH_STATE_PAUSED) {
        APP_LOGE(TAG, "Erro %s (valor %.1f)", app_error_name(reason), value_x10 / 10.0);
        buzz(BUZ_ALARM);
        interrupt_cycle(WASH_STATE_ERROR, reason);
    }
}

static void handle_event(const app_event_t *event)
{
    APP_LOGD(TAG, "evento %s valor=%ld", app_event_name(event->type), (long)event->value);

    switch (event->type) {
    case EVT_BTN_PROGRAM:
        // O programa e escolhido pelo potenciometro (sync_knob); BT1 so sai do CONCLUIDO
        if (fsm.state == WASH_STATE_DONE) {
            buzz(BUZ_KEY);
            go_idle();
        } else {
            buzz(BUZ_DENY);
        }
        break;

    case EVT_BTN_START:
        on_start_button();
        break;

    case EVT_BTN_CANCEL:
        if (fsm.state != WASH_STATE_IDLE) {
            APP_LOGW(TAG, "Ciclo cancelado");
            buzz(BUZ_STOP);
            buzz(BUZ_KEY);
            go_idle();
        }
        break;

    case EVT_DOOR_OPEN:
        // A door_task ja desligou rele e motor; aqui so muda o estado.
        if (washer_is_running(fsm.state)) {
            buzz(BUZ_ALARM);
            interrupt_cycle(WASH_STATE_PAUSED, APP_ERR_DOOR);
        } else if (fsm.state == WASH_STATE_PAUSED) {
            fsm.error = APP_ERR_DOOR;
        } else if (fsm.state == WASH_STATE_DONE) {
            go_idle();   // abriu a porta para tirar a roupa
        }
        break;

    case EVT_DOOR_LOCKED:
        // Porta fechou de novo: tira o aviso, mas so retoma quando apertarem BT2
        if (fsm.state == WASH_STATE_PAUSED && fsm.error == APP_ERR_DOOR) {
            fsm.error = APP_ERR_NONE;
            buzz(BUZ_STOP);
        }
        break;

    case EVT_OVERTEMP:
        on_fault(APP_ERR_OVERTEMP, event->value);
        break;
    case EVT_LEAK:
        on_fault(APP_ERR_LEAK, event->value);
        break;
    case EVT_SENSOR_FAIL:
        on_fault(APP_ERR_SENSOR, 0);
        break;
    case EVT_SENSOR_OK:
    default:
        break;
    }
}

static uint8_t motor_target(void)
{
    const program_cfg_t *program = &k_programs[fsm.program];
    uint32_t elapsed_ms = phase_ms(fsm.state) - fsm.phase_left_ms;

    switch (fsm.state) {
    case WASH_STATE_WASHING:                                // 4 s batendo, 2 s parado
        return (elapsed_ms % 6000 < 4000) ? program->wash_pct : 0;
    case WASH_STATE_RINSING:                                // 3 s batendo, 1 s parado
        return (elapsed_ms % 4000 < 3000) ? program->rinse_pct : 0;
    case WASH_STATE_SPINNING:                               // rpm fixo do programa
        return program->spin_rpm * 100 / RPM_AT_FULL;
    default:
        return 0;
    }
}

// Em espera, o programa acompanha o potenciometro na hora. Com o ciclo andando, trocar
// o programa pausa a maquina, e o BT2 inicia o programa novo do enchimento.
static void sync_knob(void)
{
    static wash_types_t pending_type = WASH_TYPE_COUNT;   // troca aguardando confirmacao
    static uint32_t pending_ms;                           // ha quanto tempo o botao esta nela
    machine_status_t status;

    // Protecao: so aceita um tipo valido, para nunca indexar k_programs fora do vetor
    if (!app_status_get(&status) || status.pot_type >= WASH_TYPE_COUNT) {
        return;
    }
    if (status.pot_type == fsm.program) {
        pending_type = WASH_TYPE_COUNT;    // nada a trocar, ou voltou ao programa atual
        return;
    }

    if (fsm.state == WASH_STATE_IDLE) {
        fsm.program = status.pot_type;
        APP_LOGI(TAG, "Programa: %s", app_program_name(fsm.program));
        buzz(BUZ_KEY);                     // um bip a cada troca de faixa
        return;
    }

    // Espera o botao parar: girar por varias faixas conta como uma troca so, para a final
    if (status.pot_type != pending_type) {
        pending_type = status.pot_type;
        pending_ms = 0;
        return;
    }
    if (pending_ms < KNOB_SETTLE_MS) {
        pending_ms += TICK_MS;
    }

    // Com o ciclo concluido nao ha o que trocar: ao voltar para a espera, o programa se ajusta
    if (pending_ms >= KNOB_SETTLE_MS && fsm.state != WASH_STATE_DONE) {
        APP_LOGW(TAG, "Programa trocado em ciclo: %s -> %s, aguardando BT2",
                 app_program_name(fsm.program), app_program_name(pending_type));
        if (washer_is_running(fsm.state)) {
            interrupt_cycle(WASH_STATE_PAUSED, APP_ERR_NONE);   // desliga motor e rele
        }
        // Ao retomar com BT2, o programa novo comeca do zero
        fsm.program = pending_type;
        fsm.resume_state = WASH_STATE_FILLING;
        fsm.phase_left_ms = phase_ms(WASH_STATE_FILLING);
        pending_type = WASH_TYPE_COUNT;
        buzz(BUZ_KEY);
    }
}

static void tick(void)
{
    sync_knob();

    if (!washer_is_running(fsm.state)) {
        return;   // parado, pausado ou em erro: o tempo nao anda
    }

    if (fsm.phase_left_ms > TICK_MS) {
        fsm.phase_left_ms -= TICK_MS;
    } else if (fsm.state == WASH_STATE_DRAINING) {
        // Ultima fase acabou: ciclo concluido
        fsm.phase_left_ms = 0;
        fsm.resume_state = WASH_STATE_IDLE;
        set_state(WASH_STATE_DONE);
        buzz(BUZ_END);
        xSemaphoreGive(sem_cycle_done);   // a log_task conta os ciclos
        return;
    } else {
        enter_phase(fsm.state + 1);       // fases sao consecutivas no enum
    }

    // Partida suave: sobe no maximo RAMP_PCT_TICK por tick; para descer, cai na hora
    uint8_t target_pct = motor_target();
    fsm.motor_pct = (target_pct > fsm.motor_pct + RAMP_PCT_TICK) ? fsm.motor_pct + RAMP_PCT_TICK : target_pct;
    fsm.relay_on = (fsm.state == WASH_STATE_FILLING || fsm.state == WASH_STATE_DRAINING);

    if (!actuators_set(fsm.relay_on, fsm.motor_pct)) {
        // Porta abriu e o EVT_DOOR_OPEN ainda esta na fila
        fsm.motor_pct = 0;
        fsm.relay_on = false;
    }
}

static void fsm_task(void *arg)
{
    TickType_t next_tick = xTaskGetTickCount() + pdMS_TO_TICKS(TICK_MS);

    publish();
    while (1) {
        // Espera um evento, mas so ate a hora do proximo tick de 100 ms
        int32_t ticks_until_next = (int32_t)(next_tick - xTaskGetTickCount());
        app_event_t event;

        if (xQueueReceive(q_events, &event, ticks_until_next > 0 ? ticks_until_next : 0) == pdTRUE) {
            handle_event(&event);
        }
        // Conta em int32_t para nao errar quando o contador de ticks da a volta
        if ((int32_t)(xTaskGetTickCount() - next_tick) >= 0) {
            next_tick += pdMS_TO_TICKS(TICK_MS);
            tick();
        }
        publish();
    }
}

void washer_fsm_start(void)
{
    app_task_create(fsm_task, "fsm", TASK_FSM_STACK, TASK_FSM_PRIO, CORE_CONTROL);
}
