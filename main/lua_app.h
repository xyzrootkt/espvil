#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char title[48];
    char description[80];
} lua_script_meta_t;

esp_err_t lua_app_init(void);
void      lua_app_read_meta(const char *path, lua_script_meta_t *out_meta);
esp_err_t lua_app_run_file(const char *path, char *out_log, size_t out_sz);

/* Minimal hardware/radio hooks used by Lua API bindings */
void     rt_sniffer_set(bool enable);
bool     rt_sniffer_is_enabled(void);
uint32_t rt_sniffer_mgmt_count(void);
