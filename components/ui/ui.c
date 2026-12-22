#include "ui.h"

#include "ble_manager.h"
#include "config.h"
#include "esp_log.h"

#if CONFIG_ESPVIL_USB_HOST
#include "keyboard.h"
#endif

#include "lua_app.h"
#include "lvgl.h"
#include "transfer.h"
#include "usb_drive.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    ENTRY_LUA_SCRIPT,
    ENTRY_USB_MODE,
    ENTRY_RELOAD_SCRIPTS,
    ENTRY_UPLOAD,
    ENTRY_BLE,
} entry_kind_t;

typedef struct {
    entry_kind_t       kind;
    usb_script_entry_t script;
    lua_script_meta_t  meta;
} ui_entry_t;

typedef enum {
    VIEW_HOME,
    VIEW_APP,
    VIEW_UPLOAD_WIFI,
    VIEW_BLE_MENU,
    VIEW_BLE_SCAN,
    VIEW_BLE_PERIPH,
} ui_view_t;

typedef enum {
    BLE_OPT_SCAN = 0,
    BLE_OPT_TEST_START,
    BLE_OPT_TEST_STOP,
    BLE_OPT_BACK,
    BLE_OPT_COUNT,
} ble_menu_opt_t;

static ui_entry_t s_entries[ESPVIL_UI_MAX_DYNAMIC_ITEMS];
static size_t     s_entry_count;
static size_t     selected_item;

static lv_obj_t *screen;
static lv_obj_t *menu_container;
static lv_obj_t *menu_items_ui[ESPVIL_UI_MAX_DYNAMIC_ITEMS];

static lv_obj_t *status_panel;
static lv_obj_t *status_title_label;
static lv_obj_t *status_body_label;

static lv_obj_t *s_upload_status;

static lv_obj_t *s_ble_menu_ui[BLE_OPT_COUNT];
static lv_obj_t *s_ble_menu_status_label;

static lv_obj_t *s_ble_scan_status_label;
static lv_obj_t *s_ble_scan_count_label;
static lv_obj_t *s_ble_scan_panel;
static lv_obj_t *s_ble_scan_footer_right;

static lv_obj_t *s_ble_periph_adv_label;
static lv_obj_t *s_ble_periph_name_label;
static lv_obj_t *s_ble_periph_conn_label;
static lv_obj_t *s_ble_periph_svc_label;
static lv_obj_t *s_ble_periph_footer_right;

static ui_view_t            s_view = VIEW_HOME;
static bool                 s_upload_running;
static uint32_t             s_status_seq;
static ble_menu_opt_t       s_ble_menu_idx = BLE_OPT_SCAN;
static ble_manager_status_t s_last_ble_status;

static lv_obj_t *create_label(lv_obj_t *parent, const char *text, int x, int y, int width,
                              int height, uint32_t color) {
    lv_obj_t *label = lv_label_create(parent);

    lv_label_set_text(label, text ? text : "");
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, width, height);

    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_font(label, ESPVIL_UI_LABEL_DEFAULT_FONT, LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(label, 0, LV_PART_MAIN);

    return label;
}

static void style_panel(lv_obj_t *obj, uint32_t color) {
    if (!obj) {
        return;
    }

    lv_obj_set_style_bg_color(obj, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(obj, ESPVIL_UI_PANEL_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, ESPVIL_UI_PANEL_PADDING, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
}

static lv_obj_t *create_panel(lv_obj_t *parent, int x, int y, int width, int height,
                              uint32_t color) {
    lv_obj_t *panel = lv_obj_create(parent);

    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, width, height);
    style_panel(panel, color);

    return panel;
}

static void style_screen(void) {
    lv_obj_set_style_bg_color(screen, lv_color_hex(ESPVIL_UI_COLOR_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);
    lv_obj_set_scrollbar_mode(screen, LV_SCROLLBAR_MODE_OFF);
}

static void clear_screen_references(void) {
    menu_container = NULL;

    status_panel       = NULL;
    status_title_label = NULL;
    status_body_label  = NULL;

    s_upload_status = NULL;

    s_ble_menu_status_label = NULL;

    s_ble_scan_status_label = NULL;
    s_ble_scan_count_label  = NULL;
    s_ble_scan_panel        = NULL;
    s_ble_scan_footer_right = NULL;

    s_ble_periph_adv_label    = NULL;
    s_ble_periph_name_label   = NULL;
    s_ble_periph_conn_label   = NULL;
    s_ble_periph_svc_label    = NULL;
    s_ble_periph_footer_right = NULL;

    memset(menu_items_ui, 0, sizeof(menu_items_ui));
    memset(s_ble_menu_ui, 0, sizeof(s_ble_menu_ui));
}

static void set_footer(const char *left, const char *right) {
    create_label(screen, left, 10, ESPVIL_UI_FOOTER_Y, 195, 18, ESPVIL_UI_COLOR_MUTED);
    create_label(screen, right, 215, ESPVIL_UI_FOOTER_Y, 95, 18, ESPVIL_UI_COLOR_ACCENT);
}

static void render_header(const char *section) {
    lv_obj_t *header =
        create_panel(screen, ESPVIL_UI_HEADER_X, ESPVIL_UI_HEADER_Y, ESPVIL_UI_HEADER_WIDTH,
                     ESPVIL_UI_HEADER_HEIGHT, ESPVIL_UI_COLOR_SURFACE);

    create_label(header, "ESPVIL", 10, 5, 100, 22, ESPVIL_UI_COLOR_ACCENT);
    create_label(header, section, 190, 7, 104, 18, ESPVIL_UI_COLOR_MUTED);
}

static void begin_subscreen(const char *section) {
    clear_screen_references();
    lv_obj_clean(screen);
    style_screen();
    render_header(section);
}

static void rebuild_entries(void) {
    s_entry_count = 0;

    usb_script_entry_t scripts[USB_DRIVE_MAX_SCRIPTS];
    size_t             script_count = 0;

    esp_err_t err = usb_drive_list_lua_scripts(scripts, USB_DRIVE_MAX_SCRIPTS, &script_count);

    if (err == ESP_OK) {
        if (script_count > USB_DRIVE_MAX_SCRIPTS) {
            script_count = USB_DRIVE_MAX_SCRIPTS;
        }

        for (size_t i = 0; i < script_count && s_entry_count < ESPVIL_UI_MAX_DYNAMIC_ITEMS - 4;
             i++) {
            ui_entry_t *entry = &s_entries[s_entry_count++];

            memset(entry, 0, sizeof(*entry));

            entry->kind   = ENTRY_LUA_SCRIPT;
            entry->script = scripts[i];

            lua_app_read_meta(scripts[i].path, &entry->meta);

            if (entry->meta.title[0] == '\0') {
                strlcpy(entry->meta.title, scripts[i].name, sizeof(entry->meta.title));
            }

            if (entry->meta.description[0] == '\0') {
                strlcpy(entry->meta.description, "Lua application",
                        sizeof(entry->meta.description));
            }
        }
    }

#if CONFIG_ESPVIL_USB_HOST
    ui_entry_t *usb_entry = &s_entries[s_entry_count++];
    memset(usb_entry, 0, sizeof(*usb_entry));
    usb_entry->kind = ENTRY_USB_MODE;
    strlcpy(usb_entry->meta.title, "USB Keyboard", sizeof(usb_entry->meta.title));
    strlcpy(usb_entry->meta.description, "USB OTG HID input", sizeof(usb_entry->meta.description));
#endif

    ui_entry_t *reload_entry = &s_entries[s_entry_count++];
    memset(reload_entry, 0, sizeof(*reload_entry));
    reload_entry->kind = ENTRY_RELOAD_SCRIPTS;
    strlcpy(reload_entry->meta.title, "Rescan /usb", sizeof(reload_entry->meta.title));
    strlcpy(reload_entry->meta.description, "Reload Lua applications",
            sizeof(reload_entry->meta.description));

    ui_entry_t *upload_entry = &s_entries[s_entry_count++];
    memset(upload_entry, 0, sizeof(*upload_entry));
    upload_entry->kind = ENTRY_UPLOAD;
    strlcpy(upload_entry->meta.title, "Upload files", sizeof(upload_entry->meta.title));
    strlcpy(upload_entry->meta.description, "Wi-Fi file transfer",
            sizeof(upload_entry->meta.description));

    ui_entry_t *ble_entry = &s_entries[s_entry_count++];
    memset(ble_entry, 0, sizeof(*ble_entry));
    ble_entry->kind = ENTRY_BLE;
    strlcpy(ble_entry->meta.title, "BLE", sizeof(ble_entry->meta.title));
    strlcpy(ble_entry->meta.description, "BLE scanner & test peripheral",
            sizeof(ble_entry->meta.description));

    if (selected_item >= s_entry_count) {
        selected_item = 0;
    }
}

static void update_selection(void) {
    for (size_t i = 0; i < s_entry_count; i++) {
        lv_obj_t *item = menu_items_ui[i];
        if (!item) {
            continue;
        }

        bool selected = i == selected_item;

        style_panel(item, selected ? ESPVIL_UI_COLOR_SELECTED : ESPVIL_UI_COLOR_SURFACE);

        lv_obj_set_style_transform_scale(
            item, selected ? ESPVIL_UI_SCALE_SELECTED : ESPVIL_UI_SCALE_NORMAL, LV_PART_MAIN);
        lv_obj_set_style_transform_pivot_x(item, ESPVIL_UI_ITEM_WIDTH / 2, LV_PART_MAIN);
        lv_obj_set_style_transform_pivot_y(item, ESPVIL_UI_ITEM_HEIGHT / 2, LV_PART_MAIN);

        lv_obj_t *label = lv_obj_get_child(item, 0);
        if (label) {
            lv_obj_set_style_text_color(
                label, lv_color_hex(selected ? ESPVIL_UI_COLOR_BG : ESPVIL_UI_COLOR_TEXT),
                LV_PART_MAIN);
        }
    }

    if (selected_item < s_entry_count && menu_items_ui[selected_item] && menu_container) {
        lv_obj_scroll_to_view(menu_items_ui[selected_item], LV_ANIM_ON);
    }
}

static void render_home(void) {
    s_view           = VIEW_HOME;
    s_upload_running = false;

    rebuild_entries();
    clear_screen_references();

    lv_obj_clean(screen);
    style_screen();

    render_header("MAIN MENU");

    create_label(screen, "APPLICATIONS", 10, 45, 180, 16, ESPVIL_UI_COLOR_MUTED);

    menu_container = lv_obj_create(screen);
    lv_obj_set_pos(menu_container, ESPVIL_UI_MENU_X, ESPVIL_UI_MENU_Y);
    lv_obj_set_size(menu_container, ESPVIL_UI_MENU_WIDTH, ESPVIL_UI_MENU_HEIGHT);
    lv_obj_set_style_bg_opa(menu_container, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(menu_container, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(menu_container, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(menu_container, 0, LV_PART_MAIN);
    lv_obj_set_scroll_dir(menu_container, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(menu_container, LV_SCROLLBAR_MODE_AUTO);

    for (size_t i = 0; i < s_entry_count; i++) {
        int col = (int)(i % 2);
        int row = (int)(i / 2);

        int x = col * (ESPVIL_UI_ITEM_WIDTH + ESPVIL_UI_ITEM_GAP_X);
        int y = row * (ESPVIL_UI_ITEM_HEIGHT + ESPVIL_UI_ITEM_GAP_Y);

        lv_obj_t *item = create_panel(menu_container, x, y, ESPVIL_UI_ITEM_WIDTH,
                                      ESPVIL_UI_ITEM_HEIGHT, ESPVIL_UI_COLOR_SURFACE);
        lv_obj_set_style_radius(item, ESPVIL_UI_ITEM_RADIUS, LV_PART_MAIN);

        create_label(item, s_entries[i].meta.title, 10, 9, ESPVIL_UI_ITEM_WIDTH - 20, 20,
                     ESPVIL_UI_COLOR_TEXT);

        menu_items_ui[i] = item;
    }

    update_selection();
    set_footer("UP/DOWN: Row  LEFT/RIGHT: Column", "SELECT: Open");
}

static void stop_wifi_upload(void) {
    if (!s_upload_running) {
        return;
    }

    transfer_wifi_stop();
    s_upload_running = false;
}

static void render_wifi_upload(void) {
    begin_subscreen("WI-FI");

    create_label(screen, "WIFI FILE TRANSFER", 12, 50, 296, 18, ESPVIL_UI_COLOR_MUTED);

    lv_obj_t *info_panel = create_panel(screen, 8, 73, 304, 82, ESPVIL_UI_COLOR_SURFACE);
    lv_obj_t *info       = create_label(info_panel, "Starting Wi-Fi transfer...", 12, 12, 280, 56,
                                        ESPVIL_UI_COLOR_TEXT);

    lv_obj_t *status_panel_ui = create_panel(screen, 8, 162, 304, 34, ESPVIL_UI_COLOR_SURFACE_ALT);
    s_upload_status = create_label(status_panel_ui, "Waiting for connection", 10, 9, 284, 18,
                                   ESPVIL_UI_COLOR_ACCENT);

    set_footer("LEFT/SELECT: Stop", "ACTIVE");

    s_view = VIEW_UPLOAD_WIFI;
    lv_refr_now(NULL);

    char      text[160] = "";
    esp_err_t err       = transfer_wifi_start(text, sizeof(text));
    s_upload_running    = (err == ESP_OK);

    if (s_upload_running) {
        lv_label_set_text(info, text[0] ? text : "Wi-Fi transfer started");
        lv_label_set_text(s_upload_status, "Waiting for incoming files");
    } else {
        lv_label_set_text(info, "Unable to start Wi-Fi transfer");
        lv_label_set_text(s_upload_status, esp_err_to_name(err));
        lv_obj_set_style_text_color(s_upload_status, lv_color_hex(ESPVIL_UI_COLOR_ERROR),
                                    LV_PART_MAIN);
    }

    s_status_seq = 0;
}

static void update_ble_menu_status(void) {
    if (!s_ble_menu_status_label) {
        return;
    }

    ble_manager_status_t st;
    ble_manager_get_status(&st);

    char line[72];
    if (st.connected) {
        snprintf(line, sizeof(line), "PERIPHERAL: CONNECTED (%s)", st.peripheral_name);
        lv_obj_set_style_text_color(s_ble_menu_status_label, lv_color_hex(ESPVIL_UI_COLOR_SUCCESS),
                                    LV_PART_MAIN);
    } else if (st.advertising) {
        snprintf(line, sizeof(line), "PERIPHERAL: ADVERTISING (%s)", st.peripheral_name);
        lv_obj_set_style_text_color(s_ble_menu_status_label, lv_color_hex(ESPVIL_UI_COLOR_ACCENT),
                                    LV_PART_MAIN);
    } else {
        snprintf(line, sizeof(line), "PERIPHERAL: STOPPED");
        lv_obj_set_style_text_color(s_ble_menu_status_label, lv_color_hex(ESPVIL_UI_COLOR_MUTED),
                                    LV_PART_MAIN);
    }

    lv_label_set_text(s_ble_menu_status_label, line);
    s_last_ble_status = st;
}

static void update_ble_menu_selection(void) {
    for (size_t i = 0; i < BLE_OPT_COUNT; i++) {
        if (!s_ble_menu_ui[i]) {
            continue;
        }

        bool selected = i == (size_t)s_ble_menu_idx;
        style_panel(s_ble_menu_ui[i],
                    selected ? ESPVIL_UI_COLOR_SELECTED : ESPVIL_UI_COLOR_SURFACE);

        lv_obj_t *title = lv_obj_get_child(s_ble_menu_ui[i], 0);
        if (title) {
            lv_obj_set_style_text_color(
                title, lv_color_hex(selected ? ESPVIL_UI_COLOR_BG : ESPVIL_UI_COLOR_TEXT),
                LV_PART_MAIN);
        }

        lv_obj_t *desc = lv_obj_get_child(s_ble_menu_ui[i], 1);
        if (desc) {
            lv_obj_set_style_text_color(
                desc, lv_color_hex(selected ? ESPVIL_UI_COLOR_BG : ESPVIL_UI_COLOR_MUTED),
                LV_PART_MAIN);
        }
    }
}

static void render_ble_menu(void) {
    static const char *const names[BLE_OPT_COUNT] = {
        "Scan",
        "Test Peripheral",
        "Stop Peripheral",
        "Back",
    };

    static const char *const descriptions[BLE_OPT_COUNT] = {
        "Passive scan for nearby BLE devices",
        "Start ESPVil test GATT peripheral",
        "Stop advertising test peripheral",
        "Return to main menu",
    };

    begin_subscreen("BLE");

    s_ble_menu_status_label = create_label(screen, "", 10, 44, 300, 16, ESPVIL_UI_COLOR_MUTED);

    for (size_t i = 0; i < BLE_OPT_COUNT; i++) {
        int y = 63 + (int)i * 37;

        s_ble_menu_ui[i] = create_panel(screen, 8, y, 304, 33, ESPVIL_UI_COLOR_SURFACE);
        create_label(s_ble_menu_ui[i], names[i], 10, 2, 284, 15, ESPVIL_UI_COLOR_TEXT);
        create_label(s_ble_menu_ui[i], descriptions[i], 10, 17, 284, 14, ESPVIL_UI_COLOR_MUTED);
    }

    update_ble_menu_status();
    update_ble_menu_selection();
    set_footer("UP/DOWN: Choose  LEFT: Back", "SELECT: Open");

    s_view = VIEW_BLE_MENU;
}

static void refresh_ble_scan_view(void) {
    if (!s_ble_scan_panel || !s_ble_scan_status_label || !s_ble_scan_count_label) {
        return;
    }

    ble_manager_status_t st;
    ble_manager_get_status(&st);

    lv_label_set_text(s_ble_scan_status_label,
                      st.scanning ? "Status: Scanning..." : "Status: Idle");
    lv_obj_set_style_text_color(
        s_ble_scan_status_label,
        lv_color_hex(st.scanning ? ESPVIL_UI_COLOR_ACCENT : ESPVIL_UI_COLOR_SUCCESS), LV_PART_MAIN);

    char count_buf[24];
    snprintf(count_buf, sizeof(count_buf), "Devices: %u", (unsigned)st.device_count);
    lv_label_set_text(s_ble_scan_count_label, count_buf);

    if (s_ble_scan_footer_right) {
        lv_label_set_text(s_ble_scan_footer_right, st.scanning ? "SELECT: Stop" : "SELECT: Scan");
    }

    lv_obj_clean(s_ble_scan_panel);

    ble_manager_device_t devices[BLE_MANAGER_MAX_DEVICES];
    size_t               count = ble_manager_scan_results(devices, BLE_MANAGER_MAX_DEVICES);

    if (count == 0) {
        const char *msg = st.scanning ? "Scanning for nearby BLE devices..."
                                      : "No BLE devices discovered.\nPress SELECT to scan again.";
        create_label(s_ble_scan_panel, msg, 6, 8, 276, 40, ESPVIL_UI_COLOR_MUTED);
    } else {
        for (size_t i = 0; i < count; i++) {
            int       y = (int)i * 36;
            lv_obj_t *row =
                create_panel(s_ble_scan_panel, 0, y, 286, 33, ESPVIL_UI_COLOR_SURFACE_ALT);
            lv_obj_set_style_radius(row, 5, LV_PART_MAIN);

            const char *dev_name = devices[i].name[0] ? devices[i].name : "Unknown";
            create_label(row, dev_name, 6, 2, 200, 15, ESPVIL_UI_COLOR_TEXT);

            char rssi_buf[16];
            snprintf(rssi_buf, sizeof(rssi_buf), "%d dBm", (int)devices[i].rssi);
            lv_obj_t *rssi_lbl =
                create_label(row, rssi_buf, 210, 2, 70, 15, ESPVIL_UI_COLOR_ACCENT);
            lv_obj_set_style_text_align(rssi_lbl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

            create_label(row, devices[i].address, 6, 17, 274, 14, ESPVIL_UI_COLOR_MUTED);
        }
    }

    s_last_ble_status = st;
}

static void render_ble_scan(void) {
    begin_subscreen("BLE SCAN");

    s_ble_scan_status_label =
        create_label(screen, "Status: Starting...", 10, 44, 180, 18, ESPVIL_UI_COLOR_ACCENT);
    s_ble_scan_count_label =
        create_label(screen, "Devices: 0", 200, 44, 110, 18, ESPVIL_UI_COLOR_MUTED);
    lv_obj_set_style_text_align(s_ble_scan_count_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    s_ble_scan_panel = create_panel(screen, 8, 65, 304, 142, ESPVIL_UI_COLOR_SURFACE);
    lv_obj_add_flag(s_ble_scan_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_ble_scan_panel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_ble_scan_panel, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_pad_all(s_ble_scan_panel, 6, LV_PART_MAIN);

    create_label(screen, "UP/DOWN: Scroll  LEFT: Back", 10, ESPVIL_UI_FOOTER_Y, 195, 18,
                 ESPVIL_UI_COLOR_MUTED);
    s_ble_scan_footer_right = create_label(screen, "SELECT: Stop", 215, ESPVIL_UI_FOOTER_Y, 95, 18,
                                           ESPVIL_UI_COLOR_ACCENT);

    s_view = VIEW_BLE_SCAN;

    esp_err_t err = ble_manager_scan_start(10);
    refresh_ble_scan_view();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        lv_label_set_text(s_ble_scan_status_label, esp_err_to_name(err));
        lv_obj_set_style_text_color(s_ble_scan_status_label, lv_color_hex(ESPVIL_UI_COLOR_ERROR),
                                    LV_PART_MAIN);
    }
}

static void refresh_ble_periph_view(void) {
    if (!s_ble_periph_adv_label || !s_ble_periph_name_label || !s_ble_periph_conn_label ||
        !s_ble_periph_svc_label) {
        return;
    }

    ble_manager_status_t st;
    ble_manager_get_status(&st);

    char buf[64];

    snprintf(buf, sizeof(buf), "Advertising: %s", st.advertising ? "Active" : "Stopped");
    lv_label_set_text(s_ble_periph_adv_label, buf);
    lv_obj_set_style_text_color(
        s_ble_periph_adv_label,
        lv_color_hex(st.advertising ? ESPVIL_UI_COLOR_SUCCESS : ESPVIL_UI_COLOR_MUTED),
        LV_PART_MAIN);

    snprintf(buf, sizeof(buf), "Name: %s", st.peripheral_name);
    lv_label_set_text(s_ble_periph_name_label, buf);

    snprintf(buf, sizeof(buf), "Connection: %s", st.connected ? "Connected" : "Disconnected");
    lv_label_set_text(s_ble_periph_conn_label, buf);
    lv_obj_set_style_text_color(
        s_ble_periph_conn_label,
        lv_color_hex(st.connected ? ESPVIL_UI_COLOR_SUCCESS : ESPVIL_UI_COLOR_MUTED), LV_PART_MAIN);

    snprintf(buf, sizeof(buf), "Service: %s",
             st.service_registered ? "ESPVIL Test GATT Ready" : "Not registered");
    lv_label_set_text(s_ble_periph_svc_label, buf);
    lv_obj_set_style_text_color(
        s_ble_periph_svc_label,
        lv_color_hex(st.service_registered ? ESPVIL_UI_COLOR_SUCCESS : ESPVIL_UI_COLOR_ERROR),
        LV_PART_MAIN);

    if (s_ble_periph_footer_right) {
        bool active = st.advertising || st.connected;
        lv_label_set_text(s_ble_periph_footer_right, active ? "SELECT: Stop" : "SELECT: Start");
    }

    s_last_ble_status = st;
}

static void render_ble_periph(void) {
    begin_subscreen("BLE PERIPH");

    create_label(screen, "TEST PERIPHERAL", 12, 46, 296, 16, ESPVIL_UI_COLOR_MUTED);

    lv_obj_t *panel = create_panel(screen, 8, 66, 304, 140, ESPVIL_UI_COLOR_SURFACE);
    lv_obj_set_style_pad_all(panel, 10, LV_PART_MAIN);

    s_ble_periph_adv_label  = create_label(panel, "", 0, 2, 284, 20, ESPVIL_UI_COLOR_TEXT);
    s_ble_periph_name_label = create_label(panel, "", 0, 28, 284, 20, ESPVIL_UI_COLOR_TEXT);
    s_ble_periph_conn_label = create_label(panel, "", 0, 54, 284, 20, ESPVIL_UI_COLOR_MUTED);
    s_ble_periph_svc_label  = create_label(panel, "", 0, 80, 284, 20, ESPVIL_UI_COLOR_SUCCESS);
    create_label(panel, "Char: e5b11002-... (Read/Write)", 0, 106, 284, 16, ESPVIL_UI_COLOR_MUTED);

    create_label(screen, "LEFT: Back", 10, ESPVIL_UI_FOOTER_Y, 195, 18, ESPVIL_UI_COLOR_MUTED);
    s_ble_periph_footer_right = create_label(screen, "SELECT: Stop", 215, ESPVIL_UI_FOOTER_Y, 95,
                                             18, ESPVIL_UI_COLOR_ACCENT);

    s_view = VIEW_BLE_PERIPH;
    refresh_ble_periph_view();
}

static void handle_ble_menu_button(button_t button) {
    switch (button) {
    case BTN_UP:
        s_ble_menu_idx =
            (s_ble_menu_idx > 0) ? (ble_menu_opt_t)(s_ble_menu_idx - 1) : (BLE_OPT_COUNT - 1);
        update_ble_menu_selection();
        break;

    case BTN_DOWN:
        s_ble_menu_idx = (ble_menu_opt_t)((s_ble_menu_idx + 1) % BLE_OPT_COUNT);
        update_ble_menu_selection();
        break;

    case BTN_LEFT:
        render_home();
        break;

    case BTN_RIGHT:
    case BTN_SELECT:
        switch (s_ble_menu_idx) {
        case BLE_OPT_SCAN:
            render_ble_scan();
            break;

        case BLE_OPT_TEST_START:
            if (!s_last_ble_status.advertising && !s_last_ble_status.connected) {
                ble_manager_test_start(NULL);
            }
            render_ble_periph();
            break;

        case BLE_OPT_TEST_STOP:
            ble_manager_test_stop();
            update_ble_menu_status();
            break;

        case BLE_OPT_BACK:
        default:
            render_home();
            break;
        }
        break;

    default:
        break;
    }
}

static void handle_ble_scan_button(button_t button) {
    switch (button) {
    case BTN_UP:
        if (s_ble_scan_panel) {
            lv_obj_scroll_by(s_ble_scan_panel, 0, ESPVIL_UI_SCROLL_STEP, LV_ANIM_ON);
        }
        break;

    case BTN_DOWN:
        if (s_ble_scan_panel) {
            lv_obj_scroll_by(s_ble_scan_panel, 0, -ESPVIL_UI_SCROLL_STEP, LV_ANIM_ON);
        }
        break;

    case BTN_LEFT:
        ble_manager_scan_stop();
        render_ble_menu();
        break;

    case BTN_RIGHT:
    case BTN_SELECT: {
        ble_manager_status_t st;
        ble_manager_get_status(&st);
        if (st.scanning) {
            ble_manager_scan_stop();
        } else {
            ble_manager_scan_start(10);
        }
        refresh_ble_scan_view();
        break;
    }

    default:
        break;
    }
}

static void handle_ble_periph_button(button_t button) {
    switch (button) {
    case BTN_LEFT:
        render_ble_menu();
        break;

    case BTN_RIGHT:
    case BTN_SELECT: {
        ble_manager_status_t st;
        ble_manager_get_status(&st);
        if (st.advertising || st.connected) {
            ble_manager_test_stop();
        } else {
            ble_manager_test_start(NULL);
        }
        refresh_ble_periph_view();
        break;
    }

    default:
        break;
    }
}

void ui_tick(void) {
    if (s_view == VIEW_UPLOAD_WIFI) {
        if (!s_upload_running || !s_upload_status) {
            return;
        }

        char     text[96];
        uint32_t seq = transfer_status_get(text, sizeof(text));
        if (seq != s_status_seq) {
            s_status_seq = seq;
            lv_label_set_text(s_upload_status, text);
        }
        return;
    }

    if (s_view == VIEW_BLE_SCAN) {
        ble_manager_status_t st;
        ble_manager_get_status(&st);
        if (st.scanning != s_last_ble_status.scanning ||
            st.device_count != s_last_ble_status.device_count) {
            refresh_ble_scan_view();
        }
        return;
    }

    if (s_view == VIEW_BLE_PERIPH) {
        ble_manager_status_t st;
        ble_manager_get_status(&st);
        if (st.advertising != s_last_ble_status.advertising ||
            st.connected != s_last_ble_status.connected ||
            st.service_registered != s_last_ble_status.service_registered ||
            strcmp(st.peripheral_name, s_last_ble_status.peripheral_name) != 0) {
            refresh_ble_periph_view();
        }
        return;
    }

    if (s_view == VIEW_BLE_MENU) {
        ble_manager_status_t st;
        ble_manager_get_status(&st);
        if (st.advertising != s_last_ble_status.advertising ||
            st.connected != s_last_ble_status.connected ||
            strcmp(st.peripheral_name, s_last_ble_status.peripheral_name) != 0) {
            update_ble_menu_status();
        }
    }
}

static void run_selected_entry(void) {
    if (selected_item >= s_entry_count || !status_title_label || !status_body_label) {
        return;
    }

    ui_entry_t *entry = &s_entries[selected_item];

    if (entry->kind == ENTRY_USB_MODE) {
#if CONFIG_ESPVIL_USB_HOST
        lv_label_set_text(status_title_label, "USB HID Host");
        lv_label_set_text(status_body_label, keyboard_is_connected()
                                                 ? "USB keyboard connected."
                                                 : "Connect a keyboard to the USB OTG port.");
#else
        lv_label_set_text(status_title_label, "USB Disabled");
        lv_label_set_text(status_body_label, "USB Host is disabled in config.h");
#endif
        return;
    }

    if (entry->kind != ENTRY_LUA_SCRIPT) {
        return;
    }

    char      log_buf[1024] = "";
    esp_err_t err           = lua_app_run_file(entry->script.path, log_buf, sizeof(log_buf));

    lv_label_set_text(status_title_label,
                      err == ESP_OK ? "Execution successful" : "Execution failed");
    lv_obj_set_style_text_color(
        status_title_label,
        lv_color_hex(err == ESP_OK ? ESPVIL_UI_COLOR_SUCCESS : ESPVIL_UI_COLOR_ERROR),
        LV_PART_MAIN);
    lv_label_set_text(status_body_label, log_buf[0] ? log_buf : esp_err_to_name(err));
    lv_obj_scroll_to_y(status_panel, 0, LV_ANIM_OFF);
}

static void render_app(void) {
    if (selected_item >= s_entry_count) {
        render_home();
        return;
    }

    ui_entry_t *entry = &s_entries[selected_item];

    if (entry->kind == ENTRY_RELOAD_SCRIPTS) {
        render_home();
        return;
    }

    if (entry->kind == ENTRY_UPLOAD) {
        render_wifi_upload();
        return;
    }

    if (entry->kind == ENTRY_BLE) {
        s_ble_menu_idx = BLE_OPT_SCAN;
        render_ble_menu();
        return;
    }

    begin_subscreen("APPLICATION");

    create_label(screen, entry->meta.title, 12, 50, 296, 25, ESPVIL_UI_COLOR_TEXT);
    create_label(screen, entry->meta.description, 12, 76, 296, 20, ESPVIL_UI_COLOR_MUTED);

    status_panel = create_panel(screen, 8, 103, 304, 103, ESPVIL_UI_COLOR_SURFACE);
    lv_obj_add_flag(status_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(status_panel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(status_panel, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_pad_all(status_panel, ESPVIL_UI_APP_PANEL_PADDING, LV_PART_MAIN);

    status_title_label =
        create_label(status_panel, "Running...", 0, 0, 276, 20, ESPVIL_UI_COLOR_ACCENT);
    status_body_label =
        create_label(status_panel, "Please wait", 0, 25, 276, 0, ESPVIL_UI_COLOR_MUTED);
    lv_obj_set_height(status_body_label, LV_SIZE_CONTENT);

    set_footer("UP/DOWN: Scroll  LEFT: Back", "SELECT: Back");

    s_view = VIEW_APP;
    lv_refr_now(NULL);
    run_selected_entry();
}

static void navigate_grid(button_t button) {
    if (s_entry_count == 0) {
        return;
    }

    size_t row  = selected_item / 2;
    size_t col  = selected_item % 2;
    size_t next = selected_item;

    switch (button) {
    case BTN_LEFT:
        if (col == 1) {
            next--;
        }
        break;

    case BTN_RIGHT:
        if (col == 0 && selected_item + 1 < s_entry_count) {
            next++;
        }
        break;

    case BTN_UP:
        if (row > 0) {
            next -= 2;
        }
        break;

    case BTN_DOWN:
        if (selected_item + 2 < s_entry_count) {
            next += 2;
        }
        break;

    default:
        return;
    }

    if (next != selected_item) {
        selected_item = next;
        update_selection();
    }
}

void ui_handle_button(button_t button) {
    if (button == BTN_NONE) {
        return;
    }

    switch (s_view) {
    case VIEW_UPLOAD_WIFI:
        if (button == BTN_SELECT || button == BTN_LEFT) {
            stop_wifi_upload();
            render_home();
        }
        return;

    case VIEW_BLE_MENU:
        handle_ble_menu_button(button);
        return;

    case VIEW_BLE_SCAN:
        handle_ble_scan_button(button);
        return;

    case VIEW_BLE_PERIPH:
        handle_ble_periph_button(button);
        return;

    case VIEW_APP:
        switch (button) {
        case BTN_UP:
            if (status_panel) {
                lv_obj_scroll_by(status_panel, 0, ESPVIL_UI_SCROLL_STEP, LV_ANIM_ON);
            }
            break;

        case BTN_DOWN:
            if (status_panel) {
                lv_obj_scroll_by(status_panel, 0, -ESPVIL_UI_SCROLL_STEP, LV_ANIM_ON);
            }
            break;

        case BTN_LEFT:
        case BTN_SELECT:
            render_home();
            break;

        case BTN_RIGHT:
            if (status_panel) {
                lv_obj_scroll_to_y(status_panel, 0, LV_ANIM_ON);
            }
            break;

        default:
            break;
        }
        return;

    case VIEW_HOME:
    default:
        switch (button) {
        case BTN_UP:
        case BTN_DOWN:
        case BTN_LEFT:
        case BTN_RIGHT:
            navigate_grid(button);
            break;

        case BTN_SELECT:
            render_app();
            break;

        default:
            break;
        }
        return;
    }
}

void ui_init(void) {
    screen = lv_screen_active();

    selected_item    = 0;
    s_view           = VIEW_HOME;
    s_upload_running = false;
    s_ble_menu_idx   = BLE_OPT_SCAN;

    style_screen();
    render_home();

    ESP_LOGI(ESPVIL_UI_TAG, "UI initialized");
}

#if CONFIG_ESPVIL_USB_HOST
void ui_handle_key(uint8_t keycode) {
    switch (keycode) {
    case KEYBOARD_KEY_UP:
        ui_handle_button(BTN_UP);
        break;

    case KEYBOARD_KEY_DOWN:
        ui_handle_button(BTN_DOWN);
        break;

    case KEYBOARD_KEY_LEFT:
        ui_handle_button(BTN_LEFT);
        break;

    case KEYBOARD_KEY_RIGHT:
        ui_handle_button(BTN_RIGHT);
        break;

    case KEYBOARD_KEY_ENTER:
        ui_handle_button(BTN_SELECT);
        break;

    case KEYBOARD_KEY_ESCAPE:
        if (s_view == VIEW_UPLOAD_WIFI) {
            stop_wifi_upload();
            render_home();
        } else if (s_view == VIEW_BLE_SCAN) {
            ble_manager_scan_stop();
            render_ble_menu();
        } else if (s_view == VIEW_BLE_PERIPH) {
            render_ble_menu();
        } else if (s_view == VIEW_BLE_MENU || s_view == VIEW_APP) {
            render_home();
        }
        break;

    default:
        break;
    }
}
#endif
