#include "leds.h"

#include "driver/gpio.h"
#include "esp_err.h"

#include "app_types.h"

// Placa Avaliacao_1: 3,3 V -> 220 R -> LED -> GPIO (ativo em nivel BAIXO)
#define LED_RED_PIN     GPIO_NUM_18  // LD_R (D2)
#define LED_YELLOW_PIN  GPIO_NUM_19  // LD_Y (D5)
#define LED_GREEN_PIN   GPIO_NUM_23  // LD_G (D6)

#define LED_PERIOD_MS 50   // 50 ms e rapido o bastante para o pisca de 100 ms da centrifugacao

void leds_init(void)
{
    leds_set(false, false, false);   // nivel antes da direcao: nao pisca ao ligar

    gpio_config_t led_config = {
        .pin_bit_mask = (1ULL << LED_RED_PIN) | (1ULL << LED_YELLOW_PIN) | (1ULL << LED_GREEN_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    ESP_ERROR_CHECK(gpio_config(&led_config));
}

void leds_set(bool red_on, bool yellow_on, bool green_on)
{
    // Ativo em nivel baixo: para acender, o pino vai para 0 (por isso o "!")
    gpio_set_level(LED_RED_PIN, !red_on);
    gpio_set_level(LED_YELLOW_PIN, !yellow_on);
    gpio_set_level(LED_GREEN_PIN, !green_on);
}

static bool blink(uint32_t now_ms, uint32_t half_period_ms)
{
    return (now_ms / half_period_ms) % 2 == 0;
}

static void led_task(void *arg)
{
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        machine_status_t status;
        if (app_status_get(&status)) {
            uint32_t now_ms = pdTICKS_TO_MS(xTaskGetTickCount());
            bool red_on = !status.door_locked, yellow_on = false, green_on = false;

            switch (status.state) {
            case WASH_STATE_IDLE:     green_on = true;                break;
            case WASH_STATE_FILLING:
            case WASH_STATE_DRAINING: yellow_on = true;               break;
            case WASH_STATE_WASHING:  yellow_on = blink(now_ms, 800); break;
            case WASH_STATE_RINSING:  yellow_on = blink(now_ms, 400); break;
            case WASH_STATE_SPINNING: yellow_on = blink(now_ms, 100); break;
            case WASH_STATE_DONE:     green_on = blink(now_ms, 500);  break;
            case WASH_STATE_PAUSED:   red_on = blink(now_ms, 500);    break;
            case WASH_STATE_ERROR:
            default:                  red_on = true;                  break;
            }
            leds_set(red_on, yellow_on, green_on);
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(LED_PERIOD_MS));
    }
}

void leds_start(void)
{
    app_task_create(led_task, "led", TASK_LED_STACK, TASK_LED_PRIO, CORE_IO);
}
