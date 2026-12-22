#include "usb_drive.h"

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_vfs_fat.h"
#include "wear_levelling.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "espvil-storage";

static wl_handle_t s_wl_handle = WL_INVALID_HANDLE;
static bool        s_fs_mounted;

static esp_err_t mount_fat_for_app(void) {
    if (s_fs_mounted) {
        return ESP_OK;
    }

    const esp_vfs_fat_mount_config_t mount_cfg = {
        .max_files              = 4,
        .format_if_mount_failed = true,
        .allocation_unit_size   = CONFIG_WL_SECTOR_SIZE,
    };

    esp_err_t err =
        esp_vfs_fat_spiflash_mount_rw_wl(USB_DRIVE_MOUNT_PATH, "storage", &mount_cfg, &s_wl_handle);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "FAT mount failed: %s", esp_err_to_name(err));
        return err;
    }

    s_fs_mounted = true;

    ESP_LOGI(TAG, "Storage mounted at %s", USB_DRIVE_MOUNT_PATH);

    return ESP_OK;
}

esp_err_t usb_drive_init(void) {
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");

    if (part == NULL) {
        ESP_LOGE(TAG, "Storage partition not found");
        return ESP_ERR_NOT_FOUND;
    }

    return mount_fat_for_app();
}

esp_err_t usb_drive_set_host_mode(bool enable_usb_msc) {
    if (enable_usb_msc) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return mount_fat_for_app();
}

bool usb_drive_is_host_mode(void) {
    return false;
}

esp_err_t usb_drive_list_lua_scripts(usb_script_entry_t *out, size_t max_items, size_t *out_count) {
    if (out == NULL || out_count == NULL || max_items == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    *out_count = 0;

    esp_err_t err = mount_fat_for_app();

    if (err != ESP_OK) {
        return err;
    }

    DIR *dir = opendir(USB_DRIVE_MOUNT_PATH);

    if (dir == NULL) {
        return ESP_FAIL;
    }

    struct dirent *ent;
    size_t         count = 0;

    while ((ent = readdir(dir)) != NULL && count < max_items) {
        size_t len = strlen(ent->d_name);

        if (len <= 4 || strcmp(ent->d_name + len - 4, ".lua") != 0) {
            continue;
        }

        char full_path[300];

        int needed =
            snprintf(full_path, sizeof(full_path), "%s/%s", USB_DRIVE_MOUNT_PATH, ent->d_name);

        if (needed < 0 || (size_t)needed >= sizeof(full_path)) {
            continue;
        }

        strlcpy(out[count].name, ent->d_name, sizeof(out[count].name));
        strlcpy(out[count].path, full_path, sizeof(out[count].path));

        count++;
    }

    closedir(dir);

    *out_count = count;

    return ESP_OK;
}
