#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define USB_DRIVE_MOUNT_PATH "/usb"
#define USB_DRIVE_MAX_SCRIPTS 16

typedef struct {
    char name[64];
    char path[96];
} usb_script_entry_t;

esp_err_t usb_drive_init(void);
esp_err_t usb_drive_set_host_mode(bool enable_usb_msc);
bool      usb_drive_is_host_mode(void);
esp_err_t usb_drive_list_lua_scripts(usb_script_entry_t *out, size_t max_items, size_t *out_count);
