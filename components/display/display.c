
#include "display.h"

#include "config.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_st7789.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TAG "espvil-display"

#define LCD_BUFFER_SIZE (LCD_HRES * LCD_BUFFER_LINES * sizeof(uint16_t))

#define LCD_SPI_HOST SPI2_HOST
#define LCD_SPI_CLOCK_HZ (10 * 1000 * 1000)

static esp_lcd_panel_handle_t    lcd_panel;
static esp_lcd_panel_io_handle_t lcd_io;

static lv_display_t *display;

static uint8_t *lcd_buffer_1;
static uint8_t *lcd_buffer_2;
static uint8_t *lcd_transfer_buffer;

static uint32_t espvil_tick_get(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool lcd_flush_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event,
                           void *user_ctx) {
    (void)io;
    (void)event;

    lv_display_flush_ready((lv_display_t *)user_ctx);

    return false;
}

static void lcd_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    uint32_t width  = area->x2 - area->x1 + 1;
    uint32_t height = area->y2 - area->y1 + 1;
    uint32_t pixels = width * height;

    if (pixels * sizeof(uint16_t) > LCD_BUFFER_SIZE) {
        ESP_LOGE(TAG, "Flush area exceeds transfer buffer");
        lv_display_flush_ready(disp);
        return;
    }

    for (uint32_t i = 0; i < pixels; i++) {
        lcd_transfer_buffer[i * 2]     = px_map[i * 2 + 1];
        lcd_transfer_buffer[i * 2 + 1] = px_map[i * 2];
    }

    esp_err_t err = esp_lcd_panel_draw_bitmap(lcd_panel, area->x1, area->y1, area->x2 + 1,
                                              area->y2 + 1, lcd_transfer_buffer);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Flush failed: %s", esp_err_to_name(err));
        lv_display_flush_ready(disp);
    }
}

static void lcd_init(void) {
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = 1ULL << ESPVIL_PIN_DISPLAY_BL,
        .mode         = GPIO_MODE_OUTPUT,
    };

    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));
    ESP_ERROR_CHECK(gpio_set_level(ESPVIL_PIN_DISPLAY_BL, 1));

    spi_bus_config_t bus_cfg = {
        .sclk_io_num     = ESPVIL_PIN_DISPLAY_SCLK,
        .mosi_io_num     = ESPVIL_PIN_DISPLAY_MOSI,
        .miso_io_num     = -1,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = LCD_BUFFER_SIZE,
    };

    ESP_ERROR_CHECK(spi_bus_initialize(LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num         = ESPVIL_PIN_DISPLAY_DC,
        .cs_gpio_num         = ESPVIL_PIN_DISPLAY_CS,
        .pclk_hz             = LCD_SPI_CLOCK_HZ,
        .lcd_cmd_bits        = 8,
        .lcd_param_bits      = 8,
        .spi_mode            = 0,
        .trans_queue_depth   = 1,
        .on_color_trans_done = lcd_flush_done,
        .user_ctx            = display,
    };

    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(LCD_SPI_HOST, &io_cfg, &lcd_io));

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = ESPVIL_PIN_DISPLAY_RST,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };

    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(lcd_io, &panel_cfg, &lcd_panel));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(lcd_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(lcd_panel));

    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(lcd_panel, LCD_FLIP_COLORS != 0));

    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(lcd_panel, 0, 0));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(lcd_panel, true));

    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(lcd_panel, ESPVIL_DISPLAY_SWAP_XY));

    ESP_ERROR_CHECK(
        esp_lcd_panel_mirror(lcd_panel, ESPVIL_DISPLAY_MIRROR_X, ESPVIL_DISPLAY_MIRROR_Y));

    ESP_LOGI(TAG, "ST7789 initialized: %dx%d, SPI=%d Hz", LCD_HRES, LCD_VRES, LCD_SPI_CLOCK_HZ);
}

void display_init(void) {
    lv_init();
    lv_tick_set_cb(espvil_tick_get);

    display = lv_display_create(LCD_HRES, LCD_VRES);
    ESP_ERROR_CHECK(display != NULL ? ESP_OK : ESP_ERR_NO_MEM);

    lcd_buffer_1 = heap_caps_malloc(LCD_BUFFER_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    lcd_buffer_2 = heap_caps_malloc(LCD_BUFFER_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    lcd_transfer_buffer = heap_caps_malloc(LCD_BUFFER_SIZE, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    ESP_ERROR_CHECK(lcd_buffer_1 != NULL && lcd_buffer_2 != NULL && lcd_transfer_buffer != NULL
                        ? ESP_OK
                        : ESP_ERR_NO_MEM);

    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);

    lv_display_set_buffers(display, lcd_buffer_1, lcd_buffer_2, LCD_BUFFER_SIZE,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);

    lv_display_set_flush_cb(display, lcd_flush);

    lcd_init();
}

uint32_t display_handle(void) {
    return lv_timer_handler();
}

lv_display_t *display_get_handle(void) {
    return display;
}
