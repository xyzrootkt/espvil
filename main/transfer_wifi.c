#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "transfer.h"
#include "usb_drive.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

static httpd_handle_t s_server;
static esp_netif_t   *s_netif;

static const char PAGE[] =
    "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
    "<title>espvil</title><h1>espvil</h1>"
    "<input type=file id=f multiple> <button onclick=up()>Upload</button><p id=s></p><ul id=l></ul>"
    "<script>"
    "async function ls(){const t=await(await fetch('/list')).text();l.innerHTML=t.split('\\n')"
    ".filter(n=>n).map(n=>`<li><a href='/f/${n}' download>${n}</a></li>`).join('')}"
    "async function up(){for(const x of f.files){s.textContent='Sending '+x.name;"
    "const r=await fetch('/f/'+encodeURIComponent(x.name),{method:'PUT',body:x});"
    "if(!r.ok){s.textContent=x.name+': '+await r.text();return}}s.textContent='Done';ls()}"
    "ls()</script>";

static esp_err_t page_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, PAGE, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t list_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/plain");
    DIR *dir = opendir(USB_DRIVE_MOUNT_PATH);
    if (!dir) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "cannot open drive");
    }
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_type != DT_DIR && transfer_name_ok(ent->d_name)) {
            httpd_resp_sendstr_chunk(req, ent->d_name);
            httpd_resp_sendstr_chunk(req, "\n");
        }
    }
    closedir(dir);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t file_get(httpd_req_t *req) {
    const char *name = req->uri + 3; /* skip "/f/" */
    char        path[96];
    if (!transfer_name_ok(name)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad file name");
    }
    transfer_path(name, path, sizeof(path));
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }

    httpd_resp_set_type(req, "application/octet-stream");
    char      buf[1024];
    size_t    n;
    esp_err_t err = ESP_OK;
    while (err == ESP_OK && (n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        err = httpd_resp_send_chunk(req, buf, n);
    }
    fclose(fp);
    return err == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : err;
}

static esp_err_t file_put(httpd_req_t *req) {
    esp_err_t err = transfer_begin(req->uri + 3, req->content_len);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "rejected: bad name (use A-Z a-z 0-9 . _ -), too big or drive busy");
        return ESP_FAIL; /* close the socket, body was not read */
    }

    char   buf[1024];
    size_t left     = req->content_len;
    int    timeouts = 0;
    while (left > 0) {
        int n = httpd_req_recv(req, buf, left < sizeof(buf) ? left : sizeof(buf));
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) {
            continue;
        }
        if (n <= 0 || transfer_write(buf, n) != ESP_OK) {
            transfer_abort();
            transfer_status_set("Upload failed");
            return ESP_FAIL;
        }
        left -= n;
    }

    if (transfer_finish(NULL) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
    }
    return httpd_resp_sendstr(req, "OK");
}

static esp_err_t start_server(void) {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size     = 8192;
    cfg.uri_match_fn   = httpd_uri_match_wildcard;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        return err;
    }

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_get},
        {.uri = "/list", .method = HTTP_GET, .handler = list_get},
        {.uri = "/f/*", .method = HTTP_GET, .handler = file_get},
        {.uri = "/f/*", .method = HTTP_PUT, .handler = file_put},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        err = httpd_register_uri_handler(s_server, &routes[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}

esp_err_t transfer_wifi_start(char *info, size_t info_sz) {
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    s_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err                     = esp_wifi_init(&init);
    if (err != ESP_OK) {
        goto fail;
    }

    wifi_config_t ap = {
        .ap = {.channel = 1, .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK},
    };
    uint8_t mac[6] = {0};
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err != ESP_OK) {
        goto fail;
    }
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "espvil-%02X%02X", mac[4], mac[5]);
    /* New password on every start, shown only on the screen */
    snprintf((char *)ap.ap.password, sizeof(ap.ap.password), "%08u",
             (unsigned)(esp_random() % 100000000u));

    if ((err = esp_wifi_set_config(WIFI_IF_AP, &ap)) != ESP_OK ||
        (err = esp_wifi_start()) != ESP_OK || (err = start_server()) != ESP_OK) {
        goto fail;
    }

    snprintf(info, info_sz, "Wi-Fi: %s\nPass: %s\nOpen: http://192.168.4.1", (char *)ap.ap.ssid,
             (char *)ap.ap.password);
    transfer_status_set("Waiting for files");
    return ESP_OK;

fail:
    transfer_wifi_stop();
    return err;
}

void transfer_wifi_stop(void) {
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    transfer_abort();
    esp_wifi_stop();
    esp_wifi_deinit();
    if (s_netif) {
        esp_netif_destroy_default_wifi(s_netif);
        s_netif = NULL;
    }
}
