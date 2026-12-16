#include "buzzer.h"

#include <stdint.h>

#include "driver/ledc.h"
#include "driver/gpio.h"
#include "esp_err.h"

#include "app_types.h"

#define BUZZER_LEDC_CHANNEL LEDC_CHANNEL_0
#define BUZZER_LEDC_TIMER   LEDC_TIMER_0
#define BUZZER_PIN          GPIO_NUM_4   // BUZ -> R4 -> base do BC547 (Q4), buzzer em 5 V

#define BUZZER_DUTY_ON      512   // 50% de 1023 (PWM de 10 bits): onda quadrada, som mais alto

typedef struct {
    uint16_t freq_hz;      // 0 = silencio (pausa entre notas)
    uint16_t duration_ms;  // 0 = fim do som
} note_t;

static const note_t k_key_sound[]   = { { 2500, 40 }, { 0 } };
static const note_t k_start_sound[] = { { 2000, 80 }, { 0, 60 }, { 2600, 120 }, { 0 } };
static const note_t k_end_sound[]   = { { 1047, 150 }, { 1319, 150 }, { 1568, 150 }, { 2093, 400 }, { 0 } };  // do-mi-sol-do
static const note_t k_alarm_sound[] = { { 2800, 200 }, { 0, 200 }, { 2000, 200 }, { 0, 400 }, { 0 } };
static const note_t k_deny_sound[]  = { { 400, 250 }, { 0 } };

static const note_t *const k_sounds[BUZ_COUNT] = {
    [BUZ_KEY]   = k_key_sound,
    [BUZ_START] = k_start_sound,
    [BUZ_END]   = k_end_sound,
    [BUZ_ALARM] = k_alarm_sound,
    [BUZ_DENY]  = k_deny_sound,
    [BUZ_STOP]  = NULL,
};

void buzzer_init(void)
{
    ledc_timer_config_t pwm_timer = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num       = BUZZER_LEDC_TIMER,
        .freq_hz         = 2000,    // qualquer valor: cada nota troca a frequencia
        .clk_cfg         = LEDC_AUTO_CLK
    };
    ESP_ERROR_CHECK(ledc_timer_config(&pwm_timer));

    ledc_channel_config_t pwm_channel = {
        .gpio_num   = BUZZER_PIN,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = BUZZER_LEDC_CHANNEL,
        .timer_sel  = BUZZER_LEDC_TIMER,
        .duty       = 0,            // comeca em silencio
        .hpoint     = 0
    };
    ESP_ERROR_CHECK(ledc_channel_config(&pwm_channel));
}

static void tone_set(uint32_t freq_hz)
{
    if (freq_hz > 0) {
        ESP_ERROR_CHECK(ledc_set_freq(LEDC_LOW_SPEED_MODE, BUZZER_LEDC_TIMER, freq_hz));
    }
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, BUZZER_LEDC_CHANNEL,
                                  freq_hz > 0 ? BUZZER_DUTY_ON : 0));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, BUZZER_LEDC_CHANNEL));
}

static void buzzer_task(void *arg)
{
    const note_t *current_sound = NULL;   // NULL = em silencio
    int note_index = 0;

    while (1) {
        // Tocando: espera a duracao da nota. Em silencio: espera um pedido para sempre.
        TickType_t wait_ticks = portMAX_DELAY;
        if (current_sound != NULL) {
            tone_set(current_sound[note_index].freq_hz);
            wait_ticks = pdMS_TO_TICKS(current_sound[note_index].duration_ms);
        }

        // A espera da nota e a espera da fila: um pedido novo interrompe o som atual
        buzzer_pattern_t request;
        if (xQueueReceive(q_buzzer, &request, wait_ticks) == pdTRUE) {
            if (request == BUZ_KEY && current_sound == k_alarm_sound) {
                continue;           // bipe de tecla nao cala o alarme
            }
            current_sound = (request < BUZ_COUNT) ? k_sounds[request] : NULL;
            note_index = 0;
        } else if (current_sound[++note_index].duration_ms == 0) {
            // Chegou ao fim da lista
            note_index = 0;
            if (current_sound != k_alarm_sound) {   // so o alarme se repete
                current_sound = NULL;
            }
        }
        if (current_sound == NULL) {
            tone_set(0);
        }
    }
}

void buzzer_start(void)
{
    app_task_create(buzzer_task, "buzzer", TASK_BUZZER_STACK, TASK_BUZZER_PRIO, CORE_IO);
}
