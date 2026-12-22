#pragma once

#include <stdint.h>

void buzzer_init(void);
void buzzer_beep(uint32_t freq, uint32_t duration);
void buzzer_ok(void);
void buzzer_error(void);
