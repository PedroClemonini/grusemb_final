#include "logger.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#define REPORT_PERIOD_MS   10000   // intervalo entre relatorios de saude
#define QUEUE_WAIT_MS        250   // quanto a task espera por mensagem antes de checar o resto

static const char *TAG = "LOG";

static atomic_uint s_dropped_messages;

void app_log(app_log_level_t level, const char *tag, const char *format, ...)
{
    log_msg_t message = { .level = level, .tick = xTaskGetTickCount() };
    strlcpy(message.tag, tag, sizeof(message.tag));

    // Formata aqui, na task de quem chamou: na fila vai so o texto pronto
    va_list args;
    va_start(args, format);
    vsnprintf(message.text, sizeof(message.text), format, args);
    va_end(args);

    if (xQueueSend(q_log, &message, 0) != pdTRUE) {
        atomic_fetch_add(&s_dropped_messages, 1);
    }
}

static void print_message(const log_msg_t *message)
{
    // Traduz o nosso nivel para o do IDF e para a letra do comeco da linha
    static const struct { esp_log_level_t idf_level; char letter; } level_map[] = {
        [APP_LOG_DEBUG] = { ESP_LOG_DEBUG, 'D' },
        [APP_LOG_INFO]  = { ESP_LOG_INFO,  'I' },
        [APP_LOG_WARN]  = { ESP_LOG_WARN,  'W' },
        [APP_LOG_ERROR] = { ESP_LOG_ERROR, 'E' },
    };
    // Usa o tick de quando a mensagem foi gerada, e nao o de quando foi impressa
    esp_log_write(level_map[message->level].idf_level, message->tag, "%c (%lu) %s: %s\n",
                  level_map[message->level].letter,
                  (unsigned long)pdTICKS_TO_MS(message->tick), message->tag, message->text);
}

static void print_health_report(void)
{
    machine_status_t status;
    if (!app_status_get(&status)) {
        return;
    }
    // pot = leitura do ADC: ajuda a calibrar POT_HYST com o botao parado
    ESP_LOGI(TAG, "estado=%s prog=%s pot=%u %.1fC %.0f%%UR porta=%s heap=%lu",
             app_state_name(status.state), app_program_name(status.program), status.pot_raw,
             status.temperature_c, status.humidity_pct, status.door_locked ? "travada" : "aberta",
             (unsigned long)xPortGetFreeHeapSize());

    // Pilha que nunca foi usada em cada task, em bytes. Perto de zero = aumentar TASK_x_STACK.
    char line[160] = "";
    int used_chars = 0;
    TaskHandle_t task;
    for (int index = 0; (task = app_task_get(index)) != NULL && used_chars < (int)sizeof(line); index++) {
        used_chars += snprintf(line + used_chars, sizeof(line) - used_chars, " %s=%u",
                               pcTaskGetName(task), (unsigned)uxTaskGetStackHighWaterMark(task));
    }
    ESP_LOGI(TAG, "pilha livre:%s", line);

    unsigned dropped = atomic_exchange(&s_dropped_messages, 0);
    if (dropped > 0) {
        ESP_LOGW(TAG, "%u mensagens descartadas (q_log cheia)", dropped);
    }
}

static void log_task(void *arg)
{
    TickType_t last_report_tick = xTaskGetTickCount();
    unsigned completed_cycles = 0;

    while (1) {
        // Espera no maximo QUEUE_WAIT_MS: mesmo sem mensagens, o relatorio tem que sair
        log_msg_t message;
        if (xQueueReceive(q_log, &message, pdMS_TO_TICKS(QUEUE_WAIT_MS)) == pdTRUE) {
            print_message(&message);
        }

        // A FSM da Give neste semaforo a cada ciclo que termina
        if (xSemaphoreTake(sem_cycle_done, 0) == pdTRUE) {
            ESP_LOGI(TAG, "Ciclos concluidos desde que ligou: %u", ++completed_cycles);
        }

        if (xTaskGetTickCount() - last_report_tick >= pdMS_TO_TICKS(REPORT_PERIOD_MS)) {
            last_report_tick = xTaskGetTickCount();
            print_health_report();
        }
    }
}

void logger_start(void)
{
    app_task_create(log_task, "log", TASK_LOG_STACK, TASK_LOG_PRIO, CORE_IO);
}
