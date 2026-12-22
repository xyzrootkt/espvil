#include "buttons.h"

#include "config.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

#define TAG "espvil-buttons"

#define BUTTON_COUNT 5
#define DEBOUNCE_MS 30

static const gpio_num_t button_pins[BUTTON_COUNT] = {
    ESPVIL_PIN_BTN_UP,   ESPVIL_PIN_BTN_DOWN,  ESPVIL_PIN_BTN_SELECT,
    ESPVIL_PIN_BTN_LEFT, ESPVIL_PIN_BTN_RIGHT,
};

typedef struct {
    int     stable_state;
    int     last_reading;
    int64_t last_change;
} button_state_t;

static button_state_t states[BUTTON_COUNT];

void buttons_init(void) {
    uint64_t pin_mask = 0;

    for (int i = 0; i < BUTTON_COUNT; i++) {
        pin_mask |= 1ULL << button_pins[i];
    }

    gpio_config_t config = {
        .pin_bit_mask = pin_mask,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&config));

    int64_t now = esp_timer_get_time();

    for (int i = 0; i < BUTTON_COUNT; i++) {
        int state = gpio_get_level(button_pins[i]);

        states[i] = (button_state_t){
            .stable_state = state,
            .last_reading = state,
            .last_change  = now,
        };
    }

    ESP_LOGI(TAG, "Initialized %d buttons", BUTTON_COUNT);
}

button_t buttons_poll(void) {
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < BUTTON_COUNT; i++) {
        int reading = gpio_get_level(button_pins[i]);

        if (reading != states[i].last_reading) {
            states[i].last_reading = reading;
            states[i].last_change  = now;
        }

        if (reading != states[i].stable_state &&
            now - states[i].last_change >= DEBOUNCE_MS * 1000) {
            states[i].stable_state = reading;

            if (reading == 0) {
                ESP_LOGI(TAG, "Button index %d, GPIO %d", i, button_pins[i]);
                return (button_t)(BTN_UP + i);
            }
        }
    }

    return BTN_NONE;
}
