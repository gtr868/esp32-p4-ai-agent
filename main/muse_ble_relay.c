#include "muse_ble_relay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "mbedtls/base64.h"
#include "cJSON.h"

static const char *TAG = "MUSE_BLE";

#if CONFIG_BT_ENABLED && CONFIG_BT_NIMBLE_ENABLED

#if CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE
#include "esp_hosted_misc.h"
#endif

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "host/ble_uuid.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

// Official Meta Muse Setup GATT UUIDs (LE byte order, identical to meta/muse-gadget-sdk)
// Service: 7fdd3d1c-38ea-46cf-8b46-314ecf5f240c
static const ble_uuid128_t SVC_UUID = BLE_UUID128_INIT(
    0x0c, 0x24, 0x5f, 0xcf, 0x4e, 0x31, 0x46, 0x8b,
    0xcf, 0x46, 0xea, 0x38, 0x1c, 0x3d, 0xdd, 0x7f);

// RX: 4d593029-28a2-4a6e-a1f0-3c2d5e8f9b01
static const ble_uuid128_t RX_UUID = BLE_UUID128_INIT(
    0x01, 0x9b, 0x8f, 0x5e, 0x2d, 0x3c, 0xf0, 0xa1,
    0x6e, 0x4a, 0xa2, 0x28, 0x29, 0x30, 0x59, 0x4d);

// TX: d75dc4ca-7b2b-4e9c-8f0a-1d2e3f4a5b6c
static const ble_uuid128_t TX_UUID = BLE_UUID128_INIT(
    0x6c, 0x5b, 0x4a, 0x3f, 0x2e, 0x1d, 0x0a, 0x8f,
    0x9c, 0x4e, 0x2b, 0x7b, 0xca, 0xc4, 0x5d, 0xd7);

typedef struct {
    uint16_t len;
    uint8_t  data[264];
} ble_rx_pkt_t;

static bool     s_ble_inited = false;
static bool     s_synced = false;
static bool     s_want_adv = false;
static bool     s_advertising = false;
static uint8_t  s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_rx_handle = 0;
static uint16_t s_tx_handle = 0;
static bool     s_subscribed = false;
static uint16_t s_mtu = 185;
static int      s_rx_count = 0;
static int      s_tx_count = 0;
static int      s_http_ok = 0;
static int      s_http_fail = 0;
static volatile bool s_disconnect_pending = false;
static ble_rx_pkt_t s_rx_scratch;

static char s_ble_name[40] = "MuseGadget-P40001";
static char s_gw_url[128] = "http://172.20.10.5:8765";
static char s_last_err[128] = "";

static QueueHandle_t s_rx_q = NULL;
static TaskHandle_t  s_relay_task = NULL;

static portMUX_TYPE s_scan_mux = portMUX_INITIALIZER_UNLOCKED;
static muse_ble_scan_dev_t s_scan_devs[MUSE_BLE_SCAN_MAX];
static int s_scan_count = 0;
static volatile bool s_ble_scanning = false;
static uint32_t s_pending_scan_ms = 0;

static int gap_event_cb(struct ble_gap_event *event, void *arg);
static int ble_scan_gap_cb(struct ble_gap_event *event, void *arg);
static void start_ble_disc_now(uint32_t duration_ms);

static void set_last_err(const char *msg)
{
    snprintf(s_last_err, sizeof(s_last_err), "%s", msg ? msg : "");
}

static void start_adv_now(void)
{
    if (!s_synced || !s_want_adv) return;
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) return;
    if (s_advertising) return;

    ble_svc_gap_device_name_set(s_ble_name);

    uint8_t mfg_data[] = { 0xFF, 0xFF, 0x00 };
    struct ble_hs_adv_fields adv = {0};
    adv.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv.uuids128 = (ble_uuid128_t *)&SVC_UUID;
    adv.num_uuids128 = 1;
    adv.uuids128_is_complete = 1;
    adv.mfg_data = mfg_data;
    adv.mfg_data_len = sizeof(mfg_data);

    int rc = ble_gap_adv_set_fields(&adv);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields rc=%d", rc);
        snprintf(s_last_err, sizeof(s_last_err), "adv_set_fields rc=%d", rc);
        return;
    }

    struct ble_hs_adv_fields rsp = {0};
    rsp.name = (uint8_t *)s_ble_name;
    rsp.name_len = strlen(s_ble_name);
    rsp.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_adv_rsp_set_fields rc=%d", rc);
    }

    struct ble_gap_adv_params advp = {0};
    advp.conn_mode = BLE_GAP_CONN_MODE_UND;
    advp.disc_mode = BLE_GAP_DISC_MODE_GEN;
    advp.itvl_min = BLE_GAP_ADV_ITVL_MS(40);
    advp.itvl_max = BLE_GAP_ADV_ITVL_MS(60);

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &advp, gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_start rc=%d", rc);
        snprintf(s_last_err, sizeof(s_last_err), "adv_start rc=%d", rc);
        return;
    }
    s_advertising = true;
    set_last_err("");
    ESP_LOGI(TAG, "Advertising Muse BLE as %s (addr_type=%d)", s_ble_name, s_own_addr_type);
}

static int gatt_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                          struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (attr_handle == s_rx_handle && ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t om_len = OS_MBUF_PKTLEN(ctxt->om);
        if (om_len > 0 && om_len <= sizeof(s_rx_scratch.data) && s_rx_q) {
            uint16_t copied = 0;
            if (ble_hs_mbuf_to_flat(ctxt->om, s_rx_scratch.data, sizeof(s_rx_scratch.data), &copied) == 0) {
                s_rx_scratch.len = copied;
                if (xQueueSend(s_rx_q, &s_rx_scratch, 0) == pdTRUE) {
                    s_rx_count++;
                    ESP_LOGI(TAG, "BLE RX #%d (%u bytes)", s_rx_count, copied);
                } else {
                    ESP_LOGW(TAG, "RX queue full, dropped %u bytes", copied);
                }
            }
        }
        return 0;
    }
    if (attr_handle == s_tx_handle && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        const char *ready = "ready";
        os_mbuf_append(ctxt->om, ready, strlen(ready));
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &RX_UUID.u,
                .access_cb = gatt_access_cb,
                .val_handle = &s_rx_handle,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &TX_UUID.u,
                .access_cb = gatt_access_cb,
                .val_handle = &s_tx_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            { 0 }
        },
    },
    { 0 }
};

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        s_advertising = false;
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            s_subscribed = false;
            s_mtu = 185;
            ESP_LOGI(TAG, "Phone connected (conn_handle=%u)", s_conn_handle);
            ble_att_set_preferred_mtu(256);
            ble_gattc_exchange_mtu(s_conn_handle, NULL, NULL);
        } else {
            ESP_LOGW(TAG, "Connect failed status=%d, restarting adv", event->connect.status);
            start_adv_now();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "Phone disconnected (reason=%d)", event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_subscribed = false;
        s_disconnect_pending = true;
        if (s_want_adv) {
            start_adv_now();
        }
        break;
    case BLE_GAP_EVENT_MTU:
        s_mtu = event->mtu.value;
        ESP_LOGI(TAG, "Negotiated BLE ATT MTU = %u", s_mtu);
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_tx_handle) {
            s_subscribed = event->subscribe.cur_notify != 0;
            ESP_LOGI(TAG, "TX notify subscribed = %d", (int)s_subscribed);
        }
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        s_advertising = false;
        if (s_want_adv) {
            start_adv_now();
        }
        break;
    default:
        break;
    }
    return 0;
}

static void on_ble_sync(void)
{
    int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto rc=%d", rc);
        snprintf(s_last_err, sizeof(s_last_err), "id_infer rc=%d", rc);
        return;
    }
    s_synced = true;
    ESP_LOGI(TAG, "NimBLE synced (addr_type=%d)", s_own_addr_type);
    if (s_want_adv) {
        start_adv_now();
    } else if (s_pending_scan_ms > 0) {
        uint32_t dur = s_pending_scan_ms;
        s_pending_scan_ms = 0;
        start_ble_disc_now(dur);
    }
}

static const char *ble_company_hint(uint16_t cid)
{
    switch (cid) {
    case 0x004C: return "Apple 设备";
    case 0x027D: return "华为设备";
    case 0x038F: return "小米设备";
    case 0x0006: return "Microsoft";
    case 0x0075: return "Samsung";
    case 0x00E0: return "Google";
    case 0x012D: return "Sony";
    default: return NULL;
    }
}

static int ble_scan_gap_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC) {
        const struct ble_gap_disc_desc *d = &event->disc;
        char addr_s[18];
        snprintf(addr_s, sizeof(addr_s), "%02X:%02X:%02X:%02X:%02X:%02X",
                 d->addr.val[5], d->addr.val[4], d->addr.val[3],
                 d->addr.val[2], d->addr.val[1], d->addr.val[0]);

        struct ble_hs_adv_fields fields;
        memset(&fields, 0, sizeof(fields));
        ble_hs_adv_parse_fields(&fields, d->data, d->length_data);

        char name_s[32] = "";
        uint16_t cid = 0;
        if (fields.name && fields.name_len > 0) {
            size_t cp = fields.name_len < sizeof(name_s) - 1 ? fields.name_len : sizeof(name_s) - 1;
            memcpy(name_s, fields.name, cp);
            name_s[cp] = '\0';
        }
        if (fields.mfg_data && fields.mfg_data_len >= 2) {
            cid = (uint16_t)fields.mfg_data[0] | ((uint16_t)fields.mfg_data[1] << 8);
        }
        if (name_s[0] == '\0') {
            const char *hint = ble_company_hint(cid);
            if (hint) {
                snprintf(name_s, sizeof(name_s), "%s", hint);
            } else {
                snprintf(name_s, sizeof(name_s), "BLE-%02X%02X", d->addr.val[1], d->addr.val[0]);
            }
        }

        portENTER_CRITICAL(&s_scan_mux);
        int idx = -1;
        for (int i = 0; i < s_scan_count; i++) {
            if (strcmp(s_scan_devs[i].addr, addr_s) == 0) {
                idx = i;
                break;
            }
        }
        if (idx < 0 && s_scan_count < MUSE_BLE_SCAN_MAX) {
            idx = s_scan_count++;
            snprintf(s_scan_devs[idx].addr, sizeof(s_scan_devs[idx].addr), "%s", addr_s);
            s_scan_devs[idx].name[0] = '\0';
            s_scan_devs[idx].company_id = 0;
        } else if (idx < 0) {
            /* Replace weakest device if new one is stronger */
            int weak = 0;
            for (int i = 1; i < s_scan_count; i++) {
                if (s_scan_devs[i].rssi < s_scan_devs[weak].rssi) weak = i;
            }
            if (d->rssi > s_scan_devs[weak].rssi) {
                idx = weak;
                snprintf(s_scan_devs[idx].addr, sizeof(s_scan_devs[idx].addr), "%s", addr_s);
                s_scan_devs[idx].name[0] = '\0';
            }
        }
        if (idx >= 0) {
            s_scan_devs[idx].rssi = d->rssi;
            if (cid) s_scan_devs[idx].company_id = cid;
            if (fields.name && fields.name_len > 0) {
                snprintf(s_scan_devs[idx].name, sizeof(s_scan_devs[idx].name), "%s", name_s);
            } else if (s_scan_devs[idx].name[0] == '\0') {
                snprintf(s_scan_devs[idx].name, sizeof(s_scan_devs[idx].name), "%s", name_s);
            }
        }
        portEXIT_CRITICAL(&s_scan_mux);
        return 0;
    }
    if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        s_ble_scanning = false;
        ESP_LOGI(TAG, "BLE radar scan done: found %d devices", s_scan_count);
    }
    return 0;
}

static void start_ble_disc_now(uint32_t duration_ms)
{
    if (!s_synced || s_advertising || s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        s_ble_scanning = false;
        return;
    }
    ble_gap_disc_cancel();
    portENTER_CRITICAL(&s_scan_mux);
    s_scan_count = 0;
    portEXIT_CRITICAL(&s_scan_mux);

    struct ble_gap_disc_params dp = {0};
    dp.passive = 0;
    dp.filter_duplicates = 0;
    dp.itvl = BLE_GAP_SCAN_ITVL_MS(60);
    dp.window = BLE_GAP_SCAN_WIN_MS(30);
    int rc = ble_gap_disc(s_own_addr_type, (int32_t)duration_ms, &dp, ble_scan_gap_cb, NULL);
    if (rc == 0) {
        s_ble_scanning = true;
        ESP_LOGI(TAG, "BLE radar scan started (%lums)", (unsigned long)duration_ms);
    } else {
        s_ble_scanning = false;
        ESP_LOGW(TAG, "ble_gap_disc rc=%d", rc);
    }
}

static void on_ble_reset(int reason);
static void nimble_host_task(void *param);

static esp_err_t ensure_nimble_initialized(void)
{
    if (s_ble_inited) return ESP_OK;
    ESP_LOGI(TAG, "Initializing ESP-Hosted C6 BLE controller + NimBLE...");
#if CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE
    esp_err_t err = esp_hosted_bt_controller_init();
    if (err == ESP_OK) {
        err = esp_hosted_bt_controller_enable();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_hosted_bt_controller_enable returned %s (continuing)", esp_err_to_name(err));
        }
    } else {
        ESP_LOGW(TAG, "esp_hosted_bt_controller_init returned %s (older C6 slave already enables BLE; continuing)", esp_err_to_name(err));
    }
#endif
    esp_err_t nerr = nimble_port_init();
    if (nerr != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(nerr));
        snprintf(s_last_err, sizeof(s_last_err), "nimble_init: %s", esp_err_to_name(nerr));
        return nerr;
    }

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc == 0) rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT add_svcs rc=%d", rc);
        snprintf(s_last_err, sizeof(s_last_err), "gatt_add_svcs rc=%d", rc);
        return ESP_FAIL;
    }

    ble_svc_gap_device_name_set(s_ble_name);
    ble_att_set_preferred_mtu(256);
    ble_hs_cfg.sync_cb = on_ble_sync;
    ble_hs_cfg.reset_cb = on_ble_reset;

    nimble_port_freertos_init(nimble_host_task);
    s_ble_inited = true;
    return ESP_OK;
}

static void on_ble_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE reset reason=%d", reason);
    s_synced = false;
    s_advertising = false;
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void send_tx_packets_from_json(const char *json_str)
{
    if (!json_str || !json_str[0]) return;
    cJSON *root = cJSON_Parse(json_str);
    if (!root) return;

    cJSON *pkts = cJSON_GetObjectItem(root, "packets");
    if (cJSON_IsArray(pkts) && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        int n = cJSON_GetArraySize(pkts);
        for (int i = 0; i < n; i++) {
            cJSON *item = cJSON_GetArrayItem(pkts, i);
            if (!cJSON_IsString(item) || !item->valuestring) continue;
            uint8_t raw[512];
            size_t out_len = 0;
            if (mbedtls_base64_decode(raw, sizeof(raw), &out_len,
                                      (const unsigned char *)item->valuestring,
                                      strlen(item->valuestring)) == 0 && out_len > 0) {
                struct os_mbuf *om = ble_hs_mbuf_from_flat(raw, out_len);
                if (om) {
                    int rc = ble_gatts_notify_custom(s_conn_handle, s_tx_handle, om);
                    if (rc == 0) {
                        s_tx_count++;
                    } else {
                        ESP_LOGW(TAG, "notify rc=%d (len=%u)", rc, (unsigned)out_len);
                    }
                }
                vTaskDelay(pdMS_TO_TICKS(18));
            }
        }
    }

    cJSON *disc = cJSON_GetObjectItem(root, "disconnect");
    if (cJSON_IsTrue(disc) && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }

    cJSON *done = cJSON_GetObjectItem(root, "done");
    if (cJSON_IsTrue(done)) {
        ESP_LOGI(TAG, "Muse BLE pairing completed! Stopping advertising shortly...");
        vTaskDelay(pdMS_TO_TICKS(1200));
        s_want_adv = false;
        if (s_advertising) {
            ble_gap_adv_stop();
            s_advertising = false;
        }
    }
    cJSON_Delete(root);
}

static bool http_json_call(const char *path, const char *post_body, char *resp_buf, size_t resp_cap)
{
    char url[220];
    snprintf(url, sizeof(url), "%s%s", s_gw_url, path);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = post_body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = 2500,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;

    if (post_body) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    int body_len = post_body ? (int)strlen(post_body) : 0;
    esp_err_t err = esp_http_client_open(client, body_len);
    if (err != ESP_OK) {
        s_http_fail++;
        snprintf(s_last_err, sizeof(s_last_err), "http_open %s: %s", path, esp_err_to_name(err));
        ESP_LOGW(TAG, "%s", s_last_err);
        esp_http_client_cleanup(client);
        return false;
    }
    if (post_body && body_len > 0) {
        esp_http_client_write(client, post_body, body_len);
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);

    size_t total = 0;
    if (resp_buf && resp_cap > 1) {
        int r;
        while ((r = esp_http_client_read(client, resp_buf + total, resp_cap - 1 - total)) > 0) {
            total += (size_t)r;
            if (total + 1 >= resp_cap) break;
        }
        resp_buf[total] = '\0';
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (status >= 200 && status < 300) {
        s_http_ok++;
        return true;
    }
    s_http_fail++;
    snprintf(s_last_err, sizeof(s_last_err), "http %s status=%d", path, status);
    return false;
}

static void ble_relay_task(void *arg)
{
    (void)arg;
    char *resp = heap_caps_calloc(1, 8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *b64 = heap_caps_calloc(1, 512, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    char *req_json = heap_caps_calloc(1, 768, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp) resp = calloc(1, 8192);
    if (!b64) b64 = calloc(1, 512);
    if (!req_json) req_json = calloc(1, 768);
    ble_rx_pkt_t pkt;

    ESP_LOGI(TAG, "ble_relay_task started -> gw=%s", s_gw_url);
    while (1) {
        if (s_disconnect_pending) {
            s_disconnect_pending = false;
            http_json_call("/api/muse/ble/disconnect", "{}", resp, 512);
        }

        if (xQueueReceive(s_rx_q, &pkt, pdMS_TO_TICKS(100)) == pdTRUE) {
            size_t b64_len = 0;
            if (mbedtls_base64_encode((unsigned char *)b64, 512, &b64_len, pkt.data, pkt.len) == 0) {
                b64[b64_len] = '\0';
                snprintf(req_json, 768, "{\"data\":\"%s\",\"mtu\":%u}", b64, (unsigned)s_mtu);
                if (http_json_call("/api/muse/ble/rx", req_json, resp, 8192)) {
                    send_tx_packets_from_json(resp);
                }
            }
            continue;
        }

        if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE && s_subscribed) {
            if (http_json_call("/api/muse/ble/tx", NULL, resp, 8192)) {
                send_tx_packets_from_json(resp);
            }
        } else if (!s_want_adv) {
            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }
}

esp_err_t muse_ble_relay_start(const char *ble_name, const char *gw_base_url)
{
    if (ble_name && ble_name[0]) {
        snprintf(s_ble_name, sizeof(s_ble_name), "%s", ble_name);
    }
    if (gw_base_url && gw_base_url[0]) {
        snprintf(s_gw_url, sizeof(s_gw_url), "%s", gw_base_url);
    }

    if (!s_rx_q) {
        s_rx_q = xQueueCreate(10, sizeof(ble_rx_pkt_t));
        if (!s_rx_q) {
            set_last_err("rx_q alloc failed");
            return ESP_ERR_NO_MEM;
        }
    }
    if (!s_relay_task) {
        BaseType_t ok = xTaskCreateWithCaps(ble_relay_task, "muse_ble_relay", 6144, NULL, 5, &s_relay_task, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (ok != pdPASS) {
            ok = xTaskCreate(ble_relay_task, "muse_ble_relay", 5120, NULL, 5, &s_relay_task);
        }
        if (ok != pdPASS) {
            set_last_err("relay_task create failed");
            return ESP_ERR_NO_MEM;
        }
    }

    s_want_adv = true;

    if (!s_ble_inited) {
        esp_err_t ierr = ensure_nimble_initialized();
        if (ierr != ESP_OK) return ierr;

        // Wait up to 3s for NimBLE sync & advertising start
        for (int i = 0; i < 30 && !s_advertising; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    } else {
        if (s_ble_scanning) {
            ble_gap_disc_cancel();
            s_ble_scanning = false;
        }
        if (s_advertising) {
            ble_gap_adv_stop();
            s_advertising = false;
        }
        start_adv_now();
    }

    return s_advertising ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t muse_ble_scan_start(uint32_t duration_ms)
{
    if (duration_ms < 1000) duration_ms = 3500;
    if (duration_ms > 10000) duration_ms = 10000;
    if (s_advertising || s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_ble_inited) {
        s_pending_scan_ms = duration_ms;
        esp_err_t err = ensure_nimble_initialized();
        if (err != ESP_OK) {
            s_pending_scan_ms = 0;
            return err;
        }
        s_ble_scanning = true;
        return ESP_OK;
    }
    if (!s_synced) {
        s_pending_scan_ms = duration_ms;
        s_ble_scanning = true;
        return ESP_OK;
    }
    start_ble_disc_now(duration_ms);
    return ESP_OK;
}

void muse_ble_scan_get_results(muse_ble_scan_dev_t *out, int max_n, int *out_count, bool *out_scanning)
{
    portENTER_CRITICAL(&s_scan_mux);
    int n = s_scan_count < max_n ? s_scan_count : max_n;
    if (out && n > 0) {
        memcpy(out, s_scan_devs, (size_t)n * sizeof(muse_ble_scan_dev_t));
    }
    if (out_count) *out_count = n;
    if (out_scanning) *out_scanning = s_ble_scanning;
    portEXIT_CRITICAL(&s_scan_mux);
}

esp_err_t muse_ble_relay_stop(void)
{
    s_want_adv = false;
    if (s_ble_inited && s_advertising) {
        ble_gap_adv_stop();
        s_advertising = false;
    }
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
    return ESP_OK;
}

void muse_ble_relay_get_status(muse_ble_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->initialized = s_ble_inited;
    out->advertising = s_advertising;
    out->connected = (s_conn_handle != BLE_HS_CONN_HANDLE_NONE);
    out->subscribed = s_subscribed;
    out->task_running = (s_relay_task != NULL);
    out->mtu = s_mtu;
    out->rx_count = s_rx_count;
    out->tx_count = s_tx_count;
    out->http_ok = s_http_ok;
    out->http_fail = s_http_fail;
    snprintf(out->ble_name, sizeof(out->ble_name), "%s", s_ble_name);
    snprintf(out->gw_url, sizeof(out->gw_url), "%s", s_gw_url);
    snprintf(out->last_error, sizeof(out->last_error), "%s", s_last_err);
}

#else

esp_err_t muse_ble_relay_start(const char *ble_name, const char *gw_base_url)
{
    (void)ble_name; (void)gw_base_url;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t muse_ble_relay_stop(void)
{
    return ESP_OK;
}

void muse_ble_relay_get_status(muse_ble_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    snprintf(out->last_error, sizeof(out->last_error), "NimBLE disabled in sdkconfig");
}

esp_err_t muse_ble_scan_start(uint32_t duration_ms)
{
    (void)duration_ms;
    return ESP_ERR_NOT_SUPPORTED;
}

void muse_ble_scan_get_results(muse_ble_scan_dev_t *out, int max_n, int *out_count, bool *out_scanning)
{
    (void)out; (void)max_n;
    if (out_count) *out_count = 0;
    if (out_scanning) *out_scanning = false;
}

#endif
