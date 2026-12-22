#pragma once

#include "esp_err.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLE_MANAGER_MAX_DEVICES 12
#define BLE_MANAGER_NAME_MAX 31

typedef struct {
    char     name[BLE_MANAGER_NAME_MAX + 1];
    char     address[18];
    int8_t   rssi;
    uint8_t  addr_type;
    uint8_t  event_type;
    bool     has_tx_power;
    int8_t   tx_power;
    bool     has_mfg_id;
    uint16_t mfg_id;
} ble_manager_device_t;

typedef struct {
    bool   initialized;
    bool   scanning;
    bool   advertising;
    bool   connected;
    bool   service_registered;
    size_t device_count;
    char   peripheral_name[BLE_MANAGER_NAME_MAX + 1];
} ble_manager_status_t;

esp_err_t ble_manager_init(void);

esp_err_t ble_manager_scan_start(uint8_t seconds);
void      ble_manager_scan_stop(void);
esp_err_t ble_manager_scan_wait(uint32_t timeout_ms);
size_t    ble_manager_scan_results(ble_manager_device_t *out, size_t capacity);

esp_err_t ble_manager_test_start(const char *name);
void      ble_manager_test_stop(void);

void ble_manager_get_status(ble_manager_status_t *out);
