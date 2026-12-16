#include "sensors.h"

#include "app_types.h"
#include "dht11.h"
#include "logger.h"
#include "potentiometer.h"
#include "washer_fsm.h"

#define POT_PERIOD_MS     100
#define POT_AVG             4   // media movel das ultimas leituras do potenciometro
#define DHT_EVERY          20   // x POT_PERIOD_MS = 2 s entre leituras do DHT11
#define DHT_MAX_FAILS       3   // falhas seguidas ate considerar o sensor fora do ar

static const char *TAG = "SENSOR";

bool sensors_read_dht(void)
{
    dht11_t dht_reading = { .pin = DHT11_PIN };
    if (dht11_read(&dht_reading, 1) != 0) {
        return false;
    }
    machine_status_t *status = app_status_lock();
    if (status != NULL) {
        status->temperature_c = dht_reading.temperature;
        status->humidity_pct = dht_reading.humidity;
        status->sensors_ok = true;
        app_status_unlock();
    }
    return true;
}

static void pot_update(void)
{
    // Buffer circular com as ultimas POT_AVG leituras (static: sobrevive entre chamadas)
    static int recent_readings[POT_AVG];
    static int next_slot;       // onde entra a proxima leitura
    static int filled_slots;    // quantas posicoes ja tem leitura valida (ate POT_AVG)

    recent_readings[next_slot] = potentiometer_read_raw();
    next_slot = (next_slot + 1) % POT_AVG;
    if (filled_slots < POT_AVG) {
        filled_slots++;
    }

    // Media so das posicoes preenchidas, para as primeiras leituras nao puxarem para 0
    int sum = 0;
    for (int slot = 0; slot < filled_slots; slot++) {
        sum += recent_readings[slot];
    }
    int average_raw = sum / filled_slots;

    // Comeca invalido (WASH_TYPE_COUNT) para a primeira leitura definir o tipo sem histerese
    static wash_types_t knob_type = WASH_TYPE_COUNT;
    knob_type = potentiometer_raw_to_type(average_raw, knob_type);

    machine_status_t *status = app_status_lock();
    if (status != NULL) {
        status->pot_raw = (uint16_t)average_raw;
        status->pot_type = knob_type;
        app_status_unlock();
    }
}

static void dht_update(void)
{
    static int consecutive_failures;

    if (!sensors_read_dht()) {
        if (++consecutive_failures < DHT_MAX_FAILS) {
            return;                 // falha isolada: mantem a ultima leitura boa
        }
        if (consecutive_failures == DHT_MAX_FAILS) {
            APP_LOGE(TAG, "DHT11 nao responde");   // loga so na primeira vez
        }
        machine_status_t *status = app_status_lock();
        if (status != NULL) {
            status->sensors_ok = false;
            app_status_unlock();
        }
        app_post_event(EVT_SENSOR_FAIL, 0);
        return;
    }

    if (consecutive_failures >= DHT_MAX_FAILS) {
        APP_LOGI(TAG, "DHT11 voltou a responder");
        app_post_event(EVT_SENSOR_OK, 0);
    }
    consecutive_failures = 0;

    // Repete o evento enquanto durar a condicao; a FSM ignora quando nao se aplica
    // (ex.: em espera, temperatura alta nao interrompe nada)
    machine_status_t status;
    if (app_status_get(&status)) {
        if (status.temperature_c > WASH_MAX_TEMP_C) {
            app_post_event(EVT_OVERTEMP, (int32_t)(status.temperature_c * 10));
        } else if (status.humidity_pct > WASH_MAX_HUM_PCT) {
            app_post_event(EVT_LEAK, (int32_t)(status.humidity_pct * 10));
        }
    }
}

static void sensor_task(void *arg)
{
    TickType_t last_wake = xTaskGetTickCount();
    int loops_since_dht = 0;

    while (1) {
        pot_update();
        if (++loops_since_dht >= DHT_EVERY) {
            loops_since_dht = 0;
            dht_update();
        }
        // vTaskDelayUntil (e nao vTaskDelay): mantem o periodo certo mesmo
        // quando a leitura do DHT11 demora alguns milissegundos
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(POT_PERIOD_MS));
    }
}

void sensors_start(void)
{
    app_task_create(sensor_task, "sensor", TASK_SENSOR_STACK, TASK_SENSOR_PRIO, CORE_CONTROL);
}
