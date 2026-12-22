#pragma once

#include "lvgl.h"

#include <stdint.h>

#ifndef LCD_FLIP_COLORS
#define LCD_FLIP_COLORS 0
#endif

void          display_init(void);
uint32_t      display_handle(void);
lv_display_t *display_get_handle(void);
