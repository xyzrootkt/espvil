#include "buzzer.h"

#include "config.h"
#include "driver/ledc.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUZZER_TIMER LEDC_TIMER_0
#define BUZZER_MODE LEDC_LOW_SPEED_MODE
#define BUZZER_CHANNEL LEDC_CHANNEL_0

void buzzer_init(void) {
    ledc_timer_config_t timer = {
        .speed_mode      = BUZZER_MODE,
        .timer_num       = BUZZER_TIMER,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz         = 2000,
        .clk_cfg         = LEDC_AUTO_CLK,
    };

    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t channel = {
        .gpio_num   = ESPVIL_PIN_BUZZER,
        .speed_mode = BUZZER_MODE,
        .channel    = BUZZER_CHANNEL,
        .timer_sel  = BUZZER_TIMER,
        .duty       = 0,
        .hpoint     = 0,
    };

    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

void buzzer_beep(uint32_t freq, uint32_t duration) {
    ledc_set_freq(BUZZER_MODE, BUZZER_TIMER, freq);
    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, 512);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);

    vTaskDelay(pdMS_TO_TICKS(duration));

    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, 0);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);
}

void buzzer_ok(void) {
    buzzer_beep(2000, 50);
}

void buzzer_error(void) {
    buzzer_beep(300, 180);
}
