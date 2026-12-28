#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NET_MAX_SCAN_APS 24

typedef enum {
    NET_WIFI_UNINIT = 0,
    NET_WIFI_INITING,
    NET_WIFI_READY,
    NET_WIFI_SCANNING,
    NET_WIFI_CONNECTING,
    NET_WIFI_CONNECTED,
    NET_WIFI_FAILED,
} net_wifi_state_t;

typedef enum {
    NET_ETH_UNINIT = 0,
    NET_ETH_LINK_DOWN,
    NET_ETH_LINK_UP,
    NET_ETH_GOT_IP,
    NET_ETH_FAILED,
} net_eth_state_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t authmode;
    uint8_t channel;
} net_ap_info_t;

typedef struct {
    net_wifi_state_t wifi_state;
    char wifi_ssid[33];
    char wifi_ip[16];
    char wifi_mac[18];
    int8_t wifi_rssi;
    char wifi_note[64];

    net_eth_state_t eth_state;
    char eth_ip[16];
    char eth_mac[18];
    uint16_t eth_speed_mbps;
    bool eth_full_duplex;
    char eth_note[64];

    bool time_synced;
    bool web_running;

    /* ESP-Hosted Co-processor (ESP32-C6 over SDIO 40MHz) telemetry */
    char c6_fw_ver[24];
    bool c6_link_up;
    uint16_t c6_recoveries;

    /* Wi-Fi Easy Connect (DPP QR Onboarding) */
    bool dpp_active;
    uint32_t dpp_seq;
    char dpp_uri[256];
    char dpp_note[96];

    /* Scan cache */
    uint32_t scan_seq;
    bool scan_in_progress;
    uint16_t scan_count;
    net_ap_info_t scan_aps[NET_MAX_SCAN_APS];
} net_status_t;

/**
 * @brief Start background dual-link network initialization (ETH + ESP32-C6 Wi-Fi 6 + SNTP).
 *        Non-blocking: spawns a dedicated task on Core 0 so LVGL UI stays silky smooth.
 */
esp_err_t net_manager_start(void);

/**
 * @brief Thread-safe snapshot of current Wi-Fi, Ethernet, SNTP, and scan results.
 */
void net_manager_get_status(net_status_t *out);

/**
 * @brief Get the best currently active IPv4 address (ETH preferred if connected, else Wi-Fi).
 * @return true if an active IP is available, false if offline.
 */
bool net_manager_get_active_ip(char *buf, size_t buf_len);

/**
 * @brief Trigger an asynchronous Wi-Fi 2.4GHz AP scan. Results appear in net_status_t.scan_aps.
 */
esp_err_t net_manager_request_scan(void);

/**
 * @brief Connect to a Wi-Fi AP asynchronously (and optionally persist credentials to NVS).
 */
esp_err_t net_manager_connect_wifi(const char *ssid, const char *password, bool save_to_nvs);

/**
 * @brief Disconnect current Wi-Fi session (and optionally erase saved credentials).
 */
esp_err_t net_manager_disconnect_wifi(bool forget_nvs);

/**
 * @brief Load saved Wi-Fi SSID from NVS (if any) for UI pre-fill.
 */
bool net_manager_get_saved_ssid(char *ssid_buf, size_t buf_len);

/**
 * @brief Notify network manager that HTTP Web Portal is active.
 */
void net_manager_set_web_running(bool running);

/**
 * @brief Start or stop Wi-Fi Easy Connect (DPP) Enrollee QR code onboarding.
 */
esp_err_t net_manager_dpp_start(void);
esp_err_t net_manager_dpp_stop(void);

#ifdef __cplusplus
}
#endif
