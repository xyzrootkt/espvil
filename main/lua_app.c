#include "lua_app.h"

#include "buzzer.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if __has_include("lua.h")
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#define ESPVIL_HAS_LUA 1
#else
#define ESPVIL_HAS_LUA 0
#endif

static const char *TAG = "espvil-lua";

static char  *s_log_buf = NULL;
static size_t s_log_sz  = 0;
static size_t s_log_pos = 0;

static volatile uint32_t s_mgmt_frames   = 0;
static bool              s_sniffer_state = false;

static void IRAM_ATTR wifi_promiscuous_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
    (void)buf;
    if (type == WIFI_PKT_MGMT) {
        s_mgmt_frames++;
    }
}

void rt_sniffer_set(bool enable) {
    if (enable) {
        s_mgmt_frames   = 0;
        s_sniffer_state = true;
        esp_wifi_set_promiscuous_rx_cb(wifi_promiscuous_cb);
        esp_wifi_set_promiscuous(true);
    } else {
        s_sniffer_state = false;
        esp_wifi_set_promiscuous(false);
    }
}

bool rt_sniffer_is_enabled(void) {
    return s_sniffer_state;
}

uint32_t rt_sniffer_mgmt_count(void) {
    return s_mgmt_frames;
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

    bool ok = (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    close(sock);
    return ok;
}

static void trim_newline(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) {
        s[--n] = '\0';
    }
}

void lua_app_read_meta(const char *path, lua_script_meta_t *out_meta) {
    if (!out_meta) {
        return;
    }
    const char *base = path ? strrchr(path, '/') : NULL;
    base = base ? (base + 1) : (path ? path : "script.lua");
    strlcpy(out_meta->title, base, sizeof(out_meta->title));
    strlcpy(out_meta->description, "Lua script", sizeof(out_meta->description));

    FILE *fp = path ? fopen(path, "r") : NULL;
    if (!fp) {
        return;
    }

    char line[160];
    for (int i = 0; i < 12 && fgets(line, sizeof(line), fp) != NULL; i++) {
        if (strncmp(line, "-- @title:", 10) == 0) {
            const char *val = line + 10;
            while (*val == ' ') val++;
            strlcpy(out_meta->title, val, sizeof(out_meta->title));
            trim_newline(out_meta->title);
        } else if (strncmp(line, "-- @desc:", 9) == 0) {
            const char *val = line + 9;
            while (*val == ' ') val++;
            strlcpy(out_meta->description, val, sizeof(out_meta->description));
            trim_newline(out_meta->description);
        }
    }
    fclose(fp);
}

static void lua_log_append(const char *line) {
    if (!line) {
        return;
    }
    ESP_LOGI(TAG, "%s", line);
    if (!s_log_buf || s_log_pos + 1 >= s_log_sz) {
        return;
    }
    int n = snprintf(s_log_buf + s_log_pos, s_log_sz - s_log_pos, "%s\n", line);
    if (n > 0) {
        size_t avail = s_log_sz - s_log_pos - 1;
        s_log_pos += ((size_t)n < avail) ? (size_t)n : avail;
    }
}

#if ESPVIL_HAS_LUA

static int l_print(lua_State *L) {
    int nargs = lua_gettop(L);
    for (int i = 1; i <= nargs; i++) {
        const char *s = luaL_tolstring(L, i, NULL);
        if (s) {
            lua_log_append(s);
        }
        lua_pop(L, 1);
    }
    return 0;
}

static int l_beep(lua_State *L) {
    uint32_t freq = (uint32_t)luaL_checkinteger(L, 1);
    uint32_t ms   = (uint32_t)luaL_checkinteger(L, 2);
    buzzer_beep(freq, ms);
    return 0;
}

static int l_delay_ms(lua_State *L) {
    uint32_t ms = (uint32_t)luaL_checkinteger(L, 1);
    vTaskDelay(pdMS_TO_TICKS(ms));
    return 0;
}

static int l_tcp_check(lua_State *L) {
    const char *ip   = luaL_checkstring(L, 1);
    int         port = (int)luaL_checkinteger(L, 2);
    int         to   = (int)luaL_optinteger(L, 3, 400);
    bool        open = tcp_check_host(ip, (uint16_t)port, (uint32_t)to);
    lua_pushboolean(L, open);
    return 1;
}

static int l_wifi_scan(lua_State *L) {
    int max_n = (int)luaL_optinteger(L, 1, 8);
    if (max_n < 1) max_n = 1;
    if (max_n > 16) max_n = 16;

    wifi_scan_config_t scan_cfg = {.show_hidden = true};
    if (esp_wifi_scan_start(&scan_cfg, true) != ESP_OK) {
        lua_newtable(L);
        return 1;
    }

    uint16_t ap_num = 0;
    esp_wifi_scan_get_ap_num(&ap_num);
    uint16_t take = ap_num < (uint16_t)max_n ? ap_num : (uint16_t)max_n;

    wifi_ap_record_t *recs = calloc(take ? take : 1, sizeof(*recs));
    if (!recs) {
        lua_newtable(L);
        return 1;
    }

    if (esp_wifi_scan_get_ap_records(&take, recs) != ESP_OK) {
        free(recs);
        lua_newtable(L);
        return 1;
    }

    lua_createtable(L, (int)take, 0);
    for (uint16_t i = 0; i < take; i++) {
        lua_createtable(L, 0, 3);
        lua_pushstring(L, (const char *)recs[i].ssid);
        lua_setfield(L, -2, "ssid");
        lua_pushinteger(L, recs[i].primary);
        lua_setfield(L, -2, "ch");
        lua_pushinteger(L, recs[i].rssi);
        lua_setfield(L, -2, "rssi");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    free(recs);
    return 1;
}

static int l_sniffer_set(lua_State *L) {
    rt_sniffer_set(lua_toboolean(L, 1));
    return 0;
}

static int l_sniffer_count(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)rt_sniffer_mgmt_count());
    return 1;
}

static const luaL_Reg espvil_lib[] = {
    {"print",         l_print},
    {"beep",          l_beep},
    {"delay_ms",      l_delay_ms},
    {"tcp_check",     l_tcp_check},
    {"wifi_scan",     l_wifi_scan},
    {"sniffer_set",   l_sniffer_set},
    {"sniffer_count", l_sniffer_count},
    {NULL, NULL},
};

#endif

esp_err_t lua_app_init(void) {
#if ESPVIL_HAS_LUA
    ESP_LOGI(TAG, "Lua runtime enabled");
#else
    ESP_LOGW(TAG, "Lua headers not found; add lua component to components/lua");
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
    return ESP_ERR_NOT_SUPPORTED;
#else
    lua_State *L = luaL_newstate();
    if (!L) {
        s_log_buf = NULL;
        return ESP_ERR_NO_MEM;
    }

    luaL_openlibs(L);
    luaL_newlib(L, espvil_lib);
    lua_setglobal(L, "espvil");

    int rc = luaL_dofile(L, path);
    if (rc != LUA_OK) {
        const char *err_msg = lua_tostring(L, -1);
        lua_log_append(err_msg ? err_msg : "Unknown Lua error");
        lua_close(L);
        s_log_buf = NULL;
        return ESP_FAIL;
    }

    lua_close(L);
    s_log_buf = NULL;
    return ESP_OK;
#endif
}
