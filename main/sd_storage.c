#include "sd_storage.h"

#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "driver/sdmmc_host.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

static const char *TAG = "SD_CARD";

static portMUX_TYPE s_sd_mux = portMUX_INITIALIZER_UNLOCKED;
static sdmmc_card_t *s_sd_card = NULL;
static sd_pwr_ctrl_handle_t s_ldo_hdl = NULL;

static sd_storage_status_t s_sd = {
    .note = "未检测到 TF 卡",
};

void sd_storage_refresh_stats(void)
{
    bool m = false;
    portENTER_CRITICAL(&s_sd_mux);
    m = s_sd.mounted;
    portEXIT_CRITICAL(&s_sd_mux);
    if (!m) return;

    uint64_t total_b = 0, free_b = 0;
    if (esp_vfs_fat_info(SD_STORAGE_MOUNT_POINT, &total_b, &free_b) == ESP_OK) {
        portENTER_CRITICAL(&s_sd_mux);
        if (total_b > 0) s_sd.capacity_mb = total_b / (1024ULL * 1024ULL);
        s_sd.free_mb = free_b / (1024ULL * 1024ULL);
        portEXIT_CRITICAL(&s_sd_mux);
    }

    int cnt = 0;
    DIR *d = opendir(SD_STORAGE_MOUNT_POINT);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            cnt++;
            if (cnt <= 10) {
                ESP_LOGI(TAG, "  /sdcard/%s (%s)", de->d_name, (de->d_type == DT_DIR) ? "DIR" : "FILE");
            }
        }
        closedir(d);
    }
    portENTER_CRITICAL(&s_sd_mux);
    s_sd.root_entries = cnt;
    portEXIT_CRITICAL(&s_sd_mux);
}

esp_err_t sd_storage_start(void)
{
    ESP_LOGI(TAG, "Mounting onboard TF/SD card (SDMMC 4-bit Slot 0 @ 20MHz) -> %s ...", SD_STORAGE_MOUNT_POINT);

    if (!s_ldo_hdl) {
        sd_pwr_ctrl_ldo_config_t ldo_cfg = { .ldo_chan_id = 4 };
        esp_err_t lerr = sd_pwr_ctrl_new_on_chip_ldo(&ldo_cfg, &s_ldo_hdl);
        if (lerr != ESP_OK) {
            ESP_LOGW(TAG, "LDO4 init warning: %s", esp_err_to_name(lerr));
        }
    }

    const esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 32 * 1024,
    };

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; /* 20MHz: rock-solid alongside ESP32-C6 Wi-Fi SDIO Slot 1 */
    host.pwr_ctrl_handle = s_ldo_hdl;

    const sdmmc_slot_config_t slot_cfg = {
        .cd = SDMMC_SLOT_NO_CD,
        .wp = SDMMC_SLOT_NO_WP,
        .width = 4,
        .flags = 0,
    };

    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_STORAGE_MOUNT_POINT, &host, &slot_cfg, &mount_cfg, &s_sd_card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "TF/SD mount failed: %s", esp_err_to_name(err));
    }

    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_sd_mux);
        memset(&s_sd, 0, sizeof(s_sd));
        snprintf(s_sd.note, sizeof(s_sd.note), "TF卡未插入或非FAT32(%s)", esp_err_to_name(err));
        portEXIT_CRITICAL(&s_sd_mux);
        return err;
    }

    uint64_t cap_mb = 0;
    char cname[16] = "TFCard";
    if (s_sd_card) {
        cap_mb = ((uint64_t)s_sd_card->csd.capacity * (uint64_t)s_sd_card->csd.sector_size) / (1024ULL * 1024ULL);
        if (s_sd_card->cid.name[0] >= 0x20) {
            snprintf(cname, sizeof(cname), "%.5s", s_sd_card->cid.name);
        }
    }

    portENTER_CRITICAL(&s_sd_mux);
    memset(&s_sd, 0, sizeof(s_sd));
    s_sd.mounted = true;
    s_sd.capacity_mb = cap_mb;
    snprintf(s_sd.card_name, sizeof(s_sd.card_name), "%s", cname);
    snprintf(s_sd.note, sizeof(s_sd.note), "TF卡已挂载 /sdcard (%.1fGB)", (double)cap_mb / 1024.0);
    portEXIT_CRITICAL(&s_sd_mux);

    ESP_LOGI(TAG, "==> TF/SD Card MOUNTED at %s! Name=%s Capacity=%llu MB (%.1f GB)",
             SD_STORAGE_MOUNT_POINT, cname, (unsigned long long)cap_mb, (double)cap_mb / 1024.0);
    sd_storage_refresh_stats();
    return ESP_OK;
}

void sd_storage_get_status(sd_storage_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_sd_mux);
    *out = s_sd;
    portEXIT_CRITICAL(&s_sd_mux);
}
