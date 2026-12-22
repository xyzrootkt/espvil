#include "wifi_manager.h"

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

static esp_netif_t *s_sta_netif;

static bool s_wifi_initialized;
static bool s_wifi_started;

bool wifi_manager_is_initialized(void) {
    return s_wifi_initialized;
}

esp_err_t wifi_manager_init(void) {
    if (s_wifi_initialized) {
        return ESP_OK;
    }

    esp_err_t err = nvs_flash_init();

    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();

        if (err != ESP_OK) {
            return err;
        }

        err = nvs_flash_init();
    }

    if (err != ESP_OK) {
        return err;
    }

    err = esp_netif_init();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    err = esp_event_loop_create_default();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    s_sta_netif = esp_netif_create_default_wifi_sta();

    if (!s_sta_netif) {
        return ESP_ERR_NO_MEM;
    }

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();

    err = esp_wifi_init(&config);

    if (err != ESP_OK) {
        goto fail;
    }

    s_wifi_initialized = true;

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);

    if (err != ESP_OK) {
        goto fail;
    }

    err = esp_wifi_set_mode(WIFI_MODE_STA);

    if (err != ESP_OK) {
        goto fail;
    }

    err = esp_wifi_start();

    if (err != ESP_OK) {
        goto fail;
    }

    s_wifi_started = true;

    return ESP_OK;

fail:
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }

    if (s_wifi_initialized) {
        esp_wifi_deinit();
        s_wifi_initialized = false;
    }

    if (s_sta_netif) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
    }

    return err;
}
