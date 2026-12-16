#include "buttons.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"

#include "app_types.h"
#include "logger.h"

// Placa Avaliacao_1: BT1 -> GPIO34, BT2 -> GPIO35.
// O botao liga o pino a 3,3 V; R13/R14 (10k) fazem pull-down externo.
// GPIO34..39 sao somente entrada e NAO possuem pull-up/pull-down interno.
#define BUTTON_PROGRAM_PIN GPIO_NUM_34 // BT1
#define BUTTON_START_PIN   GPIO_NUM_35 // BT2

// Pressionado = nivel alto (por causa do pull-down externo)
#define BUTTON_PRESSED_LEVEL 1

#define DEBOUNCE_MS     30   // tempo que a leitura precisa ficar igual para valer
#define LONG_PRESS_MS 2000   // segurando o BT2 por isso, vira "cancelar"
#define SAMPLE_MS       10   // intervalo entre leituras enquanto algum botao esta em uso

static const char *TAG = "INPUT";

typedef struct {
    gpio_num_t pin;
    bool is_pressed;           // estado ja filtrado (o que vale para o resto do sistema)
    bool is_settling;          // a leitura mudou e estamos esperando o debounce confirmar
    bool long_press_sent;      // ja avisou o toque longo deste aperto (avisa so uma vez)
    TickType_t settle_start;   // quando a leitura comecou a ficar diferente
    TickType_t press_start;    // quando o aperto foi confirmado (para medir o toque longo)
} button_t;

static void IRAM_ATTR button_isr(void *arg)
{
    uint32_t pin = (uint32_t)arg;
    BaseType_t higher_priority_woken = pdFALSE;
    xQueueSendFromISR(q_btn_isr, &pin, &higher_priority_woken);
    portYIELD_FROM_ISR(higher_priority_woken);   // troca de task na saida, se a input_task acordou
}

void buttons_init(void)
{
    gpio_config_t button_config = {
        .pin_bit_mask = (1ULL << BUTTON_PROGRAM_PIN) | (1ULL << BUTTON_START_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,       // o pull-down e externo, na placa
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE           // apertar e soltar acordam a task
    };
    ESP_ERROR_CHECK(gpio_config(&button_config));
}

static void on_press(button_t *button)
{
    if (button->pin == BUTTON_PROGRAM_PIN) {
        APP_LOGI(TAG, "BT1: programa");
        app_post_event(EVT_BTN_PROGRAM, 0);
    }
}

static void on_release(button_t *button)
{
    if (button->pin == BUTTON_START_PIN && !button->long_press_sent) {
        APP_LOGI(TAG, "BT2: iniciar/pausar");
        app_post_event(EVT_BTN_START, 0);
    }
}

static void on_long_press(button_t *button)
{
    if (button->pin == BUTTON_START_PIN) {
        APP_LOGI(TAG, "BT2 longo: cancelar");
        app_post_event(EVT_BTN_CANCEL, 0);
    }
}

static bool button_update(button_t *button)
{
    TickType_t now = xTaskGetTickCount();
    bool reading_pressed = gpio_get_level(button->pin) == BUTTON_PRESSED_LEVEL;

    if (reading_pressed == button->is_pressed) {
        // Leitura igual ao estado aceito: foi ruido (ou nada mudou), cancela a espera
        button->is_settling = false;
    } else if (!button->is_settling) {
        // Leitura diferente pela primeira vez: comeca a contar o debounce
        button->is_settling = true;
        button->settle_start = now;
    } else if (now - button->settle_start >= pdMS_TO_TICKS(DEBOUNCE_MS)) {
        // Ficou diferente por DEBOUNCE_MS seguidos: a mudanca e de verdade
        button->is_settling = false;
        button->is_pressed = reading_pressed;
        if (reading_pressed) {
            button->press_start = now;
            button->long_press_sent = false;
            on_press(button);
        } else {
            on_release(button);
        }
    }

    // Toque longo: dispara uma unica vez, quando completa o tempo, sem esperar soltar
    if (button->is_pressed && !button->long_press_sent &&
        now - button->press_start >= pdMS_TO_TICKS(LONG_PRESS_MS)) {
        button->long_press_sent = true;
        on_long_press(button);
    }
    return button->is_pressed || button->is_settling;
}

static void input_task(void *arg)
{
    button_t buttons[] = {
        { .pin = BUTTON_PROGRAM_PIN },
        { .pin = BUTTON_START_PIN },
    };
    bool any_button_busy = false;
    uint32_t pin_from_isr;   // qual pino a ISR avisou (so serve para acordar a task)

    while (1) {
        // Tudo solto: dorme ate a ISR acordar. Algum botao em uso: le de novo em SAMPLE_MS.
        xQueueReceive(q_btn_isr, &pin_from_isr, any_button_busy ? pdMS_TO_TICKS(SAMPLE_MS) : portMAX_DELAY);

        any_button_busy = false;
        for (size_t index = 0; index < sizeof(buttons) / sizeof(buttons[0]); index++) {
            any_button_busy |= button_update(&buttons[index]);
        }
    }
}

void buttons_start(void)
{
    app_task_create(input_task, "input", TASK_INPUT_STACK, TASK_INPUT_PRIO, CORE_CONTROL);
    // O numero do pino vai como argumento da ISR, para ela saber quem chamou
    ESP_ERROR_CHECK(gpio_isr_handler_add(BUTTON_PROGRAM_PIN, button_isr, (void *)BUTTON_PROGRAM_PIN));
    ESP_ERROR_CHECK(gpio_isr_handler_add(BUTTON_START_PIN, button_isr, (void *)BUTTON_START_PIN));
}
