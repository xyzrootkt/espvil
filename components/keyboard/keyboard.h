#pragma once

#include "esp_err.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t keycode;
    uint8_t modifiers;
} keyboard_event_t;

#define KEYBOARD_KEY_ENTER 0x28
#define KEYBOARD_KEY_ESCAPE 0x29
#define KEYBOARD_KEY_BACKSPACE 0x2A
#define KEYBOARD_KEY_TAB 0x2B

#define KEYBOARD_KEY_UP 0x52
#define KEYBOARD_KEY_DOWN 0x51
#define KEYBOARD_KEY_LEFT 0x50
#define KEYBOARD_KEY_RIGHT 0x4F

esp_err_t keyboard_init(void);
bool      keyboard_get_event(keyboard_event_t *event);
bool      keyboard_is_connected(void);
