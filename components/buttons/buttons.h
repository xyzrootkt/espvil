#pragma once

typedef enum {
    BTN_NONE = 0,
    BTN_UP,
    BTN_DOWN,
    BTN_SELECT,
    BTN_LEFT,
    BTN_RIGHT,
} button_t;

void     buttons_init(void);
button_t buttons_poll(void);
