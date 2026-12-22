#include "ble_manager.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_id.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include <stdio.h>
#include <string.h>

void ble_store_config_init(void);

#define TAG "espvil-ble"

#define BLE_DEFAULT_PERIPH_NAME "ESPVIL Test"
#define BLE_TEST_CHR_MAX_LEN 128
#define BLE_ADV_NAME_MAX 26
#define BLE_SYNC_TIMEOUT_MS 5000

#define BLE_EVT_SYNCED BIT0
#define BLE_EVT_SCAN_DONE BIT1
#define BLE_EVT_DISCONNECTED BIT2

/* Project-owned ESPVil Test Peripheral UUIDs: e5b1100X-7a3c-4c8e-9f21-657370766c00 */
#define ESPVIL_TEST_UUID(x)                                                                        \
    BLE_UUID128_INIT(0x00, 0x6c, 0x76, 0x70, 0x73, 0x65, 0x21, 0x9f, 0x8e, 0x4c, 0x3c, 0x7a, (x),  \
                     0x10, 0xb1, 0xe5)

static const ble_uuid128_t s_test_svc_uuid = ESPVIL_TEST_UUID(0x01);
static const ble_uuid128_t s_test_chr_uuid = ESPVIL_TEST_UUID(0x02);

static portMUX_TYPE       s_sync_init_lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t  s_api_mutex;
static SemaphoreHandle_t  s_state_mutex;
static EventGroupHandle_t s_events;

static bool     s_initialized;
static bool     s_synced;
static bool     s_scanning;
static bool     s_advertising;
static bool     s_connected;
static bool     s_test_enabled;
static bool     s_service_registered;
static uint8_t  s_addr_type;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_test_chr_handle;

static char s_peripheral_name[BLE_MANAGER_NAME_MAX + 1] = BLE_DEFAULT_PERIPH_NAME;

static uint8_t s_test_chr_val[BLE_TEST_CHR_MAX_LEN] = "ESPVIL Test Ready";
static size_t  s_test_chr_len                       = 17;

static ble_manager_device_t s_devices[BLE_MANAGER_MAX_DEVICES];
static size_t               s_device_count;

static esp_err_t ensure_sync_primitives(void) {
    if (s_api_mutex && s_state_mutex && s_events) {
        return ESP_OK;
    }

    SemaphoreHandle_t  api_mtx   = xSemaphoreCreateMutex();
    SemaphoreHandle_t  state_mtx = xSemaphoreCreateMutex();
    EventGroupHandle_t events    = xEventGroupCreate();

    if (!api_mtx || !state_mtx || !events) {
        if (api_mtx) {
            vSemaphoreDelete(api_mtx);
        }
        if (state_mtx) {
            vSemaphoreDelete(state_mtx);
        }
        if (events) {
            vEventGroupDelete(events);
        }
        return ESP_ERR_NO_MEM;
    }

    portENTER_CRITICAL(&s_sync_init_lock);
    if (!s_api_mutex) {
        s_api_mutex = api_mtx;
        api_mtx     = NULL;
    }
    if (!s_state_mutex) {
        s_state_mutex = state_mtx;
        state_mtx     = NULL;
    }
    if (!s_events) {
        s_events = events;
        events   = NULL;
    }
    portEXIT_CRITICAL(&s_sync_init_lock);

    if (api_mtx) {
        vSemaphoreDelete(api_mtx);
    }
    if (state_mtx) {
        vSemaphoreDelete(state_mtx);
    }
    if (events) {
        vEventGroupDelete(events);
    }

    return ESP_OK;
}

static int test_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t buf[BLE_TEST_CHR_MAX_LEN];
        size_t  len = 0;

        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        len = s_test_chr_len;
        if (len > sizeof(buf)) {
            len = sizeof(buf);
        }
        if (len > 0) {
            memcpy(buf, s_test_chr_val, len);
        }
        xSemaphoreGive(s_state_mutex);

        int rc = os_mbuf_append(ctxt->om, buf, (uint16_t)len);
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t pkt_len = OS_MBUF_PKTLEN(ctxt->om);
        if (pkt_len > BLE_TEST_CHR_MAX_LEN) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }

        uint8_t  buf[BLE_TEST_CHR_MAX_LEN];
        uint16_t flat_len = 0;
        if (pkt_len > 0 && ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &flat_len) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        if (flat_len > 0) {
            memcpy(s_test_chr_val, buf, flat_len);
        }
        s_test_chr_len = flat_len;
        xSemaphoreGive(s_state_mutex);

        ESP_LOGI(TAG, "Test characteristic updated (%u bytes)", (unsigned)flat_len);
        return 0;
    }

    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_test_svc_uuid.u,
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {
                    .uuid       = &s_test_chr_uuid.u,
                    .access_cb  = test_chr_access,
                    .val_handle = &s_test_chr_handle,
                    .flags =
                        BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
                },
                {0},
            },
    },
    {0},
};

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg);

static int start_advertising_for_name(const char *name) {
    size_t full_len = strlen(name);
    size_t adv_len  = full_len > BLE_ADV_NAME_MAX ? BLE_ADV_NAME_MAX : full_len;

    ble_svc_gap_device_name_set(name);

    struct ble_hs_adv_fields fields = {
        .flags            = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .name             = (const uint8_t *)name,
        .name_len         = (uint8_t)adv_len,
        .name_is_complete = (adv_len == full_len) ? 1 : 0,
    };

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to set adv fields: %d", rc);
        return rc;
    }

    struct ble_hs_adv_fields rsp_fields = {
        .uuids128             = &s_test_svc_uuid,
        .num_uuids128         = 1,
        .uuids128_is_complete = 1,
    };

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to set scan response fields: %d", rc);
        return rc;
    }

    struct ble_gap_adv_params adv_params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };

    rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &adv_params, ble_gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to start advertising: %d", rc);
    }
    return rc;
}

static void record_discovered_device(const struct ble_gap_disc_desc *disc) {
    char addr_str[18];
    snprintf(addr_str, sizeof(addr_str), "%02X:%02X:%02X:%02X:%02X:%02X", disc->addr.val[5],
             disc->addr.val[4], disc->addr.val[3], disc->addr.val[2], disc->addr.val[1],
             disc->addr.val[0]);

    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    bool parsed = disc->data != NULL && disc->length_data > 0 &&
                  ble_hs_adv_parse_fields(&fields, disc->data, disc->length_data) == 0;

    char parsed_name[BLE_MANAGER_NAME_MAX + 1] = "";
    if (parsed && fields.name != NULL && fields.name_len > 0) {
        size_t copy_len = fields.name_len;
        if (copy_len > BLE_MANAGER_NAME_MAX) {
            copy_len = BLE_MANAGER_NAME_MAX;
        }
        memcpy(parsed_name, fields.name, copy_len);
        parsed_name[copy_len] = '\0';
    }

    bool     has_tx_power = parsed && fields.tx_pwr_lvl_is_present;
    int8_t   tx_power     = has_tx_power ? fields.tx_pwr_lvl : 0;
    bool     has_mfg_id   = parsed && fields.mfg_data != NULL && fields.mfg_data_len >= 2;
    uint16_t mfg_id =
        has_mfg_id ? (uint16_t)(fields.mfg_data[0] | ((uint16_t)fields.mfg_data[1] << 8)) : 0;

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);

    ble_manager_device_t *target = NULL;
    for (size_t i = 0; i < s_device_count; i++) {
        if (strcmp(s_devices[i].address, addr_str) == 0 &&
            s_devices[i].addr_type == disc->addr.type) {
            target = &s_devices[i];
            break;
        }
    }

    if (!target && s_device_count < BLE_MANAGER_MAX_DEVICES) {
        target = &s_devices[s_device_count++];
        memset(target, 0, sizeof(*target));
        strlcpy(target->address, addr_str, sizeof(target->address));
        target->addr_type = disc->addr.type;
    }

    if (target) {
        target->rssi       = disc->rssi;
        target->event_type = disc->event_type;
        if (parsed_name[0] != '\0' && target->name[0] == '\0') {
            strlcpy(target->name, parsed_name, sizeof(target->name));
        }
        if (has_tx_power) {
            target->has_tx_power = true;
            target->tx_power     = tx_power;
        }
        if (has_mfg_id) {
            target->has_mfg_id = true;
            target->mfg_id     = mfg_id;
        }
    }

    xSemaphoreGive(s_state_mutex);
}

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg) {
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        record_discovered_device(&event->disc);
        break;

    case BLE_GAP_EVENT_DISC_COMPLETE:
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_scanning = false;
        xSemaphoreGive(s_state_mutex);
        xEventGroupSetBits(s_events, BLE_EVT_SCAN_DONE);
        ESP_LOGI(TAG, "Passive scan complete (reason=%d)", event->disc_complete.reason);
        break;

    case BLE_GAP_EVENT_CONNECT: {
        bool restart_adv = false;
        char name_copy[BLE_MANAGER_NAME_MAX + 1];

        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        if (event->connect.status == 0) {
            s_connected   = true;
            s_conn_handle = event->connect.conn_handle;
            s_advertising = false;
        } else {
            s_connected   = false;
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_advertising = false;
            restart_adv   = s_test_enabled;
            strlcpy(name_copy, s_peripheral_name, sizeof(name_copy));
        }
        xSemaphoreGive(s_state_mutex);

        if (event->connect.status == 0) {
            xEventGroupClearBits(s_events, BLE_EVT_DISCONNECTED);
            ESP_LOGI(TAG, "Peer connected (handle=%u)", (unsigned)event->connect.conn_handle);
        } else if (restart_adv) {
            if (start_advertising_for_name(name_copy) == 0) {
                xSemaphoreTake(s_state_mutex, portMAX_DELAY);
                s_advertising = true;
                xSemaphoreGive(s_state_mutex);
            }
        }
        break;
    }

    case BLE_GAP_EVENT_DISCONNECT: {
        bool restart_adv = false;
        char name_copy[BLE_MANAGER_NAME_MAX + 1];

        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_connected   = false;
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_advertising = false;
        restart_adv   = s_test_enabled;
        strlcpy(name_copy, s_peripheral_name, sizeof(name_copy));
        xSemaphoreGive(s_state_mutex);

        ESP_LOGI(TAG, "Peer disconnected (reason=%d)", event->disconnect.reason);
        xEventGroupSetBits(s_events, BLE_EVT_DISCONNECTED);

        if (restart_adv) {
            if (start_advertising_for_name(name_copy) == 0) {
                xSemaphoreTake(s_state_mutex, portMAX_DELAY);
                s_advertising = true;
                xSemaphoreGive(s_state_mutex);
            }
        }
        break;
    }

    case BLE_GAP_EVENT_ADV_COMPLETE:
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_advertising = false;
        xSemaphoreGive(s_state_mutex);
        break;

    default:
        break;
    }

    return 0;
}

static void ble_on_sync(void) {
    uint8_t addr_type = BLE_OWN_ADDR_PUBLIC;
    int     rc        = ble_hs_id_infer_auto(0, &addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }

    bool restart_adv = false;
    char name_copy[BLE_MANAGER_NAME_MAX + 1];

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_addr_type = addr_type;
    s_synced    = true;
    restart_adv = s_test_enabled && !s_connected && !s_advertising;
    strlcpy(name_copy, s_peripheral_name, sizeof(name_copy));
    xSemaphoreGive(s_state_mutex);

    xEventGroupSetBits(s_events, BLE_EVT_SYNCED);
    ESP_LOGI(TAG, "NimBLE host synchronized (addr_type=%u)", (unsigned)addr_type);

    if (restart_adv && start_advertising_for_name(name_copy) == 0) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_advertising = true;
        xSemaphoreGive(s_state_mutex);
    }
}

static void ble_on_reset(int reason) {
    ESP_LOGW(TAG, "NimBLE host reset (reason=%d)", reason);

    xEventGroupClearBits(s_events, BLE_EVT_SYNCED);

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_synced      = false;
    s_scanning    = false;
    s_advertising = false;
    s_connected   = false;
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    xSemaphoreGive(s_state_mutex);

    xEventGroupSetBits(s_events, BLE_EVT_SCAN_DONE | BLE_EVT_DISCONNECTED);
}

static void ble_host_task(void *param) {
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_manager_init(void) {
    esp_err_t err = ensure_sync_primitives();
    if (err != ESP_OK) {
        return err;
    }

    xSemaphoreTake(s_api_mutex, portMAX_DELAY);

    if (s_initialized) {
        xSemaphoreGive(s_api_mutex);
        return ESP_OK;
    }

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        xSemaphoreGive(s_api_mutex);
        return err;
    }

    err = nimble_port_init();
    if (err != ESP_OK) {
        xSemaphoreGive(s_api_mutex);
        return err;
    }

    ble_hs_cfg.sync_cb   = ble_on_sync;
    ble_hs_cfg.reset_cb  = ble_on_reset;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;

    ble_svc_gap_init();
    ble_svc_gatt_init();

    if (ble_gatts_count_cfg(s_gatt_svcs) != 0 || ble_gatts_add_svcs(s_gatt_svcs) != 0 ||
        ble_svc_gap_device_name_set(BLE_DEFAULT_PERIPH_NAME) != 0) {
        nimble_port_deinit();
        xSemaphoreGive(s_api_mutex);
        return ESP_FAIL;
    }

    ble_store_config_init();

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_service_registered = true;
    strlcpy(s_peripheral_name, BLE_DEFAULT_PERIPH_NAME, sizeof(s_peripheral_name));
    xSemaphoreGive(s_state_mutex);

    nimble_port_freertos_init(ble_host_task);

    EventBits_t bits = xEventGroupWaitBits(s_events, BLE_EVT_SYNCED, pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(BLE_SYNC_TIMEOUT_MS));
    if ((bits & BLE_EVT_SYNCED) == 0) {
        ESP_LOGE(TAG, "Timed out waiting for NimBLE host sync");
        xSemaphoreGive(s_api_mutex);
        return ESP_ERR_TIMEOUT;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_initialized = true;
    xSemaphoreGive(s_state_mutex);

    xSemaphoreGive(s_api_mutex);
    ESP_LOGI(TAG, "BLE manager initialized");
    return ESP_OK;
}

esp_err_t ble_manager_scan_start(uint8_t seconds) {
    esp_err_t err = ble_manager_init();
    if (err != ESP_OK) {
        return err;
    }

    xSemaphoreTake(s_api_mutex, portMAX_DELAY);

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    bool synced   = s_synced;
    bool scanning = s_scanning;
    xSemaphoreGive(s_state_mutex);

    if (!synced) {
        xSemaphoreGive(s_api_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    if (scanning || ble_gap_disc_active()) {
        xSemaphoreGive(s_api_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    memset(s_devices, 0, sizeof(s_devices));
    s_device_count    = 0;
    s_scanning        = true;
    uint8_t addr_type = s_addr_type;
    xSemaphoreGive(s_state_mutex);

    xEventGroupClearBits(s_events, BLE_EVT_SCAN_DONE);

    const struct ble_gap_disc_params disc_params = {
        .itvl              = BLE_GAP_SCAN_FAST_INTERVAL_MIN,
        .window            = BLE_GAP_SCAN_FAST_WINDOW,
        .filter_policy     = BLE_HCI_SCAN_FILT_NO_WL,
        .limited           = 0,
        .passive           = 1,
        .filter_duplicates = 0,
    };

    int32_t duration_ms = seconds == 0 ? BLE_HS_FOREVER : (int32_t)seconds * 1000;
    int     rc = ble_gap_disc(addr_type, duration_ms, &disc_params, ble_gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_disc failed: %d", rc);
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_scanning = false;
        xSemaphoreGive(s_state_mutex);
        xEventGroupSetBits(s_events, BLE_EVT_SCAN_DONE);
        xSemaphoreGive(s_api_mutex);
        return (rc == BLE_HS_EALREADY || rc == BLE_HS_EBUSY) ? ESP_ERR_INVALID_STATE : ESP_FAIL;
    }

    xSemaphoreGive(s_api_mutex);
    return ESP_OK;
}

void ble_manager_scan_stop(void) {
    if (ensure_sync_primitives() != ESP_OK) {
        return;
    }

    xSemaphoreTake(s_api_mutex, portMAX_DELAY);

    if (ble_gap_disc_active()) {
        int rc = ble_gap_disc_cancel();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            ESP_LOGW(TAG, "ble_gap_disc_cancel returned %d", rc);
        }
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_scanning = false;
    xSemaphoreGive(s_state_mutex);

    xEventGroupSetBits(s_events, BLE_EVT_SCAN_DONE);
    xSemaphoreGive(s_api_mutex);
}

esp_err_t ble_manager_scan_wait(uint32_t timeout_ms) {
    if (!s_events) {
        return ESP_ERR_INVALID_STATE;
    }

    EventBits_t bits = xEventGroupWaitBits(s_events, BLE_EVT_SCAN_DONE, pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(timeout_ms));
    return (bits & BLE_EVT_SCAN_DONE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

size_t ble_manager_scan_results(ble_manager_device_t *out, size_t capacity) {
    if (!s_state_mutex || !out || capacity == 0) {
        return 0;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    size_t count = s_device_count < capacity ? s_device_count : capacity;
    if (count > 0) {
        memcpy(out, s_devices, count * sizeof(*out));
    }
    xSemaphoreGive(s_state_mutex);

    return count;
}

esp_err_t ble_manager_test_start(const char *name) {
    esp_err_t err = ble_manager_init();
    if (err != ESP_OK) {
        return err;
    }

    xSemaphoreTake(s_api_mutex, portMAX_DELAY);

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    bool     synced      = s_synced;
    bool     connected   = s_connected;
    uint16_t conn_handle = s_conn_handle;
    xSemaphoreGive(s_state_mutex);

    if (!synced) {
        xSemaphoreGive(s_api_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    char target_name[BLE_MANAGER_NAME_MAX + 1];
    strlcpy(target_name, (name && name[0] != '\0') ? name : BLE_DEFAULT_PERIPH_NAME,
            sizeof(target_name));

    if (ble_gap_adv_active()) {
        ble_gap_adv_stop();
    }

    if (connected && conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_test_enabled = false;
        xSemaphoreGive(s_state_mutex);
        if (ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM) == 0) {
            xEventGroupWaitBits(s_events, BLE_EVT_DISCONNECTED, pdFALSE, pdTRUE,
                                pdMS_TO_TICKS(1000));
        }
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    strlcpy(s_peripheral_name, target_name, sizeof(s_peripheral_name));
    s_test_enabled = true;
    xSemaphoreGive(s_state_mutex);

    int rc = start_advertising_for_name(target_name);
    if (rc != 0) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_test_enabled = false;
        s_advertising  = false;
        xSemaphoreGive(s_state_mutex);
        xSemaphoreGive(s_api_mutex);
        return ESP_FAIL;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_advertising = true;
    xSemaphoreGive(s_state_mutex);

    xSemaphoreGive(s_api_mutex);
    ESP_LOGI(TAG, "Test peripheral advertising as '%s'", target_name);
    return ESP_OK;
}

void ble_manager_test_stop(void) {
    if (ensure_sync_primitives() != ESP_OK) {
        return;
    }

    xSemaphoreTake(s_api_mutex, portMAX_DELAY);

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_test_enabled       = false;
    bool     connected   = s_connected;
    uint16_t conn_handle = s_conn_handle;
    xSemaphoreGive(s_state_mutex);

    if (ble_gap_adv_active()) {
        int rc = ble_gap_adv_stop();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            ESP_LOGW(TAG, "ble_gap_adv_stop returned %d", rc);
        }
    }

    if (connected && conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        int rc = ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        if (rc == 0) {
            xEventGroupWaitBits(s_events, BLE_EVT_DISCONNECTED, pdFALSE, pdTRUE,
                                pdMS_TO_TICKS(1000));
        } else if (rc != BLE_HS_ENOTCONN) {
            ESP_LOGW(TAG, "ble_gap_terminate returned %d", rc);
        }
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_advertising = false;
    xSemaphoreGive(s_state_mutex);

    xSemaphoreGive(s_api_mutex);
    ESP_LOGI(TAG, "Test peripheral stopped");
}

void ble_manager_get_status(ble_manager_status_t *out) {
    if (!out) {
        return;
    }

    memset(out, 0, sizeof(*out));
    strlcpy(out->peripheral_name, BLE_DEFAULT_PERIPH_NAME, sizeof(out->peripheral_name));

    if (!s_state_mutex) {
        return;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    out->initialized        = s_initialized;
    out->scanning           = s_scanning;
    out->advertising        = s_advertising;
    out->connected          = s_connected;
    out->service_registered = s_service_registered;
    out->device_count       = s_device_count;
    strlcpy(out->peripheral_name, s_peripheral_name, sizeof(out->peripheral_name));
    xSemaphoreGive(s_state_mutex);
}
