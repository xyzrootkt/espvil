#pragma once

#include "esp_err.h"

#include <stdbool.h>

esp_err_t wifi_manager_init(void);
bool      wifi_manager_is_initialized(void);
