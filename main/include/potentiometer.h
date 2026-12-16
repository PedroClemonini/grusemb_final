#ifndef POTENTIOMETER_H
#define POTENTIOMETER_H

#include <stdint.h>

#include "app_types.h"

#define POT_ADC_MAX   4095   // maior leitura do ADC de 12 bits
#define POT_HYST        80   // ~2% do curso: folga nas fronteiras entre tipos

void potentiometer_init(void);

int potentiometer_read_raw(void);

wash_types_t potentiometer_raw_to_type(int adc_raw, wash_types_t current_type);

#endif
