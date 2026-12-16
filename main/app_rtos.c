#include "app_types.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "RTOS";

#define STATUS_MUTEX_TIMEOUT pdMS_TO_TICKS(50)

QueueHandle_t q_btn_isr;
QueueHandle_t q_events;
QueueHandle_t q_buzzer;
QueueHandle_t q_log;

SemaphoreHandle_t mtx_status;
SemaphoreHandle_t mtx_i2c;
SemaphoreHandle_t sem_door;
SemaphoreHandle_t sem_cycle_done;

static machine_status_t g_status;

void app_rtos_init(void)
{
    // Sem estes objetos o firmware nao funciona: se faltar memoria, o configASSERT
    // mostra qual falhou e reinicia a placa
    q_btn_isr = xQueueCreate(Q_BTN_ISR_LEN, sizeof(uint32_t));
    configASSERT(q_btn_isr != NULL);
    q_events = xQueueCreate(Q_EVENTS_LEN, sizeof(app_event_t));
    configASSERT(q_events != NULL);
    q_buzzer = xQueueCreate(Q_BUZZER_LEN, sizeof(buzzer_pattern_t));
    configASSERT(q_buzzer != NULL);
    q_log = xQueueCreate(Q_LOG_LEN, sizeof(log_msg_t));
    configASSERT(q_log != NULL);

    // Mutex (e nao semaforo binario) porque tem heranca de prioridade:
    // se a display_task (prio 3) estiver com ele e a fsm_task (prio 8) pedir,
    // a display sobe temporariamente para 8 e termina rapido o que estava fazendo.
    mtx_status = xSemaphoreCreateMutex();
    configASSERT(mtx_status != NULL);
    mtx_i2c = xSemaphoreCreateMutex();
    configASSERT(mtx_i2c != NULL);

    // Semaforos binarios nascem "vazios": o primeiro Take bloqueia ate alguem dar Give.
    sem_door = xSemaphoreCreateBinary();
    configASSERT(sem_door != NULL);
    sem_cycle_done = xSemaphoreCreateBinary();
    configASSERT(sem_cycle_done != NULL);

    // Estado inicial: maquina parada, programa "dia a dia", sem erro
    memset(&g_status, 0, sizeof(g_status));
    g_status.state = WASH_STATE_IDLE;
    g_status.resume_state = WASH_STATE_IDLE;
    g_status.program = WASH_TYPE_DAY_BY_DAY;
    g_status.error = APP_ERR_NONE;

    // Os nomes aparecem no debugger e ajudam a saber qual fila e qual
    vQueueAddToRegistry(q_btn_isr, "q_btn_isr");
    vQueueAddToRegistry(q_events, "q_events");
    vQueueAddToRegistry(q_buzzer, "q_buzzer");
    vQueueAddToRegistry(q_log, "q_log");
    vQueueAddToRegistry(mtx_status, "mtx_status");
    vQueueAddToRegistry(mtx_i2c, "mtx_i2c");
    vQueueAddToRegistry(sem_door, "sem_door");
    vQueueAddToRegistry(sem_cycle_done, "sem_cycle_done");

    ESP_LOGI(TAG, "Objetos criados: 4 filas, 2 mutexes, 2 semaforos binarios");
    ESP_LOGI(TAG, "Heap livre: %u bytes", (unsigned)xPortGetFreeHeapSize());
}

bool app_status_get(machine_status_t *out)
{
    if (xSemaphoreTake(mtx_status, STATUS_MUTEX_TIMEOUT) != pdTRUE) {
        ESP_LOGE(TAG, "Timeout no mtx_status (leitura) em %s", pcTaskGetName(NULL));
        return false;
    }
    *out = g_status;   // copia a struct inteira de uma vez
    xSemaphoreGive(mtx_status);
    return true;
}

machine_status_t *app_status_lock(void)
{
    if (xSemaphoreTake(mtx_status, STATUS_MUTEX_TIMEOUT) != pdTRUE) {
        ESP_LOGE(TAG, "Timeout no mtx_status (escrita) em %s", pcTaskGetName(NULL));
        return NULL;
    }
    return &g_status;
}

void app_status_unlock(void)
{
    xSemaphoreGive(mtx_status);
}

bool app_post_event(app_event_type_t type, int32_t value)
{
    app_event_t event = {
        .type = type,
        .value = value,
        .tick = xTaskGetTickCount(),
    };

    // Timeout 0: quem manda o evento nunca fica preso esperando a FSM
    if (xQueueSend(q_events, &event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "q_events cheia, evento %s descartado", app_event_name(type));
        return false;
    }
    return true;
}

#define APP_MAX_TASKS 10
static TaskHandle_t s_task_handles[APP_MAX_TASKS];
static int s_task_count;

void app_task_create(TaskFunction_t task_function, const char *name, uint32_t stack_bytes,
                     UBaseType_t priority, BaseType_t core)
{
    TaskHandle_t handle = NULL;
    if (s_task_count >= APP_MAX_TASKS ||
        xTaskCreatePinnedToCore(task_function, name, stack_bytes, NULL, priority, &handle, core) != pdPASS) {
        ESP_LOGE(TAG, "Falha ao criar a task %s", name);
        abort();
    }
    s_task_handles[s_task_count++] = handle;
}

TaskHandle_t app_task_get(int index)
{
    return (index >= 0 && index < s_task_count) ? s_task_handles[index] : NULL;
}

const char *app_state_name(wash_state_t state)
{
    static const char *const names[WASH_STATE_COUNT] = {
        [WASH_STATE_IDLE]     = "ESPERA",
        [WASH_STATE_FILLING]  = "ENCHENDO",
        [WASH_STATE_WASHING]  = "LAVAGEM",
        [WASH_STATE_RINSING]  = "ENXAGUE",
        [WASH_STATE_SPINNING] = "CENTRIFUGA",
        [WASH_STATE_DRAINING] = "DRENAGEM",
        [WASH_STATE_DONE]     = "CONCLUIDO",
        [WASH_STATE_PAUSED]   = "PAUSADO",
        [WASH_STATE_ERROR]    = "ERRO",
    };
    return (state < WASH_STATE_COUNT) ? names[state] : "?";
}

const char *app_program_name(wash_types_t program)
{
    // Ate 10 caracteres: cabe depois de "Prog: " no display de 16 colunas
    static const char *const names[WASH_TYPE_COUNT] = {
        [WASH_TYPE_DAY_BY_DAY]    = "DIA A DIA",
        [WASH_TYPE_FAST]          = "RAPIDO",
        [WASH_TYPE_DELICATE]      = "DELICADO",
        [WASH_TYPE_STRONG]        = "PESADO",
        [WASH_TYPE_WHITE_CLOTHES] = "BRANCAS",
        [WASH_TYPE_REMOVE_STAIN]  = "MANCHAS",
        [WASH_TYPE_ECO]           = "ECO",
    };
    return (program < WASH_TYPE_COUNT) ? names[program] : "?";
}

const char *app_error_name(app_error_t error)
{
    static const char *const names[APP_ERR_COUNT] = {
        [APP_ERR_NONE]     = "NENHUM",
        [APP_ERR_OVERTEMP] = "SUPERAQUEC.",
        [APP_ERR_LEAK]     = "VAZAMENTO",
        [APP_ERR_SENSOR]   = "SENSOR",
        [APP_ERR_DOOR]     = "PORTA",
    };
    return (error < APP_ERR_COUNT) ? names[error] : "?";
}

const char *app_event_name(app_event_type_t event)
{
    static const char *const names[EVT_COUNT] = {
        [EVT_BTN_PROGRAM] = "BTN_PROGRAM",
        [EVT_BTN_START]   = "BTN_START",
        [EVT_BTN_CANCEL]  = "BTN_CANCEL",
        [EVT_DOOR_LOCKED] = "DOOR_LOCKED",
        [EVT_DOOR_OPEN]   = "DOOR_OPEN",
        [EVT_OVERTEMP]    = "OVERTEMP",
        [EVT_LEAK]        = "LEAK",
        [EVT_SENSOR_FAIL] = "SENSOR_FAIL",
        [EVT_SENSOR_OK]   = "SENSOR_OK",
    };
    return (event < EVT_COUNT) ? names[event] : "?";
}
