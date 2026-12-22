
#include "lua_app.h"

#include "ble_manager.h"
#include "buzzer.h"
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if __has_include("lua.h")
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#define ESPVIL_HAS_LUA 1
#else
#define ESPVIL_HAS_LUA 0
#endif

static const char *TAG = "espvil-lua";

static char  *s_log_buf;
static size_t s_log_sz;
static size_t s_log_pos;

static volatile uint32_t s_mgmt_frames;
static bool              s_sniffer_state;

static void IRAM_ATTR wifi_promiscuous_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
    (void)buf;

    if (type == WIFI_PKT_MGMT) {
        s_mgmt_frames++;
    }
}

void rt_sniffer_set(bool enable) {
    if (enable) {
        wifi_mode_t mode;

        if (esp_wifi_get_mode(&mode) != ESP_OK) {
            return;
        }

        s_mgmt_frames = 0;

        if (esp_wifi_set_promiscuous_rx_cb(wifi_promiscuous_cb) != ESP_OK) {
            return;
        }

        if (esp_wifi_set_promiscuous(true) != ESP_OK) {
            return;
        }

        s_sniffer_state = true;
    } else {
        esp_wifi_set_promiscuous(false);
        s_sniffer_state = false;
    }
}

bool rt_sniffer_is_enabled(void) {
    return s_sniffer_state;
}

uint32_t rt_sniffer_mgmt_count(void) {
    return s_mgmt_frames;
}

static void lua_log_append(const char *line) {
    if (!line) {
        return;
    }

    ESP_LOGI(TAG, "%s", line);

    if (!s_log_buf || s_log_sz == 0 || s_log_pos >= s_log_sz - 1) {
        return;
    }

    size_t remaining = s_log_sz - s_log_pos;
    int    written   = snprintf(s_log_buf + s_log_pos, remaining, "%s\n", line);

    if (written > 0) {
        size_t used = (size_t)written;

        if (used >= remaining) {
            s_log_pos = s_log_sz - 1;
        } else {
            s_log_pos += used;
        }
    }
}

static void trim_newline(char *s) {
    size_t n = strlen(s);

    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) {
        s[--n] = '\0';
    }
}

static bool wifi_is_initialized(void) {
    wifi_mode_t mode;
    return esp_wifi_get_mode(&mode) == ESP_OK;
}

static const char *wifi_mode_name(wifi_mode_t mode) {
    switch (mode) {
    case WIFI_MODE_NULL:
        return "NULL";
    case WIFI_MODE_STA:
        return "STA";
    case WIFI_MODE_AP:
        return "AP";
    case WIFI_MODE_APSTA:
        return "APSTA";
    default:
        return "UNKNOWN";
    }
}

static bool tcp_check_host(const char *ip, uint16_t port, uint32_t timeout_ms) {
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);

    if (sock < 0) {
        return false;
    }

    struct timeval tv = {
        .tv_sec  = timeout_ms / 1000,
        .tv_usec = (timeout_ms % 1000) * 1000,
    };

    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port   = htons(port),
    };

    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
        close(sock);
        return false;
    }

    bool result = connect(sock, (struct sockaddr *)&addr, sizeof(addr)) == 0;

    close(sock);
    return result;
}

void lua_app_read_meta(const char *path, lua_script_meta_t *out_meta) {
    if (!out_meta) {
        return;
    }

    const char *base = path ? strrchr(path, '/') : NULL;
    base             = base ? base + 1 : (path ? path : "script.lua");

    strlcpy(out_meta->title, base, sizeof(out_meta->title));
    strlcpy(out_meta->description, "Lua script", sizeof(out_meta->description));

    FILE *fp = path ? fopen(path, "r") : NULL;

    if (!fp) {
        return;
    }

    char line[160];

    for (int i = 0; i < 12 && fgets(line, sizeof(line), fp); i++) {
        if (strncmp(line, "-- @title:", 10) == 0) {
            const char *value = line + 10;

            while (*value == ' ') {
                value++;
            }

            strlcpy(out_meta->title, value, sizeof(out_meta->title));
            trim_newline(out_meta->title);
        } else if (strncmp(line, "-- @desc:", 9) == 0) {
            const char *value = line + 9;

            while (*value == ' ') {
                value++;
            }

            strlcpy(out_meta->description, value, sizeof(out_meta->description));

            trim_newline(out_meta->description);
        }
    }

    fclose(fp);
}

#if ESPVIL_HAS_LUA

static int lua_push_error(lua_State *L, const char *message) {
    lua_pushnil(L);
    lua_pushstring(L, message ? message : "unknown error");
    return 2;
}

static int l_print(lua_State *L) {
    int    nargs = lua_gettop(L);
    char   buffer[256];
    size_t pos = 0;

    for (int i = 1; i <= nargs; i++) {
        size_t      len   = 0;
        const char *value = luaL_tolstring(L, i, &len);

        if (value && pos < sizeof(buffer) - 1) {
            if (i > 1 && pos < sizeof(buffer) - 2) {
                buffer[pos++] = ' ';
            }

            size_t available = sizeof(buffer) - pos - 1;
            size_t copy_len  = len < available ? len : available;

            memcpy(buffer + pos, value, copy_len);
            pos += copy_len;
        }

        lua_pop(L, 1);
    }

    buffer[pos] = '\0';
    lua_log_append(buffer);

    return 0;
}

static int l_beep(lua_State *L) {
    lua_Integer freq = luaL_checkinteger(L, 1);
    lua_Integer ms   = luaL_checkinteger(L, 2);

    if (freq < 100 || freq > 10000) {
        return luaL_error(L, "frequency must be 100-10000 Hz");
    }

    if (ms < 1 || ms > 5000) {
        return luaL_error(L, "duration must be 1-5000 ms");
    }

    buzzer_beep((uint32_t)freq, (uint32_t)ms);
    return 0;
}

static int l_delay_ms(lua_State *L) {
    lua_Integer ms = luaL_checkinteger(L, 1);

    if (ms < 0 || ms > 60000) {
        return luaL_error(L, "delay must be 0-60000 ms");
    }

    vTaskDelay(pdMS_TO_TICKS((uint32_t)ms));
    return 0;
}

static int l_millis(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)(esp_timer_get_time() / 1000));
    return 1;
}

static int l_heap_free(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)heap_caps_get_free_size(MALLOC_CAP_8BIT));

    return 1;
}

static int l_heap_largest(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    return 1;
}

static int l_heap_min_free(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));

    return 1;
}

static int l_random(lua_State *L) {
    lua_Integer min = luaL_optinteger(L, 1, 0);
    lua_Integer max = luaL_optinteger(L, 2, 2147483647);

    if (min > max) {
        return luaL_error(L, "minimum cannot exceed maximum");
    }

    uint32_t value = esp_random();

    uint64_t range = (uint64_t)(max - min) + 1;

    if (range == 0 || range > UINT32_MAX) {
        return luaL_error(L, "random range is too large");
    }

    lua_pushinteger(L, min + (lua_Integer)(value % range));
    return 1;
}

static int l_chip_info(lua_State *L) {
    esp_chip_info_t info;
    esp_chip_info(&info);

    lua_createtable(L, 0, 5);

    lua_pushstring(L, CONFIG_IDF_TARGET);
    lua_setfield(L, -2, "model");

    lua_pushinteger(L, info.cores);
    lua_setfield(L, -2, "cores");

    lua_pushinteger(L, info.revision);
    lua_setfield(L, -2, "revision");

    lua_pushinteger(L, info.features);
    lua_setfield(L, -2, "features");

    lua_pushstring(L, esp_get_idf_version());
    lua_setfield(L, -2, "idf_version");

    return 1;
}

static int l_tcp_check(lua_State *L) {
    const char *ip      = luaL_checkstring(L, 1);
    lua_Integer port    = luaL_checkinteger(L, 2);
    lua_Integer timeout = luaL_optinteger(L, 3, 400);

    if (port < 1 || port > 65535) {
        return luaL_error(L, "port must be 1-65535");
    }

    if (timeout < 1 || timeout > 10000) {
        return luaL_error(L, "timeout must be 1-10000 ms");
    }

    lua_pushboolean(L, tcp_check_host(ip, (uint16_t)port, (uint32_t)timeout));

    return 1;
}

static int l_wifi_status(lua_State *L) {
    wifi_mode_t mode;

    esp_err_t err = esp_wifi_get_mode(&mode);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    wifi_ap_record_t ap        = {0};
    bool             connected = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;

    lua_createtable(L, 0, 4);

    lua_pushboolean(L, true);
    lua_setfield(L, -2, "initialized");

    lua_pushstring(L, wifi_mode_name(mode));
    lua_setfield(L, -2, "mode");

    lua_pushboolean(L, connected);
    lua_setfield(L, -2, "connected");

    lua_pushboolean(L, mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA);
    lua_setfield(L, -2, "ap_enabled");

    return 1;
}

static int l_wifi_info(lua_State *L) {
    wifi_ap_record_t ap = {0};

    esp_err_t err = esp_wifi_sta_get_ap_info(&ap);

    if (err != ESP_OK) {
        return lua_push_error(L, "STA is not connected");
    }

    lua_createtable(L, 0, 5);

    lua_pushstring(L, (const char *)ap.ssid);
    lua_setfield(L, -2, "ssid");

    lua_pushinteger(L, ap.rssi);
    lua_setfield(L, -2, "rssi");

    lua_pushinteger(L, ap.primary);
    lua_setfield(L, -2, "channel");

    lua_pushinteger(L, ap.authmode);
    lua_setfield(L, -2, "auth");

    char bssid[18];

    snprintf(bssid, sizeof(bssid), "%02X:%02X:%02X:%02X:%02X:%02X", ap.bssid[0], ap.bssid[1],
             ap.bssid[2], ap.bssid[3], ap.bssid[4], ap.bssid[5]);

    lua_pushstring(L, bssid);
    lua_setfield(L, -2, "bssid");

    return 1;
}

static int l_wifi_ip(lua_State *L) {
    if (!wifi_is_initialized()) {
        return lua_push_error(L, "Wi-Fi is not initialized");
    }

    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");

    if (!netif) {
        return lua_push_error(L, "STA network interface not found");
    }

    esp_netif_ip_info_t ip_info = {0};

    esp_err_t err = esp_netif_get_ip_info(netif, &ip_info);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    char ip[16];
    char gateway[16];
    char netmask[16];

    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&ip_info.ip));
    snprintf(gateway, sizeof(gateway), IPSTR, IP2STR(&ip_info.gw));
    snprintf(netmask, sizeof(netmask), IPSTR, IP2STR(&ip_info.netmask));

    lua_createtable(L, 0, 3);

    lua_pushstring(L, ip);
    lua_setfield(L, -2, "ip");

    lua_pushstring(L, gateway);
    lua_setfield(L, -2, "gateway");

    lua_pushstring(L, netmask);
    lua_setfield(L, -2, "netmask");

    return 1;
}

static int l_wifi_mac(lua_State *L) {
    uint8_t mac[6];

    esp_err_t err = esp_wifi_get_mac(WIFI_IF_STA, mac);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    char value[18];

    snprintf(value, sizeof(value), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
             mac[4], mac[5]);

    lua_pushstring(L, value);
    return 1;
}

static int l_wifi_ap_clients(lua_State *L) {
    wifi_mode_t mode;

    esp_err_t err = esp_wifi_get_mode(&mode);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    if (mode != WIFI_MODE_AP && mode != WIFI_MODE_APSTA) {
        return lua_push_error(L, "SoftAP is not enabled");
    }

    wifi_sta_list_t clients = {0};

    err = esp_wifi_ap_get_sta_list(&clients);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    lua_pushinteger(L, clients.num);
    return 1;
}

static int l_wifi_scan(lua_State *L) {
    lua_Integer max_n = luaL_optinteger(L, 1, 8);

    if (max_n < 1 || max_n > 16) {
        return luaL_error(L, "limit must be between 1 and 16");
    }

    wifi_mode_t mode;

    esp_err_t err = esp_wifi_get_mode(&mode);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    if (mode != WIFI_MODE_STA && mode != WIFI_MODE_APSTA) {
        return lua_push_error(L, "scan requires STA or APSTA mode");
    }

    wifi_scan_config_t config = {
        .show_hidden = false,
        .scan_type   = WIFI_SCAN_TYPE_ACTIVE,
    };

    err = esp_wifi_scan_start(&config, true);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    uint16_t ap_num = 0;

    err = esp_wifi_scan_get_ap_num(&ap_num);

    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    uint16_t take = ap_num < (uint16_t)max_n ? ap_num : (uint16_t)max_n;

    wifi_ap_record_t *records = calloc(take ? take : 1, sizeof(*records));

    if (!records) {
        esp_wifi_clear_ap_list();
        return lua_push_error(L, "out of memory");
    }

    if (take > 0) {
        err = esp_wifi_scan_get_ap_records(&take, records);

        if (err != ESP_OK) {
            free(records);
            return lua_push_error(L, esp_err_to_name(err));
        }
    } else {
        esp_wifi_clear_ap_list();
    }

    lua_createtable(L, (int)take, 0);

    for (uint16_t i = 0; i < take; i++) {
        lua_createtable(L, 0, 5);

        lua_pushstring(L, (const char *)records[i].ssid);
        lua_setfield(L, -2, "ssid");

        lua_pushinteger(L, records[i].primary);
        lua_setfield(L, -2, "channel");

        lua_pushinteger(L, records[i].rssi);
        lua_setfield(L, -2, "rssi");

        lua_pushinteger(L, records[i].authmode);
        lua_setfield(L, -2, "auth");

        lua_pushinteger(L, records[i].pairwise_cipher);
        lua_setfield(L, -2, "cipher");

        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }

    free(records);
    return 1;
}

static int l_sniffer_set(lua_State *L) {
    rt_sniffer_set(lua_toboolean(L, 1));
    lua_pushboolean(L, rt_sniffer_is_enabled());
    return 1;
}

static int l_sniffer_count(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)rt_sniffer_mgmt_count());

    return 1;
}

static int l_ble_scan(lua_State *L) {
    lua_Integer seconds = luaL_optinteger(L, 1, 10);

    if (seconds < 1 || seconds > 60) {
        return luaL_error(L, "scan duration must be 1-60 seconds");
    }

    esp_err_t err = ble_manager_scan_start((uint8_t)seconds);
    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    err = ble_manager_scan_wait((uint32_t)seconds * 1000U + 2000U);
    if (err != ESP_OK) {
        ble_manager_scan_stop();
        return lua_push_error(L, esp_err_to_name(err));
    }

    ble_manager_device_t devices[BLE_MANAGER_MAX_DEVICES];
    size_t               count = ble_manager_scan_results(devices, BLE_MANAGER_MAX_DEVICES);

    lua_createtable(L, (int)count, 0);

    for (size_t i = 0; i < count; i++) {
        lua_createtable(L, 0, 6);

        lua_pushstring(L, devices[i].name[0] ? devices[i].name : "Unknown");
        lua_setfield(L, -2, "name");

        lua_pushstring(L, devices[i].address);
        lua_setfield(L, -2, "address");

        lua_pushinteger(L, devices[i].rssi);
        lua_setfield(L, -2, "rssi");

        lua_pushinteger(L, devices[i].addr_type);
        lua_setfield(L, -2, "addr_type");

        if (devices[i].has_tx_power) {
            lua_pushinteger(L, devices[i].tx_power);
            lua_setfield(L, -2, "tx_power");
        }

        if (devices[i].has_mfg_id) {
            lua_pushinteger(L, devices[i].mfg_id);
            lua_setfield(L, -2, "mfg_id");
        }

        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }

    return 1;
}

static int l_ble_start(lua_State *L) {
    const char *name = luaL_optstring(L, 1, NULL);

    esp_err_t err = ble_manager_test_start(name);
    if (err != ESP_OK) {
        return lua_push_error(L, esp_err_to_name(err));
    }

    lua_pushboolean(L, 1);
    return 1;
}

static int l_ble_stop(lua_State *L) {
    ble_manager_test_stop();
    lua_pushboolean(L, 1);
    return 1;
}

static int l_ble_status(lua_State *L) {
    ble_manager_status_t st;
    ble_manager_get_status(&st);

    lua_createtable(L, 0, 7);

    lua_pushboolean(L, st.initialized);
    lua_setfield(L, -2, "initialized");

    lua_pushboolean(L, st.scanning);
    lua_setfield(L, -2, "scanning");

    lua_pushboolean(L, st.advertising);
    lua_setfield(L, -2, "advertising");

    lua_pushboolean(L, st.connected);
    lua_setfield(L, -2, "connected");

    lua_pushboolean(L, st.service_registered);
    lua_setfield(L, -2, "service_registered");

    lua_pushinteger(L, (lua_Integer)st.device_count);
    lua_setfield(L, -2, "device_count");

    lua_pushstring(L, st.peripheral_name);
    lua_setfield(L, -2, "peripheral_name");

    return 1;
}

static const luaL_Reg espvil_lib[] = {
    {"print", l_print},
    {"beep", l_beep},
    {"delay_ms", l_delay_ms},

    {"millis", l_millis},
    {"uptime_ms", l_millis},

    {"heap_free", l_heap_free},
    {"heap_largest", l_heap_largest},
    {"heap_min_free", l_heap_min_free},

    {"random", l_random},
    {"chip_info", l_chip_info},

    {"tcp_check", l_tcp_check},

    {"wifi_status", l_wifi_status},
    {"wifi_info", l_wifi_info},
    {"wifi_ip", l_wifi_ip},
    {"wifi_mac", l_wifi_mac},
    {"wifi_scan", l_wifi_scan},
    {"wifi_ap_clients", l_wifi_ap_clients},

    {"sniffer_set", l_sniffer_set},
    {"sniffer_count", l_sniffer_count},

    {"ble_scan", l_ble_scan},
    {"ble_start", l_ble_start},
    {"ble_stop", l_ble_stop},
    {"ble_status", l_ble_status},

    {NULL, NULL},
};

#endif

esp_err_t lua_app_init(void) {
#if ESPVIL_HAS_LUA
    ESP_LOGI(TAG, "Lua runtime enabled");
#else
    ESP_LOGW(TAG, "Lua headers not found; add Lua component to components/lua");
#endif

    return ESP_OK;
}

esp_err_t lua_app_run_file(const char *path, char *out_log, size_t out_sz) {
    if (!path) {
        return ESP_ERR_INVALID_ARG;
    }

    s_log_buf = out_log;
    s_log_sz  = out_sz;
    s_log_pos = 0;

    if (out_log && out_sz > 0) {
        out_log[0] = '\0';
    }

#if !ESPVIL_HAS_LUA
    lua_log_append("Lua component missing (components/lua).");
    s_log_buf = NULL;
    s_log_sz  = 0;
    return ESP_ERR_NOT_SUPPORTED;
#else
    lua_State *L = luaL_newstate();

    if (!L) {
        s_log_buf = NULL;
        s_log_sz  = 0;
        return ESP_ERR_NO_MEM;
    }

    luaL_openlibs(L);

    luaL_newlib(L, espvil_lib);
    lua_setglobal(L, "espvil");

    ESP_LOGI(TAG, "Heap internal: free=%u largest=%u",
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    ESP_LOGI(TAG, "Heap 8-bit: free=%u largest=%u",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    ESP_LOGI(TAG, "PSRAM: free=%u largest=%u",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));

    errno = 0;
    FILE *probe = fopen(path, "r");

    if (probe == NULL) {
        ESP_LOGE(TAG, "File probe failed: path=%s errno=%d (%s)",
                path, errno, strerror(errno));
    } else {
        ESP_LOGI(TAG, "File probe OK: path=%s first_byte=%d",
                path, fgetc(probe));
        fclose(probe);
    }

    int rc = luaL_dofile(L, path);

    if (rc != LUA_OK) {
        const char *error = lua_tostring(L, -1);

        lua_log_append(error ? error : "Unknown Lua error");

        lua_close(L);

        s_log_buf = NULL;
        s_log_sz  = 0;

        return ESP_FAIL;
    }

    lua_close(L);

    s_log_buf = NULL;
    s_log_sz  = 0;

    return ESP_OK;
#endif
}
