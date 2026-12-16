#ifndef APP_TYPES_H
#define APP_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

typedef enum {
    WASH_STATE_IDLE = 0,   // em espera: o programa e escolhido no potenciometro
    WASH_STATE_FILLING,    // enchendo: rele liga a valvula de agua
    WASH_STATE_WASHING,    // lavagem: motor bate e para, alternando
    WASH_STATE_RINSING,    // enxague: igual a lavagem, mais fraco
    WASH_STATE_SPINNING,   // centrifugacao: motor no rpm fixo do programa
    WASH_STATE_DRAINING,   // drenagem: rele liga a bomba
    WASH_STATE_DONE,       // ciclo concluido, esperando alguem tirar a roupa
    WASH_STATE_PAUSED,     // pausado pelo BT2 ou porque a porta abriu
    WASH_STATE_ERROR,      // erro de seguranca (o motivo fica em machine_status_t.error)
    WASH_STATE_COUNT
} wash_state_t;

typedef enum {
    APP_ERR_NONE = 0,
    APP_ERR_OVERTEMP,      // DHT11 acima de WASH_MAX_TEMP_C
    APP_ERR_LEAK,          // umidade acima de WASH_MAX_HUM_PCT: "vazamento" simulado
    APP_ERR_SENSOR,        // DHT11 parou de responder
    APP_ERR_DOOR,          // porta destravada no meio do ciclo
    APP_ERR_COUNT
} app_error_t;

typedef enum {
    WASH_TYPE_DAY_BY_DAY = 0,  // dia a dia
    WASH_TYPE_FAST,            // rapido
    WASH_TYPE_DELICATE,        // delicado
    WASH_TYPE_STRONG,          // pesado
    WASH_TYPE_WHITE_CLOTHES,   // roupas brancas
    WASH_TYPE_REMOVE_STAIN,    // tira manchas
    WASH_TYPE_ECO,             // economico
    WASH_TYPE_COUNT            // quantidade de tipos (nao e um tipo de verdade)
} wash_types_t;

typedef enum {
    EVT_BTN_PROGRAM = 0,   // BT1 apertado (hoje so sai da tela de concluido)
    EVT_BTN_START,         // BT2 toque curto: iniciar / pausar / retomar
    EVT_BTN_CANCEL,        // BT2 segurado por 2 s: cancelar
    EVT_DOOR_LOCKED,       // chave S1 travou a porta
    EVT_DOOR_OPEN,         // chave S1 destravou a porta
    EVT_OVERTEMP,          // value = temperatura x10
    EVT_LEAK,              // value = umidade x10
    EVT_SENSOR_FAIL,       // DHT11 falhou varias vezes seguidas
    EVT_SENSOR_OK,         // DHT11 voltou a responder
    EVT_COUNT
} app_event_type_t;

typedef struct {
    app_event_type_t type;
    int32_t value;         // dado extra, quando o evento tem (ex.: temperatura x10)
    TickType_t tick;       // momento em que o evento foi gerado
} app_event_t;

typedef enum {
    BUZ_KEY = 0,           // bipe curto de tecla
    BUZ_START,             // bipe duplo ao iniciar
    BUZ_END,               // melodia de fim de ciclo
    BUZ_ALARM,             // alarme que se repete ate chegar um BUZ_STOP
    BUZ_DENY,              // bipe grave: acao recusada
    BUZ_STOP,              // silencia o que estiver tocando
    BUZ_COUNT
} buzzer_pattern_t;

#define APP_LOG_TAG_LEN   12   // tamanho maximo da etiqueta ("FSM", "DOOR"...)
#define APP_LOG_TEXT_LEN  96   // tamanho maximo da mensagem, ja formatada

typedef enum {
    APP_LOG_DEBUG = 0,
    APP_LOG_INFO,
    APP_LOG_WARN,
    APP_LOG_ERROR,
} app_log_level_t;

typedef struct {
    app_log_level_t level;
    TickType_t tick;               // quando foi gerada (e nao quando foi impressa)
    char tag[APP_LOG_TAG_LEN];
    char text[APP_LOG_TEXT_LEN];
} log_msg_t;

typedef struct {
    wash_state_t state;
    wash_state_t resume_state;    // fase para onde o ciclo volta depois de PAUSADO / ERRO
    wash_types_t program;         // programa em uso (o que a FSM aceitou)
    app_error_t error;

    uint32_t phase_remaining_s;   // segundos que faltam na fase atual
    uint32_t total_remaining_s;   // segundos que faltam no ciclo inteiro

    wash_types_t pot_type;        // posicao do botao agora (pode diferir de program durante o ciclo)
    uint16_t pot_raw;             // leitura do ADC do potenciometro, 0..4095

    float temperature_c;
    float humidity_pct;
    bool sensors_ok;              // false depois de varias falhas seguidas do DHT11

    bool door_locked;
    bool relay_on;                // valvula (enchendo) ou bomba (drenando)
    uint8_t motor_duty_pct;       // forca do motor, 0..100 % de PWM
} machine_status_t;

#define TASK_DOOR_PRIO      12
#define TASK_INPUT_PRIO     10
#define TASK_FSM_PRIO        8
#define TASK_BUZZER_PRIO     6
#define TASK_SENSOR_PRIO     5
#define TASK_LED_PRIO        4
#define TASK_DISPLAY_PRIO    3
#define TASK_BLE_PRIO        3   // so publica o status: nao pode atrasar o controle
#define TASK_LOG_PRIO        2

#define TASK_DOOR_STACK     3072
#define TASK_INPUT_STACK    3072
#define TASK_FSM_STACK      4096
#define TASK_BUZZER_STACK   2048
#define TASK_SENSOR_STACK   4096
#define TASK_LED_STACK      2048
#define TASK_DISPLAY_STACK  4096
#define TASK_BLE_STACK      3072
#define TASK_LOG_STACK      4096

#define CORE_CONTROL  1   // door, input, fsm,dht11 : logica de controle
#define CORE_IO       0   // buzzer, led, display, ble, log (e a host task da NimBLE)

#define Q_BTN_ISR_LEN   10
#define Q_EVENTS_LEN    16
#define Q_BUZZER_LEN     8
#define Q_LOG_LEN       32

extern QueueHandle_t q_btn_isr;           // uint32_t (gpio_num) : ISR BT1/BT2 -> input_task
extern QueueHandle_t q_events;            // app_event_t         : input/door/sensor -> fsm_task
extern QueueHandle_t q_buzzer;            // buzzer_pattern_t    : qualquer -> buzzer_task
extern QueueHandle_t q_log;               // log_msg_t           : qualquer -> log_task

extern SemaphoreHandle_t mtx_status;      // mutex: g_status
extern SemaphoreHandle_t mtx_i2c;         // mutex: barramento I2C do OLED

extern SemaphoreHandle_t sem_door;        // binario: ISR GPIO39 -> door_task
extern SemaphoreHandle_t sem_cycle_done;  // binario: fsm -> quem espera o fim do ciclo

void app_rtos_init(void);

bool app_status_get(machine_status_t *out);

machine_status_t *app_status_lock(void);
void app_status_unlock(void);

bool app_post_event(app_event_type_t type, int32_t value);

void app_task_create(TaskFunction_t task_function, const char *name, uint32_t stack_bytes,
                     UBaseType_t priority, BaseType_t core);

TaskHandle_t app_task_get(int index);

const char *app_state_name(wash_state_t state);
const char *app_program_name(wash_types_t program);
const char *app_error_name(app_error_t error);
const char *app_event_name(app_event_type_t event);

#endif
