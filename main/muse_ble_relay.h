#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool initialized;
    bool advertising;
    bool connected;
    bool subscribed;
    bool task_running;
    int  mtu;
    int  rx_count;
    int  tx_count;
    int  http_ok;
    int  http_fail;
    char ble_name[40];
    char gw_url[128];
    char last_error[128];
} muse_ble_status_t;

typedef struct {
    char addr[18];
    char name[32];
    int8_t rssi;
    uint16_t company_id;
} muse_ble_scan_dev_t;

#define MUSE_BLE_SCAN_MAX 16

esp_err_t muse_ble_relay_start(const char *ble_name, const char *gw_base_url);
esp_err_t muse_ble_relay_stop(void);
void muse_ble_relay_get_status(muse_ble_status_t *out);

/* Nearby BLE 5.0 radar scan sharing the same ESP32-C6 NimBLE stack */
esp_err_t muse_ble_scan_start(uint32_t duration_ms);
void muse_ble_scan_get_results(muse_ble_scan_dev_t *out, int max_n, int *out_count, bool *out_scanning);

#ifdef __cplusplus
}
#endif
