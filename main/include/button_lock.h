#ifndef BUTTON_LOCK_H
#define BUTTON_LOCK_H

#include <stdbool.h>

void button_lock_init(void);

bool button_lock_is_locked(void);

void button_lock_start(void);

#endif
