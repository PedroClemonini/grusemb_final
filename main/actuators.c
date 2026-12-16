#include "actuators.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"

#include "app_types.h"

#define ACTUATORS_ENABLED 1

#define RELAY_PIN           GPIO_NUM_33  // K2 via PC817 (U6), ativo alto
#define MOTOR_PIN           GPIO_NUM_32  // IRF3205 via PC817 (U7), ativo alto
#define MOTOR_LEDC_TIMER    LEDC_TIMER_1 // o timer 0 e do buzzer
#define MOTOR_LEDC_CHANNEL  LEDC_CHANNEL_1
#define MOTOR_PWM_HZ        1000         // baixo de proposito: o PC817 e lento para chavear
#define MOTOR_DUTY_MAX      1023         // 10 bits

static SemaphoreHandle_t s_actuators_mutex;
static bool s_outputs_allowed;   // false = porta destravada, nada pode ligar

static void apply_outputs(bool relay_on, uint8_t motor_pct)
{
#if ACTUATORS_ENABLED
    uint32_t pwm_duty = (uint32_t)motor_pct * MOTOR_DUTY_MAX / 100;   // % -> 0..1023
#else
    uint32_t pwm_duty = 0;
    relay_on = false;
#endif
    gpio_set_level(RELAY_PIN, relay_on);
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, MOTOR_LEDC_CHANNEL, pwm_duty));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, MOTOR_LEDC_CHANNEL));
}

void actuators_init(void)
{
    gpio_set_level(RELAY_PIN, 0);   // nivel antes da direcao: evita um pulso no rele ao ligar
    gpio_config_t relay_config = {
        .pin_bit_mask = 1ULL << RELAY_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&relay_config));

    // PWM do motor: um timer define a frequencia, um canal liga o timer ao pino
    ledc_timer_config_t pwm_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = MOTOR_LEDC_TIMER,
        .freq_hz = MOTOR_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&pwm_timer));

    ledc_channel_config_t pwm_channel = {
        .gpio_num = MOTOR_PIN,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = MOTOR_LEDC_CHANNEL,
        .timer_sel = MOTOR_LEDC_TIMER,
        .duty = 0,                  // comeca parado
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&pwm_channel));

    s_actuators_mutex = xSemaphoreCreateMutex();
    configASSERT(s_actuators_mutex != NULL);
    // s_outputs_allowed comeca false: so a door_task libera, depois de ler a trava
}

void actuators_allow(bool allowed)
{
    xSemaphoreTake(s_actuators_mutex, portMAX_DELAY);
    s_outputs_allowed = allowed;
    if (!allowed) {
        apply_outputs(false, 0);   // porta abriu: desliga tudo na hora
    }
    xSemaphoreGive(s_actuators_mutex);
}

bool actuators_set(bool relay_on, uint8_t motor_pct)
{
    if (motor_pct > 100) {
        motor_pct = 100;
    }
    xSemaphoreTake(s_actuators_mutex, portMAX_DELAY);
    bool allowed = s_outputs_allowed;
    apply_outputs(allowed && relay_on, allowed ? motor_pct : 0);
    xSemaphoreGive(s_actuators_mutex);
    return allowed;
}
