#include "transfer.h"

#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "usb_drive.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TMP_PATH USB_DRIVE_MOUNT_PATH "/.upload.tmp"

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static char         s_status[96];
static uint32_t     s_status_seq;

static FILE    *s_file;
static char     s_name[TRANSFER_NAME_MAX + 1];
static size_t   s_size;
static size_t   s_received;
static uint32_t s_crc;

void transfer_status_set(const char *fmt, ...) {
    char    line[sizeof(s_status)];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);

    portENTER_CRITICAL(&s_lock);
    memcpy(s_status, line, sizeof(s_status));
    s_status_seq++;
    portEXIT_CRITICAL(&s_lock);
}

uint32_t transfer_status_get(char *out, size_t out_sz) {
    portENTER_CRITICAL(&s_lock);
    strlcpy(out, s_status, out_sz);
    uint32_t seq = s_status_seq;
    portEXIT_CRITICAL(&s_lock);
    return seq;
}

bool transfer_name_ok(const char *name) {
    size_t len = strlen(name);
    if (len == 0 || len > TRANSFER_NAME_MAX || name[0] == '.' || name[len - 1] == '.') {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!isalnum(c) && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

void transfer_path(const char *name, char *out, size_t out_sz) {
    snprintf(out, out_sz, "%s/%s", USB_DRIVE_MOUNT_PATH, name);
}

/* Standard CRC-32 (same result as Python's zlib.crc32). */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    while (len--) {
        crc ^= *data++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void transfer_abort(void) {
    if (s_file) {
        fclose(s_file);
        s_file = NULL;
        unlink(TMP_PATH);
    }
}

size_t transfer_received(void) {
    return s_received;
}

esp_err_t transfer_begin(const char *name, size_t size) {
    transfer_abort();
    if (usb_drive_is_host_mode()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!transfer_name_ok(name)) {
        return ESP_ERR_INVALID_ARG;
    }

    uint64_t total = 0, avail = 0;
    if (size > TRANSFER_MAX_FILE ||
        esp_vfs_fat_info(USB_DRIVE_MOUNT_PATH, &total, &avail) != ESP_OK || size > avail) {
        return ESP_ERR_INVALID_SIZE;
    }

    s_file = fopen(TMP_PATH, "wb");
    if (!s_file) {
        return ESP_FAIL;
    }
    strlcpy(s_name, name, sizeof(s_name));
    s_size     = size;
    s_received = 0;
    s_crc      = 0;
    transfer_status_set("Receiving %s", s_name);
    return ESP_OK;
}

esp_err_t transfer_write(const void *data, size_t len) {
    if (!s_file) {
        return ESP_ERR_INVALID_STATE;
    }
    if (len > s_size - s_received || fwrite(data, 1, len, s_file) != len) {
        transfer_abort();
        transfer_status_set("Upload failed");
        return ESP_FAIL;
    }
    s_crc = crc32_update(s_crc, data, len);
    s_received += len;
    return ESP_OK;
}

esp_err_t transfer_finish(const uint32_t *expected_crc) {
    if (!s_file) {
        return ESP_ERR_INVALID_STATE;
    }
    bool closed = fclose(s_file) == 0;
    s_file      = NULL;

    esp_err_t err = ESP_OK;
    if (!closed || s_received != s_size) {
        err = ESP_ERR_INVALID_SIZE;
    } else if (expected_crc && *expected_crc != s_crc) {
        err = ESP_ERR_INVALID_CRC;
    } else {
        char path[96];
        transfer_path(s_name, path, sizeof(path));
        unlink(path); /* FatFs rename() does not overwrite */
        if (rename(TMP_PATH, path) != 0) {
            err = ESP_FAIL;
        }
    }

    if (err != ESP_OK) {
        unlink(TMP_PATH);
        transfer_status_set("Upload failed");
    } else {
        transfer_status_set("Saved %s (%u B)", s_name, (unsigned)s_size);
    }
    return err;
}
