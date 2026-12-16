#ifndef LEDS_H
#define LEDS_H

#include <stdbool.h>

void leds_init(void);

void leds_set(bool red_on, bool yellow_on, bool green_on);

void leds_start(void);

#endif
