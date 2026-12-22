#include "buttons.h"
#include "buzzer.h"
#include "config.h"
#include "display.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lua_app.h"
#include "ui.h"
#include "usb_drive.h"

#if CONFIG_ESPVIL_USB_HOST
#include "keyboard.h"
#endif

static const char *TAG = "espvil-input";

void app_main(void) {
    buzzer_init();
    buttons_init();
    display_init();

    ESP_ERROR_CHECK(esp_netif_init());

#if CONFIG_ESPVIL_USB_HOST
    esp_err_t keyboard_err = keyboard_init();
    if (keyboard_err != ESP_OK) {
        ESP_LOGW(TAG, "USB keyboard init warning: %s", esp_err_to_name(keyboard_err));
    }
#endif

    esp_err_t usb_err = usb_drive_init();
    if (usb_err != ESP_OK) {
        ESP_LOGW(TAG, "USB drive init warning: %s", esp_err_to_name(usb_err));
    }

    lua_app_init();
    ui_init();

    buzzer_ok();

    while (1) {
        button_t button = buttons_poll();

        if (button != BTN_NONE) {
            ESP_LOGI(TAG, "Button pressed: %d", button);
            ui_handle_button(button);
            buzzer_beep(1000, 50);
        }

#if CONFIG_ESPVIL_USB_HOST
        keyboard_event_t key_event;

        while (keyboard_get_event(&key_event)) {
            ESP_LOGI(TAG, "Keyboard key: 0x%02X", key_event.keycode);
            ui_handle_key(key_event.keycode);
            buzzer_beep(1200, 25);
        }
#endif

        ui_tick();

        uint32_t wait_ms = display_handle();

        if (wait_ms > 10) {
            wait_ms = 10;
        }

        if (wait_ms < 1) {
            wait_ms = 1;
        }

        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
}
