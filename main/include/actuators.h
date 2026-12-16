#ifndef ACTUATORS_H
#define ACTUATORS_H

#include <stdbool.h>
#include <stdint.h>

void actuators_init(void);

void actuators_allow(bool allowed);

bool actuators_set(bool relay_on, uint8_t motor_pct);

#endif
