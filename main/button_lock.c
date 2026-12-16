#include "button_lock.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"

#include "actuators.h"
#include "app_types.h"
#include "logger.h"
#include "washer_fsm.h"

#define BUTTON_LOCK_PIN GPIO_NUM_39

// Nivel lido quando a "porta" esta travada (definido na bancada). Para inverter, troque para 1.
#define BUTTON_LOCK_LOCKED_LEVEL 0

#define CONFIRM_MS   20   // a leitura nova precisa continuar igual depois desse tempo

static const char *TAG = "DOOR";

static void IRAM_ATTR door_isr(void *arg)
{
    // Por nivel, a interrupcao se repetiria sem parar: desliga ate a door_task rearmar
    gpio_intr_disable(BUTTON_LOCK_PIN);

    BaseType_t higher_priority_woken = pdFALSE;
    xSemaphoreGiveFromISR(sem_door, &higher_priority_woken);
    portYIELD_FROM_ISR(higher_priority_woken);
}

void button_lock_init(void)
{
    gpio_config_t lock_config = {
        .pin_bit_mask = (1ULL << BUTTON_LOCK_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE       // a door_task liga, em door_arm_interrupt()
    };
    ESP_ERROR_CHECK(gpio_config(&lock_config));
}

bool button_lock_is_locked(void)
{
    return gpio_get_level(BUTTON_LOCK_PIN) == BUTTON_LOCK_LOCKED_LEVEL;
}

static void door_apply(bool is_locked)
{
    actuators_allow(is_locked);   // primeiro a seguranca, depois o resto

    machine_status_t *status = app_status_lock();
    if (status != NULL) {
        status->door_locked = is_locked;
        app_status_unlock();
    }
}

// Liga a interrupcao para quando o pino estiver no nivel contrario ao estado atual da porta.
// Por nivel (e nao por borda) o aviso nao se perde: se a porta ja mudou, dispara na hora.
static void door_arm_interrupt(bool is_locked)
{
    int changed_level = is_locked ? !BUTTON_LOCK_LOCKED_LEVEL : BUTTON_LOCK_LOCKED_LEVEL;
    ESP_ERROR_CHECK(gpio_set_intr_type(BUTTON_LOCK_PIN, changed_level ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL));
    ESP_ERROR_CHECK(gpio_intr_enable(BUTTON_LOCK_PIN));
}

static void door_task(void *arg)
{
    // Ao ligar, aplica o que a chave ja esta marcando
    bool is_locked = button_lock_is_locked();
    door_apply(is_locked);
    APP_LOGI(TAG, "Porta %s", is_locked ? "travada" : "aberta");

    while (1) {
        // Dorme ate a ISR avisar que o pino esta diferente do estado atual
        door_arm_interrupt(is_locked);
        xSemaphoreTake(sem_door, portMAX_DELAY);

        // Errata do ESP32: usar o ADC1 (POT) gera interrupcoes falsas no GPIO39.
        // Por isso a ISR so acorda a task, e o nivel e confirmado depois de CONFIRM_MS.
        if (button_lock_is_locked() == is_locked) {
            continue;   // interrupcao falsa ou nada mudou
        }
        vTaskDelay(pdMS_TO_TICKS(CONFIRM_MS));
        if (button_lock_is_locked() == is_locked) {
            continue;   // foi so um pico: voltou ao que era
        }

        is_locked = !is_locked;
        door_apply(is_locked);

        machine_status_t status;
        bool in_cycle = app_status_get(&status) && washer_is_running(status.state);
        if (is_locked) {
            APP_LOGI(TAG, "Porta travada");
        } else if (in_cycle) {
            APP_LOGW(TAG, "Porta aberta EM CICLO: rele e motor desligados");
        } else {
            APP_LOGI(TAG, "Porta aberta");
        }
        // Os atuadores ja estao seguros; agora a FSM decide o que fazer com o ciclo
        app_post_event(is_locked ? EVT_DOOR_LOCKED : EVT_DOOR_OPEN, 0);
    }
}

void button_lock_start(void)
{
    // ISR antes da task, porque a task ja liga a interrupcao ao comecar
    ESP_ERROR_CHECK(gpio_isr_handler_add(BUTTON_LOCK_PIN, door_isr, NULL));
    app_task_create(door_task, "door", TASK_DOOR_STACK, TASK_DOOR_PRIO, CORE_CONTROL);
}
