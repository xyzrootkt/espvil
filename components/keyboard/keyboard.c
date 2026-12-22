#include "keyboard.h"

#include "esp_err.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/hid_host.h"
#include "usb/hid_usage_keyboard.h"
#include "usb/usb_host.h"

#include <string.h>

#define KEYBOARD_QUEUE_SIZE 32
#define USB_EVENT_QUEUE_SIZE 8

static const char *TAG = "espvil-keyboard";

typedef struct {
    hid_host_device_handle_t handle;
    hid_host_driver_event_t  event;
} usb_device_event_t;

static QueueHandle_t s_key_queue;
static QueueHandle_t s_device_queue;

static volatile bool s_connected;
static uint8_t       s_previous_keys[HID_KEYBOARD_KEY_MAX];

static bool key_exists(const uint8_t *keys, uint8_t key) {
    for (int i = 0; i < HID_KEYBOARD_KEY_MAX; i++) {
        if (keys[i] == key) {
            return true;
        }
    }

    return false;
}

static void keyboard_report_callback(const uint8_t *data, size_t length) {
    if (length < sizeof(hid_keyboard_input_report_boot_t)) {
        return;
    }

    hid_keyboard_input_report_boot_t report;
    memcpy(&report, data, sizeof(report));

    for (int i = 0; i < HID_KEYBOARD_KEY_MAX; i++) {
        uint8_t key = report.key[i];

        if (key <= HID_KEY_ERROR_UNDEFINED) {
            continue;
        }

        if (key_exists(s_previous_keys, key)) {
            continue;
        }

        keyboard_event_t event = {
            .keycode   = key,
            .modifiers = report.modifier.val,
        };

        xQueueSend(s_key_queue, &event, 0);
    }

    memcpy(s_previous_keys, report.key, sizeof(s_previous_keys));
}

static void hid_interface_callback(hid_host_device_handle_t         handle,
                                   const hid_host_interface_event_t event, void *arg) {
    (void)arg;

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
        hid_host_dev_params_t params;

        if (hid_host_device_get_params(handle, &params) != ESP_OK) {
            return;
        }

        if (params.sub_class != HID_SUBCLASS_BOOT_INTERFACE ||
            params.proto != HID_PROTOCOL_KEYBOARD) {
            return;
        }

        uint8_t raw_data[64] = {0};
        size_t  data_length  = 0;

        esp_err_t err = hid_host_device_get_raw_input_report_data(handle, raw_data,
                                                                  sizeof(raw_data), &data_length);

        if (err == ESP_OK) {
            keyboard_report_callback(raw_data, data_length);
        }

        break;
    }

    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "Keyboard disconnected");

        s_connected = false;
        memset(s_previous_keys, 0, sizeof(s_previous_keys));

        hid_host_device_close(handle);
        break;

    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "Keyboard transfer error");
        break;

    default:
        break;
    }
}

static void hid_device_callback(hid_host_device_handle_t      handle,
                                const hid_host_driver_event_t event, void *arg) {
    (void)arg;

    usb_device_event_t usb_event = {
        .handle = handle,
        .event  = event,
    };

    if (s_device_queue != NULL) {
        xQueueSend(s_device_queue, &usb_event, 0);
    }
}

static void usb_device_task(void *arg) {
    (void)arg;

    usb_device_event_t event;

    while (true) {
        if (xQueueReceive(s_device_queue, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        if (event.event != HID_HOST_DRIVER_EVENT_CONNECTED) {
            continue;
        }

        hid_host_dev_params_t params;

        esp_err_t err = hid_host_device_get_params(event.handle, &params);

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Cannot read HID parameters");
            continue;
        }

        if (params.sub_class != HID_SUBCLASS_BOOT_INTERFACE ||
            params.proto != HID_PROTOCOL_KEYBOARD) {
            ESP_LOGI(TAG, "Unsupported HID interface");
            continue;
        }

        const hid_host_device_config_t config = {
            .callback     = hid_interface_callback,
            .callback_arg = NULL,
        };

        err = hid_host_device_open(event.handle, &config);

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "HID open failed: %s", esp_err_to_name(err));
            continue;
        }

        err = hid_class_request_set_protocol(event.handle, HID_REPORT_PROTOCOL_BOOT);

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Cannot set boot protocol");
        }

        err = hid_class_request_set_idle(event.handle, 0, 0);

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Cannot set keyboard idle");
        }

        err = hid_host_device_start(event.handle);

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "HID start failed: %s", esp_err_to_name(err));
            hid_host_device_close(event.handle);
            continue;
        }

        memset(s_previous_keys, 0, sizeof(s_previous_keys));
        s_connected = true;

        ESP_LOGI(TAG, "USB keyboard connected");
    }
}

static void usb_library_task(void *arg) {
    (void)arg;

    while (true) {
        uint32_t event_flags = 0;

        esp_err_t err = usb_host_lib_handle_events(portMAX_DELAY, &event_flags);

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "USB event error: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

esp_err_t keyboard_init(void) {
    s_key_queue = xQueueCreate(KEYBOARD_QUEUE_SIZE, sizeof(keyboard_event_t));

    s_device_queue = xQueueCreate(USB_EVENT_QUEUE_SIZE, sizeof(usb_device_event_t));

    if (s_key_queue == NULL || s_device_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags     = ESP_INTR_FLAG_LOWMED,
    };

    esp_err_t err = usb_host_install(&host_config);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB Host install failed: %s", esp_err_to_name(err));
        return err;
    }

    if (xTaskCreate(usb_library_task, "usb_library", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    if (xTaskCreate(usb_device_task, "usb_device", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    const hid_host_driver_config_t hid_config = {
        .create_background_task = true,
        .task_priority          = 5,
        .stack_size             = 4096,
        .core_id                = 0,
        .callback               = hid_device_callback,
        .callback_arg           = NULL,
    };

    err = hid_host_install(&hid_config);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HID install failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "USB Host HID initialized");

    return ESP_OK;
}

bool keyboard_get_event(keyboard_event_t *event) {
    if (event == NULL || s_key_queue == NULL) {
        return false;
    }

    return xQueueReceive(s_key_queue, event, 0) == pdTRUE;
}

bool keyboard_is_connected(void) {
    return s_connected;
}
