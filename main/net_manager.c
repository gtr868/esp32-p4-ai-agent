#include "net_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "esp_dpp.h"
#include "esp_hosted.h"
#include "esp_eth.h"
#include "esp_mac.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "NET_MGR";

#define NVS_NAMESPACE_NET   "jarvis_net"
#define NVS_KEY_SSID        "wifi_ssid"
#define NVS_KEY_PASS        "wifi_pass"

/* Waveshare ESP32-P4-WIFI6-DEV-KIT IP101GRI RMII PHY pins (standard ESP32-P4 layout) */
#define BOARD_ETH_MDC_GPIO      31
#define BOARD_ETH_MDIO_GPIO     52
#define BOARD_ETH_PHY_RST_GPIO  51
#define BOARD_ETH_PHY_ADDR      ESP_ETH_PHY_ADDR_AUTO
#define BOARD_ETH_RMII_CLK_GPIO 50

static SemaphoreHandle_t s_lock = NULL;
static net_status_t s_status = {0};

static bool s_wifi_inited = false;
static bool s_sntp_inited = false;
static bool s_auto_reconnect = false;
static int s_retry_count = 0;
static int64_t s_next_reconnect_us = 0;
static esp_netif_t *s_wifi_netif = NULL;
static esp_netif_t *s_eth_netif = NULL;
static esp_eth_handle_t s_eth_handle = NULL;

typedef struct {
    bool pending_connect;
    bool pending_scan;
    bool pending_disconnect;
    bool pending_dpp_start;
    bool pending_dpp_stop;
    bool forget_nvs;
    bool save_nvs;
    char ssid[33];
    char pass[65];
} net_cmd_t;

static net_cmd_t s_cmd = {0};

static void lock_state(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock_state(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    lock_state();
    s_status.time_synced = true;
    unlock_state();

    time_t now = 0;
    struct tm ti = {0};
    time(&now);
    localtime_r(&now, &ti);
    char buf[40];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &ti);
    ESP_LOGI(TAG, "SNTP Time Synced (Beijing): %s", buf);
}

static void ensure_sntp_started(void)
{
    if (!s_sntp_inited) {
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
            3,
            ESP_SNTP_SERVER_LIST("ntp.aliyun.com", "ntp.tencent.com", "pool.ntp.org")
        );
        cfg.start = true;
        cfg.sync_cb = sntp_sync_cb;
        if (esp_netif_sntp_init(&cfg) == ESP_OK) {
            s_sntp_inited = true;
            ESP_LOGI(TAG, "SNTP started (ntp.aliyun.com / ntp.tencent.com / pool.ntp.org)");
        }
    } else {
        esp_netif_sntp_start();
    }
}

static esp_err_t nvs_save_wifi(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE_NET, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, NVS_KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, NVS_KEY_PASS, pass ? pass : "");
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static bool nvs_load_wifi(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE_NET, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t s_sz = ssid_len;
    esp_err_t err = nvs_get_str(h, NVS_KEY_SSID, ssid, &s_sz);
    if (err == ESP_OK && pass && pass_len > 0) {
        size_t p_sz = pass_len;
        if (nvs_get_str(h, NVS_KEY_PASS, pass, &p_sz) != ESP_OK) {
            pass[0] = '\0';
        }
    }
    nvs_close(h);
    return (err == ESP_OK && ssid[0] != '\0');
}

static void nvs_erase_wifi(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE_NET, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, NVS_KEY_SSID);
        nvs_erase_key(h, NVS_KEY_PASS);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ==================== Ethernet Events ==================== */

static void eth_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_eth_handle_t handle = *(esp_eth_handle_t *)data;
    uint8_t mac[6] = {0};

    switch (id) {
    case ETHERNET_EVENT_START:
        esp_eth_ioctl(handle, ETH_CMD_G_MAC_ADDR, mac);
        lock_state();
        s_status.eth_state = NET_ETH_LINK_DOWN;
        snprintf(s_status.eth_mac, sizeof(s_status.eth_mac),
                 "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        snprintf(s_status.eth_note, sizeof(s_status.eth_note), "未插网线（就绪）");
        unlock_state();
        ESP_LOGI(TAG, "Ethernet Started (MAC %s) - waiting for RJ45 cable", s_status.eth_mac);
        break;

    case ETHERNET_EVENT_CONNECTED: {
        eth_speed_t speed = ETH_SPEED_100M;
        eth_duplex_t duplex = ETH_DUPLEX_FULL;
        esp_eth_ioctl(handle, ETH_CMD_G_SPEED, &speed);
        esp_eth_ioctl(handle, ETH_CMD_G_DUPLEX_MODE, &duplex);
        uint16_t mbps = (speed == ETH_SPEED_10M) ? 10 : (speed == ETH_SPEED_100M ? 100 : 1000);
        lock_state();
        s_status.eth_state = NET_ETH_LINK_UP;
        s_status.eth_speed_mbps = mbps;
        s_status.eth_full_duplex = (duplex == ETH_DUPLEX_FULL);
        snprintf(s_status.eth_note, sizeof(s_status.eth_note),
                 "%uM %s (获取IP...)", mbps, duplex == ETH_DUPLEX_FULL ? "全双工" : "半双工");
        unlock_state();
        ESP_LOGI(TAG, "Ethernet Link Up: %uMbps %s", mbps, duplex == ETH_DUPLEX_FULL ? "Full" : "Half");
        break;
    }

    case ETHERNET_EVENT_DISCONNECTED:
        lock_state();
        s_status.eth_state = NET_ETH_LINK_DOWN;
        s_status.eth_ip[0] = '\0';
        s_status.eth_speed_mbps = 0;
        snprintf(s_status.eth_note, sizeof(s_status.eth_note), "网线已拔出");
        unlock_state();
        ESP_LOGI(TAG, "Ethernet Link Down");
        break;

    case ETHERNET_EVENT_STOP:
        lock_state();
        s_status.eth_state = NET_ETH_UNINIT;
        s_status.eth_ip[0] = '\0';
        unlock_state();
        break;

    default:
        break;
    }
}

/* ==================== Wi-Fi Events ==================== */

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;

    switch (id) {
    case WIFI_EVENT_STA_START: {
        uint8_t mac[6] = {0};
        esp_wifi_get_mac(WIFI_IF_STA, mac);
        lock_state();
        snprintf(s_status.wifi_mac, sizeof(s_status.wifi_mac),
                 "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        if (s_status.wifi_state == NET_WIFI_INITING) {
            s_status.wifi_state = NET_WIFI_READY;
            snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "ESP32-C6 已就绪");
        }
        unlock_state();
        ESP_LOGI(TAG, "Wi-Fi 6 STA Started (MAC %s)", s_status.wifi_mac);
        break;
    }

    case WIFI_EVENT_STA_CONNECTED: {
        wifi_event_sta_connected_t *ev = (wifi_event_sta_connected_t *)data;
        lock_state();
        size_t len = ev->ssid_len < 32 ? ev->ssid_len : 32;
        memcpy(s_status.wifi_ssid, ev->ssid, len);
        s_status.wifi_ssid[len] = '\0';
        s_status.wifi_state = NET_WIFI_CONNECTING;
        snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "正在获取 IP...");
        unlock_state();
        ESP_LOGI(TAG, "Wi-Fi Associated with AP: %s", s_status.wifi_ssid);
        break;
    }

    case WIFI_EVENT_STA_DISCONNECTED: {
        wifi_event_sta_disconnected_t *ev = (wifi_event_sta_disconnected_t *)data;
        ESP_LOGW(TAG, "Wi-Fi Disconnected (reason=%d)", ev->reason);
        lock_state();
        s_status.wifi_ip[0] = '\0';
        s_status.wifi_rssi = 0;
        if (s_auto_reconnect) {
            s_retry_count++;
            int backoff_ms = (s_retry_count <= 2) ? 1500 : ((s_retry_count <= 5) ? 3500 : 7000);
            s_next_reconnect_us = esp_timer_get_time() + (int64_t)backoff_ms * 1000LL;
            s_status.wifi_state = NET_WIFI_CONNECTING;
            snprintf(s_status.wifi_note, sizeof(s_status.wifi_note),
                     "自动重连 #%d (码%d)...", s_retry_count, ev->reason);
            unlock_state();
        } else {
            s_next_reconnect_us = 0;
            s_status.wifi_state = NET_WIFI_READY;
            snprintf(s_status.wifi_note, sizeof(s_status.wifi_note),
                     "已断开 (码 %d)", ev->reason);
            unlock_state();
        }
        break;
    }

    case WIFI_EVENT_SCAN_DONE: {
        uint16_t ap_num = 0;
        esp_wifi_scan_get_ap_num(&ap_num);
        uint16_t fetch = ap_num > NET_MAX_SCAN_APS ? NET_MAX_SCAN_APS : ap_num;
        wifi_ap_record_t *recs = NULL;
        if (fetch > 0) {
            recs = calloc(fetch, sizeof(wifi_ap_record_t));
            if (recs) {
                esp_wifi_scan_get_ap_records(&fetch, recs);
            } else {
                fetch = 0;
            }
        }

        lock_state();
        s_status.scan_count = 0;
        for (uint16_t i = 0; i < fetch; i++) {
            if (recs[i].ssid[0] == '\0') {
                continue; /* skip hidden blank SSIDs */
            }
            /* Deduplicate by SSID (keep strongest signal since records are sorted by RSSI) */
            bool dup = false;
            for (uint16_t j = 0; j < s_status.scan_count; j++) {
                if (strcmp(s_status.scan_aps[j].ssid, (const char *)recs[i].ssid) == 0) {
                    dup = true;
                    break;
                }
            }
            if (dup) {
                continue;
            }
            net_ap_info_t *dst = &s_status.scan_aps[s_status.scan_count++];
            snprintf(dst->ssid, sizeof(dst->ssid), "%s", (const char *)recs[i].ssid);
            dst->rssi = recs[i].rssi;
            dst->authmode = recs[i].authmode;
            dst->channel = recs[i].primary;
        }
        s_status.scan_in_progress = false;
        s_status.scan_seq++;
        if (s_status.wifi_state == NET_WIFI_SCANNING) {
            s_status.wifi_state = (s_status.wifi_ip[0] != '\0') ? NET_WIFI_CONNECTED : NET_WIFI_READY;
        }
        if (s_status.wifi_state != NET_WIFI_CONNECTED) {
            snprintf(s_status.wifi_note, sizeof(s_status.wifi_note),
                     "发现 %u 个热点", (unsigned)s_status.scan_count);
        }
        unlock_state();

        free(recs);
        ESP_LOGI(TAG, "Wi-Fi Scan Done: %u unique APs (raw=%u)",
                 (unsigned)s_status.scan_count, (unsigned)ap_num);
        break;
    }

#if CONFIG_WIFI_RMT_DPP_SUPPORT
    case WIFI_EVENT_DPP_URI_READY: {
        wifi_event_dpp_uri_ready_t *uri_ev = (wifi_event_dpp_uri_ready_t *)data;
        if (uri_ev && uri_ev->uri_data_len > 0) {
            lock_state();
            size_t n = uri_ev->uri_data_len < (sizeof(s_status.dpp_uri) - 1) ? uri_ev->uri_data_len : (sizeof(s_status.dpp_uri) - 1);
            memcpy(s_status.dpp_uri, uri_ev->uri, n);
            s_status.dpp_uri[n] = '\0';
            s_status.dpp_active = true;
            s_status.dpp_seq++;
            snprintf(s_status.dpp_note, sizeof(s_status.dpp_note), "请用手机 Wi-Fi 扫一扫配网（免输密码）");
            unlock_state();
            ESP_LOGI(TAG, "Wi-Fi DPP QR URI Ready (%u bytes): %s", (unsigned)n, s_status.dpp_uri);
        }
        break;
    }

    case WIFI_EVENT_DPP_CFG_RECVD: {
        wifi_event_dpp_config_received_t *cfg_ev = (wifi_event_dpp_config_received_t *)data;
        if (cfg_ev) {
            char ssid[33] = {0};
            char pass[65] = {0};
            snprintf(ssid, sizeof(ssid), "%.32s", (const char *)cfg_ev->wifi_cfg.sta.ssid);
            snprintf(pass, sizeof(pass), "%.64s", (const char *)cfg_ev->wifi_cfg.sta.password);
            ESP_LOGI(TAG, "Wi-Fi DPP Config Received! SSID='%s' -> saving to NVS & connecting", ssid);
            lock_state();
            s_status.dpp_active = false;
            s_status.dpp_seq++;
            snprintf(s_status.dpp_note, sizeof(s_status.dpp_note), "扫码成功！正在连接 %s...", ssid);
            unlock_state();
            net_manager_connect_wifi(ssid, pass, true);
        }
        break;
    }

    case WIFI_EVENT_DPP_FAILED: {
        wifi_event_dpp_failed_t *fail_ev = (wifi_event_dpp_failed_t *)data;
        ESP_LOGW(TAG, "Wi-Fi DPP Auth failed (reason=%d)", fail_ev ? (int)fail_ev->failure_reason : -1);
        lock_state();
        bool still_on = s_status.dpp_active;
        if (still_on) {
            snprintf(s_status.dpp_note, sizeof(s_status.dpp_note), "等待手机扫码中（如超时可重扫）...");
            s_status.dpp_seq++;
        }
        unlock_state();
        if (still_on) {
            esp_supp_dpp_start_listen();
        }
        break;
    }
#endif

    default:
        break;
    }
}

/* ==================== IP Events ==================== */

static void ip_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;

    if (id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        s_retry_count = 0;
        s_next_reconnect_us = 0;
        /* Keep ESP32-C6 Wi-Fi radio awake (WIFI_PS_NONE) so iPhone hotspot / PC LAN never drops ARP or TCP */
        esp_wifi_set_ps(WIFI_PS_NONE);

        wifi_ap_record_t ap = {0};
        int8_t rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
        }

        lock_state();
        s_status.wifi_state = NET_WIFI_CONNECTED;
        s_status.wifi_rssi = rssi;
        snprintf(s_status.wifi_ip, sizeof(s_status.wifi_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "已连接 (%ddBm)", rssi);
        unlock_state();

        ESP_LOGI(TAG, "Wi-Fi 6 Got IP: %s (GW: " IPSTR ")", s_status.wifi_ip, IP2STR(&ev->ip_info.gw));
        ensure_sntp_started();
    } else if (id == IP_EVENT_ETH_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        lock_state();
        s_status.eth_state = NET_ETH_GOT_IP;
        snprintf(s_status.eth_ip, sizeof(s_status.eth_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        snprintf(s_status.eth_note, sizeof(s_status.eth_note),
                 "%uM %s 已连接", s_status.eth_speed_mbps,
                 s_status.eth_full_duplex ? "全双工" : "半双工");
        unlock_state();

        ESP_LOGI(TAG, "Ethernet Got IP: %s (GW: " IPSTR ")", s_status.eth_ip, IP2STR(&ev->ip_info.gw));
        ensure_sntp_started();
    }
}

/* ==================== Hardware Init Helpers ==================== */

static void init_ethernet_ip101(void)
{
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = BOARD_ETH_PHY_ADDR;
    phy_config.reset_gpio_num = BOARD_ETH_PHY_RST_GPIO;

    eth_esp32_emac_config_t emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac_config.smi_gpio.mdc_num = BOARD_ETH_MDC_GPIO;
    emac_config.smi_gpio.mdio_num = BOARD_ETH_MDIO_GPIO;
    emac_config.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    emac_config.clock_config.rmii.clock_gpio = BOARD_ETH_RMII_CLK_GPIO;

    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_config, &mac_config);
    if (!mac) {
        ESP_LOGE(TAG, "ETH MAC create failed");
        lock_state();
        s_status.eth_state = NET_ETH_FAILED;
        snprintf(s_status.eth_note, sizeof(s_status.eth_note), "EMAC init failed");
        unlock_state();
        return;
    }

    esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_config);
    if (!phy) {
        ESP_LOGE(TAG, "ETH PHY create failed");
        mac->del(mac);
        lock_state();
        s_status.eth_state = NET_ETH_FAILED;
        snprintf(s_status.eth_note, sizeof(s_status.eth_note), "PHY init failed");
        unlock_state();
        return;
    }

    esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_err_t err = esp_eth_driver_install(&eth_cfg, &s_eth_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ETH driver install failed: %s", esp_err_to_name(err));
        mac->del(mac);
        phy->del(phy);
        lock_state();
        s_status.eth_state = NET_ETH_FAILED;
        snprintf(s_status.eth_note, sizeof(s_status.eth_note), "PHY not responding");
        unlock_state();
        return;
    }

    /* Give wired Ethernet higher route priority (120) than Wi-Fi (100) when plugged in */
    esp_netif_inherent_config_t base_cfg = ESP_NETIF_INHERENT_DEFAULT_ETH();
    base_cfg.route_prio = 120;
    esp_netif_config_t netif_cfg = {
        .base = &base_cfg,
        .driver = NULL,
        .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH,
    };
    s_eth_netif = esp_netif_new(&netif_cfg);
    esp_eth_netif_glue_handle_t glue = esp_eth_new_netif_glue(s_eth_handle);
    ESP_ERROR_CHECK(esp_netif_attach(s_eth_netif, glue));

    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, &eth_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, &ip_event_handler, NULL));

    err = esp_eth_start(s_eth_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_eth_start failed: %s", esp_err_to_name(err));
    }
}

static void hosted_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    lock_state();
    if (id == ESP_HOSTED_EVENT_TRANSPORT_UP || id == ESP_HOSTED_EVENT_CP_INIT) {
        s_status.c6_link_up = true;
    } else if (id == ESP_HOSTED_EVENT_TRANSPORT_DOWN || id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE) {
        s_status.c6_link_up = false;
        s_status.c6_recoveries++;
    }
    unlock_state();
    if (id == ESP_HOSTED_EVENT_TRANSPORT_DOWN || id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE) {
        ESP_LOGW(TAG, "ESP-Hosted SDIO transport event id=%ld -> auto-recovery tracking", (long)id);
    }
}

static void init_wifi_hosted_c6(void)
{
    lock_state();
    s_status.wifi_state = NET_WIFI_INITING;
    snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "启动 ESP32-C6...");
    unlock_state();

    s_wifi_netif = esp_netif_create_default_wifi_sta();
    if (!s_wifi_netif) {
        ESP_LOGE(TAG, "Failed to create default Wi-Fi STA netif");
        lock_state();
        s_status.wifi_state = NET_WIFI_FAILED;
        snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "Netif failed");
        unlock_state();
        return;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init (ESP-Hosted C6) failed: %s", esp_err_to_name(err));
        lock_state();
        s_status.wifi_state = NET_WIFI_FAILED;
        snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "C6 Link Err: %s", esp_err_to_name(err));
        unlock_state();
        return;
    }

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &ip_event_handler, NULL));
    esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID, &hosted_event_handler, NULL);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        lock_state();
        s_status.wifi_state = NET_WIFI_FAILED;
        snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "Wi-Fi start err");
        unlock_state();
        return;
    }
    /* Disable modem sleep for ultra-low-latency LAN & iPhone hotspot stability */
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_LOGI(TAG, "Wi-Fi Power-Save disabled (WIFI_PS_NONE) for zero-drop LAN/Hotspot");

    /* Query real ESP32-C6 co-processor firmware version over ESP-Hosted SDIO RPC */
    esp_hosted_coprocessor_fwver_t fw = {0};
    if (esp_hosted_get_coprocessor_fwversion(&fw) == ESP_OK) {
        lock_state();
        snprintf(s_status.c6_fw_ver, sizeof(s_status.c6_fw_ver), "v%lu.%lu.%lu",
                 (unsigned long)fw.major1, (unsigned long)fw.minor1, (unsigned long)fw.patch1);
        s_status.c6_link_up = true;
        unlock_state();
        ESP_LOGI(TAG, "ESP32-C6 Co-processor FW: %s (SDIO 4-bit 40MHz OK)", s_status.c6_fw_ver);
    } else {
        lock_state();
        snprintf(s_status.c6_fw_ver, sizeof(s_status.c6_fw_ver), "SDIO-OK");
        s_status.c6_link_up = true;
        unlock_state();
    }

    s_wifi_inited = true;

    /* Check NVS for saved credentials; auto-connect if available, otherwise do an initial scan */
    char saved_ssid[33] = {0};
    char saved_pass[65] = {0};
    if (nvs_load_wifi(saved_ssid, sizeof(saved_ssid), saved_pass, sizeof(saved_pass))) {
        ESP_LOGI(TAG, "Found saved Wi-Fi credentials in NVS: '%s' -> auto-connecting", saved_ssid);
        net_manager_connect_wifi(saved_ssid, saved_pass, false);
    } else {
        ESP_LOGI(TAG, "No saved Wi-Fi credentials -> running initial AP scan");
        net_manager_request_scan();
    }
}

/* ==================== Background Worker Task (Core 0) ==================== */

static void net_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "=== Stage 2 Dual-Link Network Worker Running (Core %d) ===", xPortGetCoreID());

    /* 1. Start RJ45 Ethernet (IP101 RMII) first - fast, non-blocking even without cable */
    init_ethernet_ip101();

    /* 2. Start ESP32-C6 Wi-Fi 6 via ESP-Hosted SDIO (Slot 1) */
    init_wifi_hosted_c6();

    uint32_t rssi_tick = 0;

    /* Command processing & periodic RSSI refresh loop */
    while (1) {
        net_cmd_t local_cmd = {0};
        bool has_cmd = false;

        lock_state();
        if (s_cmd.pending_disconnect || s_cmd.pending_connect || s_cmd.pending_scan ||
            s_cmd.pending_dpp_start || s_cmd.pending_dpp_stop) {
            local_cmd = s_cmd;
            memset(&s_cmd, 0, sizeof(s_cmd));
            has_cmd = true;
        }
        unlock_state();

        if (has_cmd && s_wifi_inited) {
#if CONFIG_WIFI_RMT_DPP_SUPPORT
            if (local_cmd.pending_dpp_stop) {
                esp_supp_dpp_stop_listen();
                esp_supp_dpp_deinit();
                lock_state();
                s_status.dpp_active = false;
                s_status.dpp_uri[0] = '\0';
                snprintf(s_status.dpp_note, sizeof(s_status.dpp_note), "扫码配网已关闭");
                s_status.dpp_seq++;
                unlock_state();
            }
            if (local_cmd.pending_dpp_start) {
                esp_supp_dpp_stop_listen();
                esp_supp_dpp_deinit();

                char active_ip[24] = {0};
                net_manager_get_active_ip(active_ip, sizeof(active_ip));

                lock_state();
                s_status.dpp_active = true;
                if (active_ip[0]) {
                    snprintf(s_status.dpp_uri, sizeof(s_status.dpp_uri), "http://%s/", active_ip);
                    snprintf(s_status.dpp_note, sizeof(s_status.dpp_note),
                             "手机扫码打开小P配网与智控\nhttp://%s", active_ip);
                } else {
                    s_status.dpp_uri[0] = '\0';
                    snprintf(s_status.dpp_note, sizeof(s_status.dpp_note), "正在检测 Wi-Fi DPP 配网...");
                }
                s_status.dpp_seq++;
                unlock_state();

                esp_err_t derr = esp_supp_dpp_init();
                if (derr == ESP_OK) {
                    derr = esp_supp_dpp_bootstrap_gen("1,6,11", DPP_BOOTSTRAP_QR_CODE, NULL, "P4-Jarvis");
                }
                if (derr == ESP_OK) {
                    derr = esp_supp_dpp_start_listen();
                }
                if (derr != ESP_OK) {
                    ESP_LOGW(TAG, "Wi-Fi DPP unavailable on current C6 FW (%s) — using Smart Web QR fallback", esp_err_to_name(derr));
                    net_manager_get_active_ip(active_ip, sizeof(active_ip));
                    lock_state();
                    s_status.dpp_active = true;
                    if (active_ip[0]) {
                        snprintf(s_status.dpp_uri, sizeof(s_status.dpp_uri), "http://%s/", active_ip);
                        snprintf(s_status.dpp_note, sizeof(s_status.dpp_note),
                                 "手机扫码打开小P配网与智控\nhttp://%s", active_ip);
                    } else {
                        snprintf(s_status.dpp_uri, sizeof(s_status.dpp_uri), "WIFI:T:WPA;S:P4-Jarvis;P:;;");
                        snprintf(s_status.dpp_note, sizeof(s_status.dpp_note),
                                 "尚未连网，点下方【扫描Wi-Fi】连接");
                    }
                    s_status.dpp_seq++;
                    unlock_state();
                }
            }
#endif
            if (local_cmd.pending_disconnect) {
                s_auto_reconnect = false;
                if (local_cmd.forget_nvs) {
                    nvs_erase_wifi();
                }
                esp_wifi_disconnect();
                lock_state();
                s_status.wifi_state = NET_WIFI_READY;
                s_status.wifi_ip[0] = '\0';
                s_status.wifi_ssid[0] = '\0';
                s_status.wifi_rssi = 0;
                snprintf(s_status.wifi_note, sizeof(s_status.wifi_note),
                         local_cmd.forget_nvs ? "已断开并忘记" : "已断开");
                unlock_state();
            }

            if (local_cmd.pending_connect) {
                if (local_cmd.save_nvs) {
                    nvs_save_wifi(local_cmd.ssid, local_cmd.pass);
                }

                wifi_config_t wcfg = {0};
                snprintf((char *)wcfg.sta.ssid, sizeof(wcfg.sta.ssid), "%.31s", local_cmd.ssid);
                snprintf((char *)wcfg.sta.password, sizeof(wcfg.sta.password), "%.63s", local_cmd.pass);
                wcfg.sta.threshold.authmode = (local_cmd.pass[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
                wcfg.sta.pmf_cfg.capable = true;
                wcfg.sta.pmf_cfg.required = false;

                s_auto_reconnect = false;
                esp_wifi_scan_stop();
                esp_wifi_disconnect();
                vTaskDelay(pdMS_TO_TICKS(150));

                s_retry_count = 0;
                s_auto_reconnect = true;

                lock_state();
                snprintf(s_status.wifi_ssid, sizeof(s_status.wifi_ssid), "%s", local_cmd.ssid);
                s_status.wifi_ip[0] = '\0';
                s_status.wifi_state = NET_WIFI_CONNECTING;
                snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "正在连接...");
                unlock_state();

                esp_err_t cerr = esp_wifi_set_config(WIFI_IF_STA, &wcfg);
                if (cerr == ESP_OK) {
                    cerr = esp_wifi_connect();
                }
                if (cerr != ESP_OK) {
                    ESP_LOGE(TAG, "Wi-Fi connect trigger failed: %s", esp_err_to_name(cerr));
                    lock_state();
                    s_status.wifi_state = NET_WIFI_READY;
                    snprintf(s_status.wifi_note, sizeof(s_status.wifi_note),
                             "Connect err: %s", esp_err_to_name(cerr));
                    unlock_state();
                }
            }

            if (local_cmd.pending_scan) {
                wifi_scan_config_t scfg = {
                    .ssid = NULL,
                    .bssid = NULL,
                    .channel = 0,
                    .show_hidden = false,
                    .scan_type = WIFI_SCAN_TYPE_ACTIVE,
                };
                lock_state();
                s_status.scan_in_progress = true;
                if (s_status.wifi_state != NET_WIFI_CONNECTED) {
                    s_status.wifi_state = NET_WIFI_SCANNING;
                    snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "正在扫描 2.4G...");
                }
                unlock_state();

                esp_err_t serr = esp_wifi_scan_start(&scfg, false);
                if (serr != ESP_OK) {
                    ESP_LOGW(TAG, "esp_wifi_scan_start failed: %s", esp_err_to_name(serr));
                    lock_state();
                    s_status.scan_in_progress = false;
                    if (s_status.wifi_state == NET_WIFI_SCANNING) {
                        s_status.wifi_state = NET_WIFI_READY;
                    }
                    unlock_state();
                }
            }
        }

        /* Self-healing Wi-Fi reconnect watchdog (never permanently gives up after transient hotspot drops) */
        if (s_wifi_inited && s_auto_reconnect) {
            int64_t now_us = esp_timer_get_time();
            bool need_reconn = false;
            lock_state();
            if (s_status.wifi_state != NET_WIFI_CONNECTED &&
                s_next_reconnect_us > 0 && now_us >= s_next_reconnect_us &&
                !s_status.scan_in_progress) {
                s_next_reconnect_us = now_us + 8000000LL; /* safety re-arm if connect event stalls */
                need_reconn = true;
            }
            unlock_state();
            if (need_reconn) {
                ESP_LOGI(TAG, "Wi-Fi Watchdog triggering auto-reconnect (attempt #%d)...", s_retry_count);
                esp_wifi_connect();
            }
        }

        /* Refresh Wi-Fi RSSI every 5 seconds when connected */
        rssi_tick++;
        if (s_wifi_inited && (rssi_tick % 50 == 0)) {
            lock_state();
            bool is_conn = (s_status.wifi_state == NET_WIFI_CONNECTED);
            unlock_state();
            if (is_conn) {
                wifi_ap_record_t ap = {0};
                if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                    lock_state();
                    s_status.wifi_rssi = ap.rssi;
                    snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "已连接 (%ddBm)", ap.rssi);
                    unlock_state();
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ==================== Public API ==================== */

esp_err_t net_manager_start(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    /* Set timezone to China Standard Time (Beijing UTC+8) */
    setenv("TZ", "CST-8", 1);
    tzset();

    /* Initialize NVS, TCP/IP stack and default event loop synchronously (<15ms) */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(loop_err);
    }

    lock_state();
    memset(&s_status, 0, sizeof(s_status));
    snprintf(s_status.wifi_note, sizeof(s_status.wifi_note), "启动中...");
    snprintf(s_status.eth_note, sizeof(s_status.eth_note), "启动中...");
    unlock_state();

    BaseType_t ok = xTaskCreatePinnedToCore(
        net_worker_task, "net_mgr", 5120, NULL, 5, NULL, 0);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCoreWithCaps(
            net_worker_task, "net_mgr", 8192, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM);
    }
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void net_manager_get_status(net_status_t *out)
{
    if (!out) {
        return;
    }
    lock_state();
    *out = s_status;
    unlock_state();
}

bool net_manager_get_active_ip(char *buf, size_t buf_len)
{
    if (!buf || buf_len == 0) {
        return false;
    }
    buf[0] = '\0';
    lock_state();
    if (s_status.eth_state == NET_ETH_GOT_IP && s_status.eth_ip[0] != '\0') {
        snprintf(buf, buf_len, "%s", s_status.eth_ip);
        unlock_state();
        return true;
    }
    if (s_status.wifi_state == NET_WIFI_CONNECTED && s_status.wifi_ip[0] != '\0') {
        snprintf(buf, buf_len, "%s", s_status.wifi_ip);
        unlock_state();
        return true;
    }
    unlock_state();
    return false;
}

esp_err_t net_manager_request_scan(void)
{
    lock_state();
    s_cmd.pending_scan = true;
    unlock_state();
    return ESP_OK;
}

esp_err_t net_manager_connect_wifi(const char *ssid, const char *password, bool save_to_nvs)
{
    if (!ssid || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    lock_state();
    s_cmd.pending_connect = true;
    s_cmd.save_nvs = save_to_nvs;
    snprintf(s_cmd.ssid, sizeof(s_cmd.ssid), "%s", ssid);
    if (password) {
        snprintf(s_cmd.pass, sizeof(s_cmd.pass), "%s", password);
    } else {
        s_cmd.pass[0] = '\0';
    }
    unlock_state();
    return ESP_OK;
}

esp_err_t net_manager_disconnect_wifi(bool forget_nvs)
{
    lock_state();
    s_cmd.pending_disconnect = true;
    s_cmd.forget_nvs = forget_nvs;
    unlock_state();
    return ESP_OK;
}

bool net_manager_get_saved_ssid(char *ssid_buf, size_t buf_len)
{
    if (!ssid_buf || buf_len == 0) {
        return false;
    }
    ssid_buf[0] = '\0';
    return nvs_load_wifi(ssid_buf, buf_len, NULL, 0);
}

void net_manager_set_web_running(bool running)
{
    lock_state();
    s_status.web_running = running;
    unlock_state();
}

esp_err_t net_manager_dpp_start(void)
{
    lock_state();
    s_cmd.pending_dpp_start = true;
    unlock_state();
    return ESP_OK;
}

esp_err_t net_manager_dpp_stop(void)
{
    lock_state();
    s_cmd.pending_dpp_stop = true;
    unlock_state();
    return ESP_OK;
}
