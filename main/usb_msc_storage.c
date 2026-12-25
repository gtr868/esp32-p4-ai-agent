#include "usb_msc_storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"

static const char *TAG = "USB_MSC";

typedef struct {
    bool is_connect;
    uint8_t address;
    msc_host_device_handle_t handle;
} msc_evt_msg_t;

static QueueHandle_t s_msc_queue = NULL;
static portMUX_TYPE s_msc_mux = portMUX_INITIALIZER_UNLOCKED;

static msc_host_device_handle_t s_msc_dev = NULL;
static msc_host_vfs_handle_t s_vfs_hdl = NULL;

static usb_msc_status_t s_status = {
    .note = "未检测到 USB 存储设备",
};

static void copy_wcs_to_ascii(char *dst, size_t dst_sz, const wchar_t *src)
{
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t j = 0;
    for (size_t i = 0; i < MSC_STR_DESC_SIZE && src[i] != 0 && j + 1 < dst_sz; i++) {
        wchar_t wc = src[i];
        dst[j++] = (wc >= 0x20 && wc <= 0x7E) ? (char)wc : ' ';
    }
    dst[j] = '\0';
    while (j > 0 && dst[j - 1] == ' ') {
        dst[--j] = '\0';
    }
}

static void inspect_raw_partition_type(msc_host_device_handle_t dev, char *fs_out, size_t fs_sz)
{
    snprintf(fs_out, fs_sz, "UNKNOWN");
#ifdef MSC_HOST_BDL_API_SUPPORTED
    esp_blockdev_handle_t bdl = NULL;
    if (msc_host_get_blockdev(dev, &bdl) != ESP_OK || !bdl) {
        return;
    }
    uint8_t *sec0 = calloc(1, 4096);
    if (sec0) {
        size_t read_len = bdl->geometry.read_size;
        if (read_len < 512) read_len = 512;
        if (read_len > 4096) read_len = 4096;
        if (bdl->ops && bdl->ops->read && bdl->ops->read(bdl, sec0, read_len, 0, read_len) == ESP_OK) {
            if (memcmp(sec0 + 3, "NTFS", 4) == 0) {
                snprintf(fs_out, fs_sz, "NTFS");
            } else if (memcmp(sec0 + 3, "EXFAT", 5) == 0) {
                snprintf(fs_out, fs_sz, "exFAT");
            } else if (sec0[510] == 0x55 && sec0[511] == 0xAA) {
                uint8_t ptype = sec0[446 + 4];
                if (ptype == 0xEE) {
                    snprintf(fs_out, fs_sz, "GPT");
                } else if (ptype == 0x07) {
                    snprintf(fs_out, fs_sz, "NTFS/exFAT");
                } else if (ptype == 0x0B || ptype == 0x0C) {
                    snprintf(fs_out, fs_sz, "FAT32");
                } else if (ptype == 0x04 || ptype == 0x06 || ptype == 0x0E) {
                    snprintf(fs_out, fs_sz, "FAT16");
                } else if (ptype == 0x83) {
                    snprintf(fs_out, fs_sz, "Linux/ext");
                } else {
                    snprintf(fs_out, fs_sz, "MBR(0x%02X)", ptype);
                }
            }
        }
        free(sec0);
    }
    msc_host_release_blockdev(bdl);
#else
    (void)dev;
#endif
}

static void refresh_mounted_stats_locked_safe(void)
{
    uint64_t total_b = 0, free_b = 0;
    if (esp_vfs_fat_info(USB_MSC_MOUNT_POINT, &total_b, &free_b) == ESP_OK) {
        portENTER_CRITICAL(&s_msc_mux);
        if (total_b > 0) {
            s_status.capacity_mb = total_b / (1024ULL * 1024ULL);
        }
        s_status.free_mb = free_b / (1024ULL * 1024ULL);
        portEXIT_CRITICAL(&s_msc_mux);
    }

    int cnt = 0;
    DIR *d = opendir(USB_MSC_MOUNT_POINT);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            cnt++;
            if (cnt <= 10) {
                ESP_LOGI(TAG, "  /usb/%s (%s)", de->d_name, (de->d_type == DT_DIR) ? "DIR" : "FILE");
            }
        }
        closedir(d);
    }
    portENTER_CRITICAL(&s_msc_mux);
    s_status.root_entries = cnt;
    portEXIT_CRITICAL(&s_msc_mux);
}

void usb_msc_storage_refresh_stats(void)
{
    bool is_mounted = false;
    portENTER_CRITICAL(&s_msc_mux);
    is_mounted = s_status.mounted;
    portEXIT_CRITICAL(&s_msc_mux);
    if (is_mounted) {
        refresh_mounted_stats_locked_safe();
    }
}

static void msc_event_cb(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    if (!event || !s_msc_queue) return;

    msc_evt_msg_t msg = {0};
    if (event->event == MSC_DEVICE_CONNECTED) {
        msg.is_connect = true;
        msg.address = event->device.address;
        xQueueSend(s_msc_queue, &msg, 0);
    } else if (event->event == MSC_DEVICE_DISCONNECTED) {
        msg.is_connect = false;
        msg.handle = event->device.handle;
        xQueueSend(s_msc_queue, &msg, 0);
    }
}

static void usb_msc_task(void *arg)
{
    (void)arg;
    msc_evt_msg_t msg;

    while (1) {
        if (xQueueReceive(s_msc_queue, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        if (msg.is_connect) {
            if (s_msc_dev != NULL) {
                ESP_LOGW(TAG, "MSC device already installed; ignoring new addr=%u", msg.address);
                continue;
            }
            ESP_LOGI(TAG, "USB Mass Storage connected at addr=%u, initializing SCSI...", msg.address);
            /* Give 2.5" HDD / SSD enclosure a brief spin-up window */
            vTaskDelay(pdMS_TO_TICKS(350));

            esp_err_t err = ESP_FAIL;
            for (int attempt = 0; attempt < 3; attempt++) {
                err = msc_host_install_device(msg.address, &s_msc_dev);
                if (err == ESP_OK) break;
                ESP_LOGW(TAG, "msc_host_install_device attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            if (err != ESP_OK || !s_msc_dev) {
                portENTER_CRITICAL(&s_msc_mux);
                memset(&s_status, 0, sizeof(s_status));
                snprintf(s_status.note, sizeof(s_status.note), "USB硬盘初始化失败(%s)", esp_err_to_name(err));
                portEXIT_CRITICAL(&s_msc_mux);
                continue;
            }

            msc_host_device_info_t info = {0};
            msc_host_get_device_info(s_msc_dev, &info);

            char vendor[32] = {0}, product[32] = {0};
            copy_wcs_to_ascii(vendor, sizeof(vendor), info.iManufacturer);
            copy_wcs_to_ascii(product, sizeof(product), info.iProduct);
            if (!vendor[0]) snprintf(vendor, sizeof(vendor), "USB");
            if (!product[0]) snprintf(product, sizeof(product), "Disk");

            uint64_t cap_mb = ((uint64_t)info.sector_count * (uint64_t)info.sector_size) / (1024ULL * 1024ULL);
            ESP_LOGI(TAG, "==> USB Disk Ready: %s %s (VID=0x%04X PID=0x%04X) | %llu MB (%.1f GB) | sector=%lu",
                     vendor, product, info.idVendor, info.idProduct,
                     (unsigned long long)cap_mb, (double)cap_mb / 1024.0, (unsigned long)info.sector_size);

            portENTER_CRITICAL(&s_msc_mux);
            memset(&s_status, 0, sizeof(s_status));
            s_status.connected = true;
            s_status.mounted = false;
            s_status.vid = info.idVendor;
            s_status.pid = info.idProduct;
            s_status.sector_size = info.sector_size;
            s_status.capacity_mb = cap_mb;
            snprintf(s_status.vendor, sizeof(s_status.vendor), "%s", vendor);
            snprintf(s_status.product, sizeof(s_status.product), "%s", product);
            snprintf(s_status.note, sizeof(s_status.note), "已识别 %s %s (%.1fGB)，正在挂载...",
                     vendor, product, (double)cap_mb / 1024.0);
            portEXIT_CRITICAL(&s_msc_mux);

            /* Mount FAT filesystem at /usb (NEVER format user's disk!) */
            const esp_vfs_fat_mount_config_t mount_cfg = {
                .format_if_mount_failed = false,
                .max_files = 6,
                .allocation_unit_size = 4096,
            };
            err = msc_host_vfs_register(s_msc_dev, USB_MSC_MOUNT_POINT, &mount_cfg, &s_vfs_hdl);
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "==> USB Disk MOUNTED at %s!", USB_MSC_MOUNT_POINT);
                portENTER_CRITICAL(&s_msc_mux);
                s_status.mounted = true;
                snprintf(s_status.fs_type, sizeof(s_status.fs_type), "FAT");
                snprintf(s_status.note, sizeof(s_status.note), "硬盘已挂载 /usb (%.1fGB)",
                         (double)cap_mb / 1024.0);
                portEXIT_CRITICAL(&s_msc_mux);
                refresh_mounted_stats_locked_safe();
            } else {
                char fs_guess[24] = {0};
                inspect_raw_partition_type(s_msc_dev, fs_guess, sizeof(fs_guess));
                ESP_LOGW(TAG, "USB Disk mount failed (%s) — detected partition/FS: %s",
                         esp_err_to_name(err), fs_guess);
                portENTER_CRITICAL(&s_msc_mux);
                s_status.mounted = false;
                snprintf(s_status.fs_type, sizeof(s_status.fs_type), "%s", fs_guess);
                snprintf(s_status.note, sizeof(s_status.note),
                         "硬盘已连通(%.1fGB, %s)，需 FAT32 分区才可读写",
                         (double)cap_mb / 1024.0, fs_guess);
                portEXIT_CRITICAL(&s_msc_mux);
            }
        } else {
            ESP_LOGI(TAG, "USB Mass Storage disconnected, cleaning up...");
            if (s_vfs_hdl) {
                msc_host_vfs_unregister(s_vfs_hdl);
                s_vfs_hdl = NULL;
            }
            if (s_msc_dev) {
                msc_host_uninstall_device(s_msc_dev);
                s_msc_dev = NULL;
            }
            portENTER_CRITICAL(&s_msc_mux);
            memset(&s_status, 0, sizeof(s_status));
            snprintf(s_status.note, sizeof(s_status.note), "USB 存储设备已拔出");
            portEXIT_CRITICAL(&s_msc_mux);
        }
    }
}

esp_err_t usb_msc_storage_start(void)
{
    if (s_msc_queue) return ESP_OK;

    s_msc_queue = xQueueCreate(8, sizeof(msc_evt_msg_t));
    if (!s_msc_queue) return ESP_ERR_NO_MEM;

    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(usb_msc_task, "usb_msc", 6144, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        xTaskCreatePinnedToCore(usb_msc_task, "usb_msc", 4096, NULL, 5, NULL, 0);
    }

    const msc_host_driver_config_t msc_cfg = {
        .create_backround_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .core_id = 0,
        .callback = msc_event_cb,
        .callback_arg = NULL,
    };
    esp_err_t err = msc_host_install(&msc_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "msc_host_install failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "USB Mass Storage (HDD/U-Disk) Host Driver Ready! Mount point: %s", USB_MSC_MOUNT_POINT);
    return ESP_OK;
}

void usb_msc_storage_get_status(usb_msc_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_msc_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_msc_mux);
}
