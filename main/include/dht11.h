#ifndef DHT11_H
#define DHT11_H

#include <driver/gpio.h>
#include <stdio.h>
#include <string.h>
#include <rom/ets_sys.h>
#include "esp_log.h"

// Placa Avaliacao_1: J7 pino 2 -> GPIO27, pull-up R20 (10k) para 3,3 V
#define DHT11_PIN GPIO_NUM_27

typedef struct {
    int pin;              // GPIO ligado ao pino de dados do sensor
    float temperature;    // graus Celsius
    float humidity;       // umidade relativa, %
} dht11_t;

int dht11_read(dht11_t *dht11, int max_attempts);

#endif
