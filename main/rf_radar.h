#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RF_MAX_LTE_CELLS  12
#define RF_LOG_MAX_LEN    640

typedef struct {
    float freq_mhz;
    uint8_t band;
    uint16_t pci;
    char duplex[8];     /* "FDD" or "TDD" */
    uint8_t bw_mhz;
    float rssi_db;
    float snr_db;
    char plmn[12];      /* e.g. "460/00" */
    char carrier[24];   /* e.g. "中国移动" */
    uint32_t tac;
    uint32_t cell_id;
} rf_lte_cell_t;

typedef struct {
    bool usb_connected;
    bool wrong_port_warn;
    bool demo_mode;
    bool scanning;
    uint16_t usb_vid;
    uint16_t usb_pid;
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t update_seq;
    int cell_count;
    rf_lte_cell_t cells[RF_MAX_LTE_CELLS];
    char status_note[160];
    char raw_log[RF_LOG_MAX_LEN];
} rf_lte_status_t;

/**
 * @brief Initialize USB Host CDC-ACM driver on top of existing USB Host bus
 *        to auto-detect ESP32-S3 running NoModem (`cell_scan`).
 */
esp_err_t rf_radar_start(void);

/**
 * @brief Send a NoModem CLI command (e.g. "scan 1", "scan 3", "diag 1850", "selftest")
 *        to the plugged-in ESP32-S3 over USB CDC-ACM.
 */
esp_err_t rf_radar_lte_send_cmd(const char *cmd);

/**
 * @brief Send Ctrl-C (0x03) to immediately abort any ongoing NoModem scan.
 */
esp_err_t rf_radar_lte_stop_scan(void);

/**
 * @brief Load realistic demo 4G LTE cell scan data for preview when ESP32-S3 is not yet plugged in.
 */
void rf_radar_lte_load_demo(void);

/**
 * @brief Clear current LTE cell list and terminal log.
 */
void rf_radar_lte_clear(void);

/**
 * @brief Thread-safe snapshot of NoModem 4G LTE scanner state & parsed cells.
 */
void rf_radar_lte_get_status(rf_lte_status_t *out);

#ifdef __cplusplus
}
#endif
