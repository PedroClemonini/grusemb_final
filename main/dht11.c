#include "dht11.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define DHT11_START_SIGNAL_US   18000   // tempo com a linha em 0 para acordar o sensor
#define DHT11_RETRY_DELAY_US    20000   // pausa entre tentativas de handshake

#define DHT11_OK            0
#define DHT11_FAIL_BITS     4   // 1..3 = fase do handshake que falhou

static portMUX_TYPE s_dht11_mux = portMUX_INITIALIZER_UNLOCKED;

static int wait_for_level(int pin, int level, int timeout_us)
{
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    int waited_us = 0;

    while (gpio_get_level(pin) != level) {
        if (waited_us >= timeout_us) return -1;
        waited_us += 2;
        ets_delay_us(2);
    }
    return waited_us;
}

static void hold_low(int pin, int hold_time_us)
{
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
    ets_delay_us(hold_time_us);
}

static int dht11_transfer(int pin, uint8_t data[5])
{
    // Solta a linha ja dentro da secao critica: o sensor responde 20-40 us depois
    gpio_set_level(pin, 1);
    // Limites com folga sobre o datasheet (40, 80 e 80 us): no valor exato falhava as vezes
    if (wait_for_level(pin, 0, 100) == -1) return 1;
    if (wait_for_level(pin, 1, 120) == -1) return 2;
    if (wait_for_level(pin, 0, 120) == -1) return 3;

    for (int byte_index = 0; byte_index < 5; byte_index++) {
        for (int bit_index = 0; bit_index < 8; bit_index++) {
            int low_us = wait_for_level(pin, 1, 100);    // ~50 us em 0 antes de todo bit
            int high_us = wait_for_level(pin, 0, 100);   // 26 us = bit 0, 70 us = bit 1
            // Sem isto, sensor mudo no meio da leitura vira 5 bytes zero, cujo checksum "confere"
            if (low_us == -1 || high_us == -1) return DHT11_FAIL_BITS;
            // Pulso alto mais longo que o baixo = bit 1. O bit mais significativo vem primeiro.
            data[byte_index] |= (high_us > low_us) << (7 - bit_index);
        }
    }
    return DHT11_OK;
}

int dht11_read(dht11_t *dht11, int max_attempts)
{
    uint8_t received_data[5] = {0};
    int result = -1;

    for (int attempt = 0; attempt < max_attempts; attempt++) {
        memset(received_data, 0, sizeof(received_data));
        hold_low(dht11->pin, DHT11_START_SIGNAL_US);

        portENTER_CRITICAL(&s_dht11_mux);
        result = dht11_transfer(dht11->pin, received_data);
        portEXIT_CRITICAL(&s_dht11_mux);

        // Depois que o sensor respondeu ele precisa de ~1 s de descanso: so repete o handshake
        if (result == DHT11_OK || result == DHT11_FAIL_BITS) break;

        ESP_LOGE("DHT11", "Falhou na fase %d do handshake", result);
        ets_delay_us(DHT11_RETRY_DELAY_US);
    }

    if (result != DHT11_OK) {
        if (result == DHT11_FAIL_BITS) ESP_LOGE("DHT11", "Timeout durante os bits");
        return -1;
    }

    // Checksum: os 8 bits de baixo da soma dos 4 primeiros bytes
    int checksum = (received_data[0] + received_data[1] + received_data[2] + received_data[3]) & 0xff;
    if (checksum != received_data[4]) {
        ESP_LOGE("DHT11", "Checksum errado");
        return -1;
    }

    dht11->humidity = received_data[0] + received_data[1] / 10.0;
    dht11->temperature = received_data[2] + received_data[3] / 10.0;
    return 0;
}
