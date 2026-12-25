#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USB_MSC_MOUNT_POINT "/usb"

typedef struct {
    bool connected;          /* USB Mass Storage device enumerated & SCSI ready */
    bool mounted;            /* FAT filesystem successfully mounted at /usb */
    uint16_t vid;
    uint16_t pid;
    uint32_t sector_size;
    uint64_t capacity_mb;    /* Raw block device size in MB */
    uint64_t free_mb;        /* Free filesystem space in MB (when mounted) */
    int root_entries;        /* Number of entries in /usb root directory */
    char vendor[32];
    char product[32];
    char fs_type[24];        /* "FAT32/FAT", "NTFS/exFAT", "GPT", "UNKNOWN", "" */
    char note[96];           /* Human-readable Chinese status / diagnostic message */
} usb_msc_status_t;

/**
 * @brief Install USB Mass Storage Class (MSC) Host driver and auto-mount task.
 *        Must be called AFTER usb_hid_input_start() (which installs usb_host_install()).
 */
esp_err_t usb_msc_storage_start(void);

/**
 * @brief Thread-safe snapshot of current USB Mass Storage hard drive / flash drive status.
 */
void usb_msc_storage_get_status(usb_msc_status_t *out);

/**
 * @brief Refresh free space & root directory entry count (call after upload/mkdir).
 */
void usb_msc_storage_refresh_stats(void);

#ifdef __cplusplus
}
#endif
