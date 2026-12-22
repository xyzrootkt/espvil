#pragma once

#include "buttons.h"

#include <stdint.h>

void ui_init(void);
void ui_handle_button(button_t button);
void ui_tick(void);

void ui_handle_key(uint8_t keycode);
