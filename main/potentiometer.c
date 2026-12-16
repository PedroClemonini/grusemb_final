#include "potentiometer.h"

#include <stdint.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"

// Placa Avaliacao_1: RV1 -> GPIO36 (SENSOR_VP) = ADC1_CHANNEL_0
// (GPIO32 na placa e o MOSFET_CTRL, nao pode ser usado como ADC)
#define POT_ADC_CHANNEL ADC_CHANNEL_0
#define POT_ADC_UNIT    ADC_UNIT_1

// Handle do ADC1, criado em potentiometer_init() e usado nas leituras
static adc_oneshot_unit_handle_t s_adc_handle;

void potentiometer_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = POT_ADC_UNIT,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_config, &s_adc_handle));

    adc_oneshot_chan_cfg_t channel_config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT, // 12 bits: 0 a 4095
        .atten = ADC_ATTEN_DB_12,         // atenuacao maxima: mede o curso todo, 0 a 3,3 V
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc_handle, POT_ADC_CHANNEL, &channel_config));
}

int potentiometer_read_raw(void)
{
    int adc_raw = 0;
    ESP_ERROR_CHECK(adc_oneshot_read(s_adc_handle, POT_ADC_CHANNEL, &adc_raw));
    return adc_raw;
}

wash_types_t potentiometer_raw_to_type(int adc_raw, wash_types_t current_type)
{
    // Largura de cada faixa em contagens do ADC: 4096 / 7 = 585
    const int counts_per_type = (POT_ADC_MAX + 1) / WASH_TYPE_COUNT;

    // Garante a leitura dentro de 0..4095
    if (adc_raw < 0)           adc_raw = 0;
    if (adc_raw > POT_ADC_MAX) adc_raw = POT_ADC_MAX;

    // Histerese. Na primeira chamada current_type = WASH_TYPE_COUNT (invalido):
    // ainda nao ha tipo atual, entao pula direto para o calculo da faixa.
    if (current_type < WASH_TYPE_COUNT) {
        int keep_from = (int)current_type * counts_per_type - POT_HYST;
        int keep_until = ((int)current_type + 1) * counts_per_type + POT_HYST;   // exclusivo
        if (adc_raw >= keep_from && adc_raw < keep_until) {
            return current_type;
        }
    }

    // Saiu da faixa (ou primeira leitura): o tipo e a faixa onde a leitura caiu
    int band = adc_raw / counts_per_type;            // 0..7
    if (band >= WASH_TYPE_COUNT) {
        // 7 * 585 = 4095: so a leitura maxima cai numa 8a faixa; fica no ultimo tipo (ECO)
        band = WASH_TYPE_COUNT - 1;
    }
    return (wash_types_t)band;
}
