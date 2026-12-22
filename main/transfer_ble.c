/*
 * espvil BLE file protocol (little-endian). The client writes one request to RX
 * and gets exactly one notification on TX: [op | 0x80][status][payload].
 *
 *  0x01 PUT_BEGIN  u32 size, u32 crc32, name
 *  0x02 PUT_DATA   u32 offset, bytes        -> u32 received
 *  0x03 PUT_END
 *  0x04 ABORT
 *  0x05 LIST       u16 index                -> u32 size, name
 *  0x06 GET        u32 offset, name         -> u32 total, bytes
 */
#include "transfer.h"

#include "esp_random.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "usb_drive.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

void ble_store_config_init(void);

enum { OP_PUT_BEGIN = 1, OP_PUT_DATA, OP_PUT_END, OP_ABORT, OP_LIST, OP_GET };
enum { ST_OK, ST_BAD_REQUEST, ST_REJECTED, ST_NOT_FOUND, ST_FAILED };

#define DEVICE_NAME "espvil"
#define MSG_MAX 512

/* e5b1000X-7a3c-4c8e-9f21-657370766c00 */
#define ESPVIL_UUID(x)                                                                             \
    BLE_UUID128_INIT(0x00, 0x6c, 0x76, 0x70, 0x73, 0x65, 0x21, 0x9f, 0x8e, 0x4c, 0x3c, 0x7a, (x),  \
                     0x00, 0xb1, 0xe5)

static const ble_uuid128_t SVC_UUID = ESPVIL_UUID(1);
static const ble_uuid128_t RX_UUID  = ESPVIL_UUID(2);
static const ble_uuid128_t TX_UUID  = ESPVIL_UUID(3);

static uint16_t      s_tx_handle;
static uint8_t       s_addr_type;
static uint32_t      s_passkey;
static uint32_t      s_crc;
static volatile bool s_stopping;

static uint32_t get_u32(const uint8_t *p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_u32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        p[i] = v >> (8 * i);
    }
}

static bool copy_name(char *out, const uint8_t *data, size_t len) {
    if (len > TRANSFER_NAME_MAX || memchr(data, 0, len)) {
        return false;
    }
    memcpy(out, data, len);
    out[len] = '\0';
    return transfer_name_ok(out);
}

static uint8_t do_list(uint16_t index, uint8_t *out, size_t *out_len) {
    DIR *dir = opendir(USB_DRIVE_MOUNT_PATH);
    if (!dir) {
        return ST_FAILED;
    }
    struct dirent *ent;
    uint8_t        status = ST_NOT_FOUND;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_type == DT_DIR || !transfer_name_ok(ent->d_name) || index-- > 0) {
            continue;
        }
        char        path[96];
        struct stat st = {0};
        transfer_path(ent->d_name, path, sizeof(path));
        stat(path, &st);
        put_u32(out, st.st_size);
        size_t n = strlen(ent->d_name);
        memcpy(out + 4, ent->d_name, n);
        *out_len = 4 + n;
        status   = ST_OK;
        break;
    }
    closedir(dir);
    return status;
}

static uint8_t do_get(const char *name, uint32_t offset, uint8_t *out, size_t room,
                      size_t *out_len) {
    char path[96];
    transfer_path(name, path, sizeof(path));
    struct stat st;
    FILE       *fp = fopen(path, "rb");
    if (!fp) {
        return ST_NOT_FOUND;
    }
    uint8_t status = ST_FAILED;
    if (stat(path, &st) == 0 && fseek(fp, offset, SEEK_SET) == 0) {
        put_u32(out, st.st_size);
        *out_len = 4 + fread(out + 4, 1, room - 4, fp);
        status   = ST_OK;
    }
    fclose(fp);
    return status;
}

/* room is the payload space in one notification (at least 14 bytes) */
static uint8_t handle_request(uint8_t op, const uint8_t *p, size_t len, uint8_t *out, size_t room,
                              size_t *out_len) {
    char name[TRANSFER_NAME_MAX + 1];

    switch (op) {
    case OP_PUT_BEGIN:
        if (len < 9 || !copy_name(name, p + 8, len - 8)) {
            return ST_BAD_REQUEST;
        }
        s_crc = get_u32(p + 4);
        return transfer_begin(name, get_u32(p)) == ESP_OK ? ST_OK : ST_REJECTED;

    case OP_PUT_DATA:
        if (len < 4 || get_u32(p) != transfer_received()) {
            return ST_BAD_REQUEST;
        }
        if (transfer_write(p + 4, len - 4) != ESP_OK) {
            return ST_FAILED;
        }
        put_u32(out, transfer_received());
        *out_len = 4;
        return ST_OK;

    case OP_PUT_END:
        return transfer_finish(&s_crc) == ESP_OK ? ST_OK : ST_FAILED;

    case OP_ABORT:
        transfer_abort();
        return ST_OK;

    case OP_LIST:
        if (len != 2) {
            return ST_BAD_REQUEST;
        }
        /* A long name needs a bigger MTU than the minimum */
        if (room < 4 + TRANSFER_NAME_MAX) {
            return ST_FAILED;
        }
        return do_list(p[0] | (p[1] << 8), out, out_len);

    case OP_GET:
        if (len < 5 || !copy_name(name, p + 4, len - 4)) {
            return ST_BAD_REQUEST;
        }
        return do_get(name, get_u32(p), out, room, out_len);

    default:
        return ST_BAD_REQUEST;
    }
}

static int rx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    /* Only the NimBLE host task gets here, so static buffers are safe */
    static uint8_t req[MSG_MAX];
    static uint8_t rsp[MSG_MAX];
    uint16_t       len = 0;

    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR ||
        ble_hs_mbuf_to_flat(ctxt->om, req, sizeof(req), &len) != 0 || len < 1) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    uint16_t mtu = ble_att_mtu(conn);
    size_t   max = mtu > 3 ? mtu - 3 : 20; /* ATT notification payload */
    if (max > sizeof(rsp)) {
        max = sizeof(rsp);
    }

    size_t out_len = 0;
    rsp[0]         = req[0] | 0x80;
    rsp[1]         = handle_request(req[0], req + 1, len - 1, rsp + 2, max - 2, &out_len);
    if (rsp[1] != ST_OK) {
        out_len = 0;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(rsp, 2 + out_len);
    if (!om || ble_gatts_notify_custom(conn, s_tx_handle, om) != 0) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return 0;
}

static int tx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    return BLE_ATT_ERR_UNLIKELY; /* notify only */
}

static const struct ble_gatt_svc_def SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {
                    .uuid      = &RX_UUID.u,
                    .access_cb = rx_access,
                    /* requires pairing with the on-screen passkey */
                    .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC |
                             BLE_GATT_CHR_F_WRITE_AUTHEN,
                },
                {
                    .uuid       = &TX_UUID.u,
                    .access_cb  = tx_access,
                    .val_handle = &s_tx_handle,
                    .flags      = BLE_GATT_CHR_F_NOTIFY,
                },
                {0},
            },
    },
    {0},
};

static void advertise(void);

static int gap_event(struct ble_gap_event *event, void *arg) {
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            advertise();
        } else {
            transfer_status_set("Connected");
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        transfer_abort();
        if (!s_stopping) {
            transfer_status_set("Disconnected");
            advertise();
        }
        break;

    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = s_passkey};
            ble_sm_inject_io(event->passkey.conn_handle, &io);
        }
        break;

    default:
        break;
    }
    return 0;
}

static void advertise(void) {
    struct ble_hs_adv_fields fields = {
        .flags                = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .uuids128             = &SVC_UUID,
        .num_uuids128         = 1,
        .uuids128_is_complete = 1,
        .name                 = (const uint8_t *)DEVICE_NAME,
        .name_len             = strlen(DEVICE_NAME),
        .name_is_complete     = 1,
    };
    struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
    };

    if (ble_gap_adv_set_fields(&fields) != 0 ||
        ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL) != 0) {
        transfer_status_set("BLE advertising failed");
    }
}

static void on_sync(void) {
    if (ble_hs_id_infer_auto(0, &s_addr_type) == 0) {
        advertise();
    }
}

static void host_task(void *arg) {
    nimble_port_run(); /* returns after nimble_port_stop() */
    nimble_port_freertos_deinit();
}

esp_err_t transfer_ble_start(char *info, size_t info_sz) {
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        return err;
    }
    err = nimble_port_init();
    if (err != ESP_OK) {
        return err;
    }

    s_stopping = false;
    s_passkey  = esp_random() % 1000000u;

    ble_hs_cfg.sync_cb    = on_sync;
    ble_hs_cfg.sm_io_cap  = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 0;
    ble_hs_cfg.sm_mitm    = 1;
    ble_hs_cfg.sm_sc      = 1;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_gatts_count_cfg(SERVICES) != 0 || ble_gatts_add_svcs(SERVICES) != 0 ||
        ble_svc_gap_device_name_set(DEVICE_NAME) != 0) {
        nimble_port_deinit();
        return ESP_FAIL;
    }
    ble_store_config_init();

    snprintf(info, info_sz, "BLE name: %s\nPasskey: %06u", DEVICE_NAME, (unsigned)s_passkey);
    transfer_status_set("Waiting for connection");
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

void transfer_ble_stop(void) {
    s_stopping = true;
    if (nimble_port_stop() == 0) {
        nimble_port_deinit();
    }
    transfer_abort();
}
