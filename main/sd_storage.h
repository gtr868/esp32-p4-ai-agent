#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SD_STORAGE_MOUNT_POINT "/sdcard"

typedef struct {
    bool mounted;
    uint64_t capacity_mb;
    uint64_t free_mb;
    int root_entries;
    char card_name[16];
    char note[96];
} sd_storage_status_t;

/**
 * @brief Mount onboard TF/SD card (SDMMC 4-bit Slot 0) to /sdcard using Waveshare BSP.
 */
esp_err_t sd_storage_start(void);

/**
 * @brief Thread-safe snapshot of current TF/SD card status.
 */
void sd_storage_get_status(sd_storage_status_t *out);

/**
 * @brief Refresh free space and root entry count after upload/mkdir.
 */
void sd_storage_refresh_stats(void);

#ifdef __cplusplus
}
#endif
