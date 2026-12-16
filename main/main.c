#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "actuators.h"
#include "app_types.h"
#include "ble_status.h"
#include "button_lock.h"
#include "buttons.h"
#include "buzzer.h"
#include "display.h"
#include "leds.h"
#include "logger.h"
#include "potentiometer.h"
#include "sensors.h"
#include "washer_fsm.h"

static const char *TAG = "MAIN";

static void boot_check(void)
{
    leds_set(true, false, false);
    vTaskDelay(pdMS_TO_TICKS(400));
    leds_set(false, true, false);
    vTaskDelay(pdMS_TO_TICKS(400));
    leds_set(false, false, true);
    vTaskDelay(pdMS_TO_TICKS(400));

    if (!sensors_read_dht()) {
        ESP_LOGW(TAG, "DHT11 nao respondeu ao ligar");
    }
}

static void nvs_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // Particao cheia ou de outra versao do IDF: apaga e comeca de novo
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== Simulador de Maquina de Lavar ===");

    actuators_init();     // primeiro: garante rele e motor desligados
    app_rtos_init();      // filas, mutexes e semaforos ANTES de qualquer task
    leds_init();
    buzzer_init();
    buttons_init();
    button_lock_init();
    potentiometer_init();
    display_init();
    nvs_init();
    ble_status_init();
    ESP_ERROR_CHECK(gpio_install_isr_service(0));   // servico unico que distribui as ISRs por pino

    boot_check();

    // Quem consome as filas sobe antes de quem produz: assim nenhuma mensagem
    // fica parada numa fila sem ninguem para ler
    logger_start();
    buzzer_start();
    washer_fsm_start();
    button_lock_start();
    buttons_start();
    sensors_start();
    leds_start();
    display_start();
    ble_status_start();   // por ultimo: so le o status que as outras tasks montam

    ESP_LOGI(TAG, "Pronta");
    // app_main pode retornar: a task "main" do IDF e apagada e as demais seguem rodando.
}
