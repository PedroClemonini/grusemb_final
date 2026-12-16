#include "display.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app_types.h"
#include "ssd1306_esp32.h"
#include "washer_fsm.h"

#define DISPLAY_PERIOD_MS   250                    // intervalo entre atualizacoes da tela
#define SCREEN_LINES          8                    // 64 px de altura / 8 px por linha
#define SCREEN_COLS          16                    // 128 px de largura / 8 px por caractere
#define LINE_HEIGHT_PX        8
#define PROGRESS_BAR_WIDTH  (SCREEN_COLS - 2)      // descontando o '[' e o ']'

typedef char screen_t[SCREEN_LINES][SCREEN_COLS + 1];

static ssd1306_framebuffer_t *s_framebuffer;

static void put(screen_t screen, int line, const char *format, ...) __attribute__((format(printf, 3, 4)));
static void put(screen_t screen, int line, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(screen[line], SCREEN_COLS + 1, format, args);
    va_end(args);
}

static void draw(screen_t screen)
{
    if (xSemaphoreTake(mtx_i2c, pdMS_TO_TICKS(100)) != pdTRUE) {
        return;
    }
    ssd1306_clear(s_framebuffer);
    for (int line = 0; line < SCREEN_LINES; line++) {
        ssd1306_add_text(s_framebuffer, 0, line * LINE_HEIGHT_PX, screen[line]);
    }
    ssd1306_draw(s_framebuffer);
    xSemaphoreGive(mtx_i2c);
}

static void put_sensors(screen_t screen, int line, const machine_status_t *status)
{
    if (status->sensors_ok) {
        put(screen, line, "%.0fC  %.0f%% umid", status->temperature_c, status->humidity_pct);
    } else {
        put(screen, line, "DHT11: falha");
    }
}

static void put_time(screen_t screen, int line, const char *label, uint32_t seconds)
{
    put(screen, line, "%-7s %02u:%02u", label, (unsigned)(seconds / 60), (unsigned)(seconds % 60));
}

static void put_selector(screen_t screen, int line, wash_types_t selected_type)
{
    char ruler[WASH_TYPE_COUNT + 1];
    for (int type = 0; type < WASH_TYPE_COUNT; type++) {
        ruler[type] = (type == selected_type) ? '#' : '-';
    }
    ruler[WASH_TYPE_COUNT] = '\0';

    // Para o usuario a contagem comeca em 1, por isso o "+ 1"
    put(screen, line, "[%s]  %d/%d", ruler, selected_type + 1, WASH_TYPE_COUNT);
}

static void put_progress(screen_t screen, int line, const machine_status_t *status)
{
    uint32_t total_s = washer_program_total_s(status->program);

    // Limita o restante ao total, para a conta abaixo nunca ficar negativa
    uint32_t remaining_s = status->total_remaining_s < total_s ? status->total_remaining_s : total_s;
    int filled_cells = (total_s - remaining_s) * PROGRESS_BAR_WIDTH / total_s;

    char *text = screen[line];
    text[0] = '[';
    for (int cell = 0; cell < PROGRESS_BAR_WIDTH; cell++) {
        text[1 + cell] = (cell < filled_cells) ? '#' : '-';
    }
    text[SCREEN_COLS - 1] = ']';
    text[SCREEN_COLS] = '\0';
}

static void render(screen_t screen, const machine_status_t *status)
{
    switch (status->state) {
    case WASH_STATE_IDLE:
        // Espera: mostra o programa escolhido no potenciometro e o que ele vai fazer
        put(screen, 0, "MAQUINA DE LAVAR");
        put(screen, 2, "Prog: %s", app_program_name(status->program));
        put_selector(screen, 3, status->program);
        put_time(screen, 4, "Tempo:", washer_program_total_s(status->program));
        put(screen, 5, "Centr: %u rpm", washer_program_rpm(status->program));
        put_sensors(screen, 6, status);
        put(screen, 7, "%s", status->door_locked ? "BT2 = iniciar" : "Trave a porta");
        break;

    case WASH_STATE_PAUSED:
        // resume_state = fase em que o ciclo parou e para onde volta
        put(screen, 0, "PAUSADO");
        put(screen, 1, "Prog: %s", app_program_name(status->program));
        put(screen, 2, "Fase: %s", app_state_name(status->resume_state));
        put_time(screen, 3, "Falta:", status->total_remaining_s);
        put(screen, 5, "%s", status->door_locked ? "BT2 = continuar" : "PORTA ABERTA!");
        put(screen, 7, "Segure = cancela");
        break;

    case WASH_STATE_ERROR:
        put(screen, 0, "*** ERRO ***");
        put(screen, 2, "%s", app_error_name(status->error));
        put_sensors(screen, 4, status);
        put(screen, 6, "BT2 = verificar");
        put(screen, 7, "Segure = cancela");
        break;

    case WASH_STATE_DONE:
        put(screen, 0, "MAQUINA DE LAVAR");
        put(screen, 2, "CICLO CONCLUIDO!");
        put(screen, 4, "Prog: %s", app_program_name(status->program));
        put(screen, 6, "Abra a porta ou");
        put(screen, 7, "aperte um botao");
        break;

    default:
        // Fases do ciclo (ENCHENDO ate DRENAGEM)
        put(screen, 0, "%s", app_state_name(status->state));
        put(screen, 1, "Prog: %s", app_program_name(status->program));
        put_progress(screen, 2, status);
        put_time(screen, 3, "Fase:", status->phase_remaining_s);
        put_time(screen, 4, "Total:", status->total_remaining_s);

        // Linha 5: o que esta ligado agora. O rele aciona a valvula ao encher
        // e a bomba ao drenar; nas outras fases quem trabalha e o motor.
        if (status->relay_on) {
            put(screen, 5, "%s", status->state == WASH_STATE_FILLING ? "Valvula ligada" : "Bomba ligada");
        } else if (status->state == WASH_STATE_SPINNING) {
            put(screen, 5, "Motor: %u rpm", washer_program_rpm(status->program));
        } else {
            put(screen, 5, "Motor: %u%%", status->motor_duty_pct);
        }
        put_sensors(screen, 6, status);
        put(screen, 7, "BT2 = pausar");
        break;
    }
}

void display_init(void)
{
    s_framebuffer = ssd1306_new();

    // Tela de abertura, ate a display_task assumir
    screen_t splash = { 0 };
    put(splash, 0, "MAQUINA DE LAVAR");
    put(splash, 3, "Iniciando...");
    draw(splash);
}

static void display_task(void *arg)
{
    static screen_t on_screen;   // o que esta no OLED agora (static: fora da pilha da task)
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        machine_status_t status;
        if (app_status_get(&status)) {
            screen_t next_screen = { 0 };
            render(next_screen, &status);

            // Redesenhar leva tempo no I2C: so manda quando o texto mudou
            if (memcmp(next_screen, on_screen, sizeof(on_screen)) != 0) {
                draw(next_screen);
                memcpy(on_screen, next_screen, sizeof(on_screen));
            }
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(DISPLAY_PERIOD_MS));
    }
}

void display_start(void)
{
    app_task_create(display_task, "display", TASK_DISPLAY_STACK, TASK_DISPLAY_PRIO, CORE_IO);
}
