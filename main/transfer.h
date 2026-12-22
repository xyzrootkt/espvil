#pragma once

#include "esp_err.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Lifecycle of the two upload methods. Only one runs at a time. */
esp_err_t transfer_wifi_start(char *info, size_t info_sz);
void      transfer_wifi_stop(void);
esp_err_t transfer_ble_start(char *info, size_t info_sz);
void      transfer_ble_stop(void);

/* Status line shared between the transport tasks and the UI task. */
void     transfer_status_set(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
uint32_t transfer_status_get(char *out, size_t out_sz); /* returns change counter */

/* File store used by both transports (one upload at a time). */
#define TRANSFER_MAX_FILE (256 * 1024)
#define TRANSFER_NAME_MAX 63

bool      transfer_name_ok(const char *name);
void      transfer_path(const char *name, char *out, size_t out_sz);
esp_err_t transfer_begin(const char *name, size_t size);
esp_err_t transfer_write(const void *data, size_t len);
esp_err_t transfer_finish(const uint32_t *expected_crc); /* NULL: skip CRC check */
void      transfer_abort(void);
size_t    transfer_received(void);
