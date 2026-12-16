#ifndef WASHER_FSM_H
#define WASHER_FSM_H

#include "app_types.h"

#define WASH_MAX_TEMP_C    40.0f
#define WASH_MAX_HUM_PCT   90.0f

void washer_fsm_start(void);

bool washer_is_running(wash_state_t state);

uint32_t washer_program_total_s(wash_types_t program);

uint16_t washer_program_rpm(wash_types_t program);

#endif
