#include "camera_engine.h"
#include "audio_engine.h"
#include "sd_storage.h"
#include "usb_msc_storage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"

#include "bsp/esp-bsp.h"
#include "esp_sccb_intf.h"
#include "esp_sccb_i2c.h"
#include "esp_cam_sensor.h"
#include "esp_cam_sensor_detect.h"
#include "esp_cam_ctlr.h"
#include "esp_cam_ctlr_csi.h"
#include "driver/isp.h"
#include "driver/isp_bf.h"
#include "driver/isp_sharpen.h"
#include "driver/isp_color.h"
#include "driver/jpeg_encode.h"

static const char *TAG = "CAM_ENG";

#define CAM_TARGET_FORMAT   "MIPI_2lane_24Minput_RAW8_800x640_50fps"
#define CAM_JPG_MAX_BYTES   (256 * 1024)

/* Hardware handles */
static esp_sccb_io_handle_t s_sccb_io = NULL;
static esp_cam_sensor_device_t *s_sensor = NULL;
static esp_cam_ctlr_handle_t s_csi_ctlr = NULL;
static isp_proc_handle_t s_isp_proc = NULL;
static isp_awb_ctlr_t s_awb_ctlr = NULL;
static jpeg_encoder_handle_t s_jpeg_enc = NULL;
static bool s_wbg_ok = false;
static bool s_ccm_ok = false;
static bool s_bf_enabled = false;
static bool s_sharp_enabled = false;
static bool s_color_enabled = false;
static bool s_isp_enabled = false;

/* Triple-buffered 800x640 RGB565 framebuffers in 32MB PSRAM (128B cache-line aligned) */
static uint8_t *s_fb[3] = { NULL, NULL, NULL };
static portMUX_TYPE s_buf_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_write_idx = 0;
static int s_ready_idx = 1;
static int s_disp_idx = 2;
static uint32_t s_frame_seq = 0;
static SemaphoreHandle_t s_frame_sem = NULL;

/* Dedicated Hardware JPEG DMA buffers + saved last photo */
static uint8_t *s_jpeg_in = NULL;
static size_t s_jpeg_in_alloc = 0;
static uint8_t *s_jpeg_out = NULL;
static size_t s_jpeg_out_alloc = 0;
static uint8_t *s_last_jpg = NULL;
static size_t s_last_jpg_len = 0;
static SemaphoreHandle_t s_jpg_lock = NULL;

/* Status & control requests */
static SemaphoreHandle_t s_st_lock = NULL;
static SemaphoreHandle_t s_snap_done_sem = NULL;
static camera_status_t s_st = {
    .ready = false,
    .streaming = false,
    .awb_enabled = true,
    .ccm_enabled = true,
    .flip_180 = false,
    .exposure_level = 1,
    .wb_r = 320,
    .wb_b = 340,
    .sensor_name = "OV5647",
    .note = "正在初始化 OV5647...",
};

static volatile bool s_want_stream = false;
static volatile bool s_want_capture = false;
static volatile bool s_want_capture_sfx = false;
static volatile int s_pending_awb = -1;
static volatile int s_pending_ccm = -1;
static volatile int s_pending_exp = -1;
static volatile int s_pending_isp_preset = -1;
static volatile bool s_flip_180 = false;

static const int s_exp_targets[4] = { 48, 80, 120, 165 };
static const char *s_isp_preset_names[4] = { "标准自然", "电影通透", "夜景降噪", "文档锐化" };

static void lock_st(void)   { if (s_st_lock) xSemaphoreTake(s_st_lock, portMAX_DELAY); }
static void unlock_st(void) { if (s_st_lock) xSemaphoreGive(s_st_lock); }

/* ==================== MIPI-CSI DMA ISR Callbacks (Zero Logging, Zero Locks) ==================== */

static bool IRAM_ATTR csi_on_get_new_trans(esp_cam_ctlr_handle_t handle,
                                           esp_cam_ctlr_trans_t *trans,
                                           void *user_data)
{
    (void)handle;
    (void)user_data;
    portENTER_CRITICAL_ISR(&s_buf_mux);
    trans->buffer = s_fb[s_write_idx];
    trans->buflen = CAM_FRAME_SIZE;
    portEXIT_CRITICAL_ISR(&s_buf_mux);
    return false;
}

static bool IRAM_ATTR csi_on_trans_finished(esp_cam_ctlr_handle_t handle,
                                            esp_cam_ctlr_trans_t *trans,
                                            void *user_data)
{
    (void)handle;
    (void)user_data;
    BaseType_t hp_woken = pdFALSE;
    if (trans->received_size >= CAM_FRAME_SIZE) {
        portENTER_CRITICAL_ISR(&s_buf_mux);
        int tmp = s_ready_idx;
        s_ready_idx = s_write_idx;
        s_write_idx = tmp;
        s_frame_seq++;
        portEXIT_CRITICAL_ISR(&s_buf_mux);

        if (s_frame_sem) {
            xSemaphoreGiveFromISR(s_frame_sem, &hp_woken);
        }
    }
    return hp_woken == pdTRUE;
}

/* ==================== Software 180-deg Flip Helper (Preserves Exact Bayer Color) ==================== */

static void flip_rgb565_180_inplace(uint16_t *px, size_t count)
{
    size_t i = 0, j = count - 1;
    while (i < j) {
        uint16_t t = px[i];
        px[i] = px[j];
        px[j] = t;
        i++;
        j--;
    }
}

/* ==================== Gamma Curve Helper (OV5647 Default Gamma = 0.72) ==================== */

static uint32_t ov5647_gamma_op(uint32_t x)
{
    if (x == 0) return 0;
    if (x >= 256) return 256;
    double norm = (double)x / 256.0;
    uint32_t y = (uint32_t)(pow(norm, 0.72) * 256.0 + 0.5);
    if (y >= 256) y = 255;
    return y;
}

/* ==================== ISP CCM / WBG / Stream Helpers ==================== */

static void apply_isp_ccm(bool vivid)
{
    if (!s_isp_proc || !s_ccm_ok) return;
    /* Balanced natural-vivid CCM blended from OV5647 official calibration */
    esp_isp_ccm_config_t ccm_cfg = {
        .saturation = true,
        .flags.update_once_configured = 1,
    };
    if (vivid) {
        static const float mat_vivid[3][3] = {
            {  1.55f, -0.32f, -0.23f },
            { -0.26f,  1.44f, -0.18f },
            { -0.12f, -0.46f,  1.58f },
        };
        memcpy(ccm_cfg.matrix, mat_vivid, sizeof(mat_vivid));
    } else {
        static const float mat_ident[3][3] = {
            { 1.0f, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f },
        };
        memcpy(ccm_cfg.matrix, mat_ident, sizeof(mat_ident));
    }
    esp_isp_ccm_configure(s_isp_proc, &ccm_cfg);
}

/* Hardware ISP Pro Pipeline: Bilateral Filter Denoise + Edge Sharpen + Color Tone (0% CPU!) */
static void apply_isp_preset(int preset)
{
    if (!s_isp_proc) return;
    if (preset < 0 || preset > 3) preset = 0;

    /* 1. Bilateral Filter (hardware spatial noise reduction) */
    static const uint8_t bf_lvl[4] = { 5, 6, 15, 3 };
    esp_isp_bf_config_t bf_cfg = {
        .padding_mode = ISP_BF_EDGE_PADDING_MODE_SRND_DATA,
        .padding_data = 0,
        .bf_template = {
            { 1, 2, 1 },
            { 2, 4, 2 },
            { 1, 2, 1 },
        },
        .denoising_level = bf_lvl[preset],
        .padding_line_tail_valid_start_pixel = 0,
        .padding_line_tail_valid_end_pixel = 0,
        .flags.update_once_configured = 1,
    };
    if (esp_isp_bf_configure(s_isp_proc, &bf_cfg) == ESP_OK && !s_bf_enabled) {
        if (esp_isp_bf_enable(s_isp_proc) == ESP_OK) s_bf_enabled = true;
    }

    /* 2. Hardware Edge Sharpen (3.5 fixed-point high/mid freq gain) */
    static const uint8_t sh_h_int[4] = { 1, 2, 1, 3 };
    static const uint8_t sh_h_dec[4] = { 12, 0, 0, 8 };
    static const uint8_t sh_m_int[4] = { 1, 1, 0, 2 };
    static const uint8_t sh_m_dec[4] = { 4, 10, 24, 0 };
    esp_isp_sharpen_config_t sh_cfg = {
        .h_freq_coeff = { .decimal = sh_h_dec[preset], .integer = sh_h_int[preset] },
        .m_freq_coeff = { .decimal = sh_m_dec[preset], .integer = sh_m_int[preset] },
        .h_thresh = (preset == 3) ? 16 : 26,
        .l_thresh = (preset == 3) ? 6  : 10,
        .padding_mode = ISP_SHARPEN_EDGE_PADDING_MODE_SRND_DATA,
        .padding_data = 0,
        .sharpen_template = {
            { 1, 2, 1 },
            { 2, 4, 2 },
            { 1, 2, 1 },
        },
        .padding_line_tail_valid_start_pixel = 0,
        .padding_line_tail_valid_end_pixel = 0,
        .flags.update_once_configured = 1,
    };
    if (esp_isp_sharpen_configure(s_isp_proc, &sh_cfg) == ESP_OK && !s_sharp_enabled) {
        if (esp_isp_sharpen_enable(s_isp_proc) == ESP_OK) s_sharp_enabled = true;
    }

    /* 3. Hardware Color (1.7 fixed-point contrast/saturation + brightness) */
    static const uint8_t con_int[4] = { 1, 1, 1, 1 };
    static const uint8_t con_dec[4] = { 4, 20, 14, 42 };
    static const uint8_t sat_int[4] = { 1, 1, 1, 0 };
    static const uint8_t sat_dec[4] = { 8, 44, 4, 108 };
    static const int     br_val[4]  = { 0, 6, 26, 10 };
    esp_isp_color_config_t col_cfg = {
        .color_contrast   = { .decimal = con_dec[preset], .integer = con_int[preset] },
        .color_saturation = { .decimal = sat_dec[preset], .integer = sat_int[preset] },
        .color_hue        = 0,
        .color_brightness = br_val[preset],
        .flags.update_once_configured = 1,
    };
    if (esp_isp_color_configure(s_isp_proc, &col_cfg) == ESP_OK && !s_color_enabled) {
        if (esp_isp_color_enable(s_isp_proc) == ESP_OK) s_color_enabled = true;
    }

    /* Sync CCM & exposure automatically for Night/Vivid presets */
    apply_isp_ccm(preset == 0 || preset == 1);
    if (preset == 2 && s_sensor) {
        int night_ae = s_exp_targets[3];
        esp_cam_sensor_set_para_value(s_sensor, ESP_CAM_SENSOR_EXPOSURE_VAL, &night_ae, sizeof(night_ae));
    } else if (preset == 0 && s_sensor) {
        int auto_ae = s_exp_targets[1];
        esp_cam_sensor_set_para_value(s_sensor, ESP_CAM_SENSOR_EXPOSURE_VAL, &auto_ae, sizeof(auto_ae));
    }

    lock_st();
    s_st.isp_preset = preset;
    s_st.ccm_enabled = (preset == 0 || preset == 1);
    if (preset == 2) s_st.exposure_level = 3;
    else if (preset == 0) s_st.exposure_level = 1;
    snprintf(s_st.note, sizeof(s_st.note), "硬件ISP滤镜: %s (BF+锐化+色彩)", s_isp_preset_names[preset]);
    unlock_st();

    ESP_LOGI(TAG, "Hardware ISP Pro Preset -> [%d] %s (BF=%u)", preset, s_isp_preset_names[preset], bf_lvl[preset]);
}

static void archive_jpeg_to_storage(const uint8_t *jpg, size_t len, uint32_t photo_idx)
{
    if (!jpg || len < 1024) return;
    sd_storage_status_t sd_st;
    sd_storage_get_status(&sd_st);
    usb_msc_status_t usb_st;
    usb_msc_storage_get_status(&usb_st);

    const char *base = NULL;
    if (sd_st.mounted) base = "/sdcard/DCIM";
    else if (usb_st.mounted) base = "/usb/DCIM";
    if (!base) return;

    mkdir(base, 0775);
    time_t now = 0;
    struct tm ti = {0};
    time(&now);
    localtime_r(&now, &ti);

    char path[64];
    if (ti.tm_year + 1900 >= 2024) {
        snprintf(path, sizeof(path), "%s/P4_%04d%02d%02d_%02d%02d%02d.jpg",
                 base, ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                 ti.tm_hour, ti.tm_min, ti.tm_sec);
    } else {
        snprintf(path, sizeof(path), "%s/P4_IMG_%04lu.jpg", base, (unsigned long)photo_idx);
    }

    FILE *fp = fopen(path, "wb");
    if (fp) {
        size_t wr = fwrite(jpg, 1, len, fp);
        fclose(fp);
        if (wr == len) {
            lock_st();
            snprintf(s_st.last_saved_path, sizeof(s_st.last_saved_path), "%s", path);
            unlock_st();
            ESP_LOGI(TAG, "Auto-archived JPEG -> %s (%u bytes)", path, (unsigned)len);
        }
    }
}

static bool s_csi_started = false;

static esp_err_t set_hw_streaming(bool enable)
{
    if (!s_sensor || !s_csi_ctlr) return ESP_ERR_INVALID_STATE;

    lock_st();
    bool currently = s_st.streaming;
    unlock_st();
    if (enable == currently) return ESP_OK;

    if (enable) {
        /* Drain stale semaphore signal */
        if (s_frame_sem) xSemaphoreTake(s_frame_sem, 0);

        /* Keep ISP + CSI Bridge permanently armed once started!
         * On ESP32-P4, calling esp_cam_ctlr_stop() + esp_isp_disable() leaves residual
         * partial-frame state in the ISP/CSI async FIFO and causes an ISR storm
         * ("ISP: fifo overflow") on the very first frame after restart. */
        if (s_isp_proc && !s_isp_enabled) {
            if (esp_isp_enable(s_isp_proc) == ESP_OK) {
                s_isp_enabled = true;
            }
            vTaskDelay(pdMS_TO_TICKS(2));
        }
        if (!s_csi_started) {
            esp_err_t err = esp_cam_ctlr_start(s_csi_ctlr);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "esp_cam_ctlr_start failed: %s", esp_err_to_name(err));
                return err;
            }
            s_csi_started = true;
            vTaskDelay(pdMS_TO_TICKS(2));
        }

        int on = 1;
        esp_err_t err = esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &on);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "OV5647 stream ON failed: %s", esp_err_to_name(err));
            return err;
        }
        lock_st();
        s_st.streaming = true;
        snprintf(s_st.note, sizeof(s_st.note), "实时取景 800x640 (MIPI-CSI)");
        unlock_st();
        ESP_LOGI(TAG, "Camera Stream STARTED (800x640 RGB565)");
    } else {
        /* Wait briefly for an end-of-frame boundary so OV5647 stops cleanly during V-blank */
        if (s_frame_sem) {
            xSemaphoreTake(s_frame_sem, pdMS_TO_TICKS(40));
        }
        int off = 0;
        esp_cam_sensor_ioctl(s_sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &off);
        vTaskDelay(pdMS_TO_TICKS(25));
        /* Sensor is now silent (0 MB/s PSRAM traffic), while ISP+CSI DMA stay cleanly armed */
        lock_st();
        s_st.streaming = false;
        s_st.fps_x10 = 0;
        snprintf(s_st.note, sizeof(s_st.note), "待机休眠（打开视觉页面即启）");
        unlock_st();
        ESP_LOGI(TAG, "Camera Stream PAUSED (0 MB/s PSRAM idle)");
    }
    return ESP_OK;
}

static void run_awb_step(float *cur_r, float *cur_b)
{
    if (!s_awb_ctlr || !s_wbg_ok) return;

    isp_awb_stat_result_t res = {0};
    if (esp_isp_awb_controller_get_oneshot_statistics(s_awb_ctlr, 120, &res) != ESP_OK) {
        return;
    }
    if (res.white_patch_num < 300 || res.sum_r == 0 || res.sum_g == 0 || res.sum_b == 0) {
        return;
    }

    float target_r = (float)res.sum_g / (float)res.sum_r;
    float target_b = (float)res.sum_g / (float)res.sum_b;

    /* Clamp gains to realistic optical range [0.75, 2.30] */
    if (target_r < 0.75f) target_r = 0.75f;
    if (target_r > 2.30f) target_r = 2.30f;
    if (target_b < 0.75f) target_b = 0.75f;
    if (target_b > 2.30f) target_b = 2.30f;

    /* Smooth exponential moving average so WB transitions never flicker */
    *cur_r = (*cur_r) * 0.65f + target_r * 0.35f;
    *cur_b = (*cur_b) * 0.65f + target_b * 0.35f;

    isp_wbg_gain_t gain = {
        .gain_r = (uint32_t)(*cur_r * 256.0f),
        .gain_g = 256,
        .gain_b = (uint32_t)(*cur_b * 256.0f),
    };
    esp_isp_wbg_set_wb_gain(s_isp_proc, gain);

    lock_st();
    s_st.wb_r = (uint16_t)gain.gain_r;
    s_st.wb_b = (uint16_t)gain.gain_b;
    unlock_st();
}

static esp_err_t encode_latest_frame_to_jpeg(bool play_sfx)
{
    if (!s_jpeg_enc || !s_jpeg_in || !s_jpeg_out || !s_last_jpg) {
        return ESP_ERR_INVALID_STATE;
    }

    if (play_sfx) {
        audio_engine_play_shutter();
    }

    /* Snapshot the latest ready RGB565 frame safely without disturbing LVGL */
    int snap_idx = 0;
    portENTER_CRITICAL(&s_buf_mux);
    snap_idx = s_ready_idx;
    portEXIT_CRITICAL(&s_buf_mux);

    uint8_t *src = s_fb[snap_idx];
    esp_cache_msync(src, CAM_FRAME_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    memcpy(s_jpeg_in, src, CAM_FRAME_SIZE);
    if (s_flip_180) {
        flip_rgb565_180_inplace((uint16_t *)s_jpeg_in, CAM_IMG_WIDTH * CAM_IMG_HEIGHT);
    }
    esp_cache_msync(s_jpeg_in, CAM_FRAME_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    jpeg_encode_cfg_t enc_cfg = {
        .width = CAM_IMG_WIDTH,
        .height = CAM_IMG_HEIGHT,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV420,
        .image_quality = 62,
        .pixel_reverse = false,
    };

    uint32_t jpg_size = 0;
    int64_t t0 = esp_timer_get_time();
    if (s_jpg_lock) xSemaphoreTake(s_jpg_lock, portMAX_DELAY);
    esp_err_t err = jpeg_encoder_process(s_jpeg_enc, &enc_cfg,
                                         s_jpeg_in, CAM_FRAME_SIZE,
                                         s_jpeg_out, (uint32_t)s_jpeg_out_alloc,
                                         &jpg_size);
    uint32_t enc_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000ULL);
    if (err != ESP_OK || jpg_size == 0 || jpg_size > CAM_JPG_MAX_BYTES) {
        if (s_jpg_lock) xSemaphoreGive(s_jpg_lock);
        ESP_LOGE(TAG, "Hardware JPEG encode failed: %s (size=%lu)",
                 esp_err_to_name(err), (unsigned long)jpg_size);
        return err != ESP_OK ? err : ESP_FAIL;
    }

    memcpy(s_last_jpg, s_jpeg_out, jpg_size);
    s_last_jpg_len = jpg_size;
    if (s_jpg_lock) xSemaphoreGive(s_jpg_lock);

    lock_st();
    s_st.photo_count++;
    uint32_t cur_photo = s_st.photo_count;
    s_st.last_jpg_bytes = jpg_size;
    s_st.last_enc_ms = enc_ms;
    snprintf(s_st.note, sizeof(s_st.note), "第 %lu 张已保存 (%.1f KB / %lums)",
             (unsigned long)s_st.photo_count,
             (float)jpg_size / 1024.0f,
             (unsigned long)enc_ms);
    unlock_st();

    /* Auto-archive user shutter captures to TF card (/sdcard/DCIM) or USB (/usb/DCIM) */
    if (play_sfx) {
        archive_jpeg_to_storage(s_last_jpg, jpg_size, cur_photo);
    }

    ESP_LOGI(TAG, "Hardware JPEG Captured Photo #%lu: %lu bytes (%.1f KB) in %lu ms",
             (unsigned long)s_st.photo_count, (unsigned long)jpg_size,
             (float)jpg_size / 1024.0f, (unsigned long)enc_ms);
    return ESP_OK;
}

/* ==================== Hardware Initialization Pipeline ==================== */

static esp_err_t init_camera_hardware(void)
{
    /* 1. Allocate 3 aligned 800x640 RGB565 framebuffers in 32MB PSRAM */
    for (int i = 0; i < 3; i++) {
        s_fb[i] = (uint8_t *)heap_caps_aligned_calloc(128, 1, CAM_FRAME_SIZE,
                                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
        if (!s_fb[i]) {
            ESP_LOGE(TAG, "Failed to allocate PSRAM framebuffer %d", i);
            return ESP_ERR_NO_MEM;
        }
    }

    /* 2. Allocate Hardware JPEG Encoder engine + DMA buffers in PSRAM */
    jpeg_encode_memory_alloc_cfg_t in_cfg  = { .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER };
    jpeg_encode_memory_alloc_cfg_t out_cfg = { .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER };
    s_jpeg_in  = (uint8_t *)jpeg_alloc_encoder_mem(CAM_FRAME_SIZE, &in_cfg, &s_jpeg_in_alloc);
    s_jpeg_out = (uint8_t *)jpeg_alloc_encoder_mem(CAM_JPG_MAX_BYTES, &out_cfg, &s_jpeg_out_alloc);
    s_last_jpg = (uint8_t *)heap_caps_calloc(1, CAM_JPG_MAX_BYTES, MALLOC_CAP_SPIRAM);
    if (!s_jpeg_in || !s_jpeg_out || !s_last_jpg) {
        ESP_LOGE(TAG, "Failed to allocate JPEG PSRAM buffers");
        return ESP_ERR_NO_MEM;
    }

    jpeg_encode_engine_cfg_t jpg_eng_cfg = { .timeout_ms = 250 };
    esp_err_t err = jpeg_new_encoder_engine(&jpg_eng_cfg, &s_jpeg_enc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "jpeg_new_encoder_engine failed: %s", esp_err_to_name(err));
        return err;
    }

    /* 3. Reuse already-initialized Waveshare shared I2C bus (SDA=7, SCL=8) to detect OV5647 (0x36) */
    ESP_ERROR_CHECK(bsp_i2c_init());
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();
    if (!i2c_bus) return ESP_FAIL;

    esp_cam_sensor_config_t cam_cfg = {
        .reset_pin = -1,
        .pwdn_pin = -1,
        .xclk_pin = -1,
    };

    for (esp_cam_sensor_detect_fn_t *p = &__esp_cam_sensor_detect_fn_array_start;
         p < &__esp_cam_sensor_detect_fn_array_end; ++p) {
        if (p->port != ESP_CAM_SENSOR_MIPI_CSI) continue;

        sccb_i2c_config_t sccb_cfg = {
            .scl_speed_hz = 100000,
            .device_address = p->sccb_addr,
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        };
        if (sccb_new_i2c_io(i2c_bus, &sccb_cfg, &cam_cfg.sccb_handle) != ESP_OK) {
            continue;
        }
        cam_cfg.sensor_port = p->port;
        s_sensor = (*(p->detect))(&cam_cfg);
        if (s_sensor) {
            s_sccb_io = cam_cfg.sccb_handle;
            ESP_LOGI(TAG, "Detected MIPI-CSI Camera Sensor: %s (I2C 0x%02X)",
                     s_sensor->name ? s_sensor->name : "OV5647", p->sccb_addr);
            break;
        }
        esp_sccb_del_i2c_io(cam_cfg.sccb_handle);
    }

    if (!s_sensor) {
        ESP_LOGE(TAG, "No MIPI-CSI camera detected on I2C bus! Check CSI ribbon cable.");
        return ESP_ERR_NOT_FOUND;
    }

    /* Select 800x640 RAW8 2-lane 50fps format */
    esp_cam_sensor_format_array_t fmt_arr = {0};
    esp_cam_sensor_query_format(s_sensor, &fmt_arr);
    const esp_cam_sensor_format_t *chosen = NULL;
    for (int i = 0; i < (int)fmt_arr.count; i++) {
        ESP_LOGI(TAG, "  Sensor fmt[%d]: %s", i, fmt_arr.format_array[i].name);
        if (strcmp(fmt_arr.format_array[i].name, CAM_TARGET_FORMAT) == 0) {
            chosen = &fmt_arr.format_array[i];
        }
    }
    if (!chosen && fmt_arr.count > 0) {
        chosen = &fmt_arr.format_array[0];
    }
    if (!chosen) {
        ESP_LOGE(TAG, "No supported formats in OV5647 driver");
        return ESP_ERR_NOT_SUPPORTED;
    }

    err = esp_cam_sensor_set_format(s_sensor, chosen);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_cam_sensor_set_format failed: %s", esp_err_to_name(err));
        return err;
    }

    int lane_mbps = (int)(chosen->mipi_info.mipi_clk / 1000000ULL);
    if (lane_mbps <= 0) lane_mbps = 400;
    ESP_LOGI(TAG, "Sensor format active: %s (%ux%u, %u-lane, %d Mbps)",
             chosen->name, (unsigned)chosen->width, (unsigned)chosen->height,
             (unsigned)chosen->mipi_info.lane_num, lane_mbps);

    /* 4. Create MIPI-CSI Controller (Note: LDO3 2500mV is already powered by MIPI-DSI BSP!
     *    On ESP32-P4 rev v3.x, ISP converts RAW8->RGB565 before CSI Bridge DMA, so CSI Bridge
     *    must use RGB565->RGB565 bypass mode.) */
    esp_cam_ctlr_csi_config_t csi_cfg = {
        .ctlr_id = 0,
        .h_res = CAM_IMG_WIDTH,
        .v_res = CAM_IMG_HEIGHT,
        .data_lane_num = chosen->mipi_info.lane_num,
        .lane_bit_rate_mbps = lane_mbps,
        .input_data_color_type = CAM_CTLR_COLOR_RGB565,
        .output_data_color_type = CAM_CTLR_COLOR_RGB565,
        .queue_items = 3,
        .byte_swap_en = false,
        .bk_buffer_dis = 0,
    };
    err = esp_cam_new_csi_ctlr(&csi_cfg, &s_csi_ctlr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_cam_new_csi_ctlr failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_cam_ctlr_evt_cbs_t cbs = {
        .on_get_new_trans = csi_on_get_new_trans,
        .on_trans_finished = csi_on_trans_finished,
    };
    ESP_ERROR_CHECK(esp_cam_ctlr_register_event_callbacks(s_csi_ctlr, &cbs, NULL));
    ESP_ERROR_CHECK(esp_cam_ctlr_enable(s_csi_ctlr));

    /* 5. Create & Enable ESP32-P4 Hardware ISP (RAW8 GBRG -> RGB565 + Demosaic + Gamma + WBG/AWB + CCM) */
    esp_isp_processor_cfg_t isp_cfg = {
        .clk_hz = 160 * 1000 * 1000,
        .clk_src = ISP_CLK_SRC_PLL160,
        .input_data_source = ISP_INPUT_DATA_SOURCE_CSI,
        .input_data_color_type = ISP_COLOR_RAW8,
        .output_data_color_type = ISP_COLOR_RGB565,
        .has_line_start_packet = false,
        .has_line_end_packet = false,
        .h_res = CAM_IMG_WIDTH,
        .v_res = CAM_IMG_HEIGHT,
        .bayer_order = COLOR_RAW_ELEMENT_ORDER_GBRG,
    };
    err = esp_isp_new_processor(&isp_cfg, &s_isp_proc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_isp_new_processor failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_ERROR_CHECK(esp_isp_enable(s_isp_proc));
    s_isp_enabled = true;

    /* Hardware Demosaic */
    esp_isp_demosaic_config_t dm_cfg = {
        .grad_ratio = { .integer = 2, .decimal = 0 },
        .padding_mode = ISP_DEMOSAIC_EDGE_PADDING_MODE_SRND_DATA,
    };
    if (esp_isp_demosaic_configure(s_isp_proc, &dm_cfg) == ESP_OK) {
        esp_isp_demosaic_enable(s_isp_proc);
    }

    /* Hardware Gamma (0.72 cinema curve) */
    isp_gamma_curve_points_t gamma_pts = {0};
    if (esp_isp_gamma_fill_curve_points(ov5647_gamma_op, &gamma_pts) == ESP_OK) {
        esp_isp_gamma_configure(s_isp_proc, COLOR_COMPONENT_R, &gamma_pts);
        esp_isp_gamma_configure(s_isp_proc, COLOR_COMPONENT_G, &gamma_pts);
        esp_isp_gamma_configure(s_isp_proc, COLOR_COMPONENT_B, &gamma_pts);
        esp_isp_gamma_enable(s_isp_proc);
    }

    /* Hardware White Balance Gain (WBG) */
    esp_isp_wbg_config_t wbg_cfg = { .flags.update_once_configured = 1 };
    if (esp_isp_wbg_configure(s_isp_proc, &wbg_cfg) == ESP_OK &&
        esp_isp_wbg_enable(s_isp_proc) == ESP_OK) {
        s_wbg_ok = true;
        isp_wbg_gain_t init_gain = { .gain_r = 320, .gain_g = 256, .gain_b = 340 };
        esp_isp_wbg_set_wb_gain(s_isp_proc, init_gain);
    }

    /* Hardware Auto White Balance (AWB) statistics controller */
    esp_isp_awb_config_t awb_cfg = {
        .sample_point = ISP_AWB_SAMPLE_POINT_0,
        .window = {
            .top_left  = { .x = 80,  .y = 64 },
            .btm_right = { .x = 719, .y = 575 },
        },
        .white_patch = {
            .luminance        = { .min = 24,    .max = 680 },
            .red_green_ratio  = { .min = 0.25f, .max = 3.0f },
            .blue_green_ratio = { .min = 0.25f, .max = 3.0f },
        },
    };
    if (esp_isp_new_awb_controller(s_isp_proc, &awb_cfg, &s_awb_ctlr) == ESP_OK) {
        esp_isp_awb_controller_enable(s_awb_ctlr);
    }

    /* Hardware Color Correction Matrix (CCM) + ISP Pro BF/Sharpen/Color default preset */
    s_ccm_ok = true;
    apply_isp_ccm(true);
    if (esp_isp_ccm_enable(s_isp_proc) != ESP_OK) {
        s_ccm_ok = false;
    }
    apply_isp_preset(0);

    lock_st();
    s_st.ready = true;
    snprintf(s_st.sensor_name, sizeof(s_st.sensor_name), "%s",
             s_sensor->name ? s_sensor->name : "OV5647");
    snprintf(s_st.note, sizeof(s_st.note), "OV5647 + 硬件 ISP 已就绪！");
    unlock_st();

    ESP_LOGI(TAG, "OV5647 + MIPI-CSI + Hardware ISP (Demosaic/Gamma/AWB/CCM) + HW JPEG Ready!");
    return ESP_OK;
}

/* ==================== Core 0 Camera Worker Task ==================== */

static void camera_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "=== Stage 4 Camera Engine Starting (Core %d) ===", xPortGetCoreID());

    if (init_camera_hardware() != ESP_OK) {
        lock_st();
        s_st.ready = false;
        snprintf(s_st.note, sizeof(s_st.note), "摄像头初始化失败，请检查排线");
        unlock_st();
        vTaskDelete(NULL);
        return;
    }

    float cur_wb_r = 1.25f;
    float cur_wb_b = 1.33f;

    /* Startup Hardware Self-Test: warm up ~12 frames so AE/AWB settle, verify live frame + HW JPEG! */
    if (set_hw_streaming(true) == ESP_OK) {
        uint32_t warm_frames = 0;
        int64_t t_start = esp_timer_get_time();
        while (warm_frames < 14 && (esp_timer_get_time() - t_start) < 2000000LL) {
            if (xSemaphoreTake(s_frame_sem, pdMS_TO_TICKS(150)) == pdTRUE) {
                warm_frames++;
                if (warm_frames == 6 || warm_frames == 12) {
                    run_awb_step(&cur_wb_r, &cur_wb_b);
                }
            }
        }
        if (warm_frames > 0) {
            ESP_LOGI(TAG, "Boot Self-Test: Captured %lu live MIPI-CSI frames OK! (AWB R=%.2f B=%.2f)",
                     (unsigned long)warm_frames, cur_wb_r, cur_wb_b);
            encode_latest_frame_to_jpeg(false);
        } else {
            ESP_LOGW(TAG, "Boot Self-Test: No CSI frames arrived within 2s (check CSI ribbon polarity)");
            lock_st();
            snprintf(s_st.note, sizeof(s_st.note), "未收到画面帧，请检查排线方向");
            unlock_st();
        }
        if (!s_want_stream) {
            set_hw_streaming(false);
        }
    }

    uint32_t last_fps_seq = s_frame_seq;
    int64_t last_fps_us = esp_timer_get_time();
    int64_t last_awb_us = last_fps_us;

    while (1) {
        /* 1. Apply runtime ISP / Sensor parameter changes */
        if (s_pending_awb >= 0) {
            bool en = (s_pending_awb != 0);
            s_pending_awb = -1;
            lock_st();
            s_st.awb_enabled = en;
            unlock_st();
            if (!en && s_wbg_ok) {
                cur_wb_r = 1.0f;
                cur_wb_b = 1.0f;
                isp_wbg_gain_t unit = { .gain_r = 256, .gain_g = 256, .gain_b = 256 };
                esp_isp_wbg_set_wb_gain(s_isp_proc, unit);
                lock_st();
                s_st.wb_r = 256;
                s_st.wb_b = 256;
                unlock_st();
            }
            ESP_LOGI(TAG, "ISP AWB -> %s", en ? "ON" : "OFF");
        }

        if (s_pending_ccm >= 0) {
            bool en = (s_pending_ccm != 0);
            s_pending_ccm = -1;
            apply_isp_ccm(en);
            lock_st();
            s_st.ccm_enabled = en;
            unlock_st();
            ESP_LOGI(TAG, "ISP Vivid CCM -> %s", en ? "ON" : "OFF");
        }

        if (s_pending_exp >= 0) {
            int lvl = s_pending_exp;
            s_pending_exp = -1;
            if (lvl < 0) lvl = 0;
            if (lvl > 3) lvl = 3;
            int target = s_exp_targets[lvl];
            if (s_sensor) {
                esp_cam_sensor_set_para_value(s_sensor, ESP_CAM_SENSOR_EXPOSURE_VAL, &target, sizeof(target));
            }
            lock_st();
            s_st.exposure_level = lvl;
            unlock_st();
            ESP_LOGI(TAG, "OV5647 Exposure Target -> level %d (AE=%d)", lvl, target);
        }

        if (s_pending_isp_preset >= 0) {
            int p = s_pending_isp_preset;
            s_pending_isp_preset = -1;
            apply_isp_preset(p);
        }

        /* 2. Honor on-demand streaming toggle */
        bool want = s_want_stream;
        lock_st();
        bool is_streaming = s_st.streaming;
        unlock_st();

        if (want && !is_streaming) {
            set_hw_streaming(true);
            last_fps_seq = s_frame_seq;
            last_fps_us = esp_timer_get_time();
            last_awb_us = last_fps_us;
            is_streaming = true;
        } else if (!want && is_streaming && !s_want_capture) {
            set_hw_streaming(false);
            is_streaming = false;
        }

        /* 3. Handle Photo Capture Request (works both live & from standby!) */
        if (s_want_capture) {
            bool sfx = s_want_capture_sfx;
            s_want_capture = false;
            bool temp_woke = false;

            if (!is_streaming) {
                if (set_hw_streaming(true) == ESP_OK) {
                    temp_woke = true;
                    /* Grab ~4 frames so AE/AWB adapt to current room light */
                    int64_t tw = esp_timer_get_time();
                    int got = 0;
                    while (got < 4 && (esp_timer_get_time() - tw) < 600000LL) {
                        if (xSemaphoreTake(s_frame_sem, pdMS_TO_TICKS(150)) == pdTRUE) {
                            got++;
                        }
                    }
                    if (s_st.awb_enabled) {
                        run_awb_step(&cur_wb_r, &cur_wb_b);
                    }
                }
            }

            /* When capturing from standby, stop CSI+ISP BEFORE the 1MB JPEG memcpy & DMA
             * so PSRAM contention can never trigger an ISP async FIFO overflow! */
            if (temp_woke && !s_want_stream) {
                set_hw_streaming(false);
                temp_woke = false;
            }

            encode_latest_frame_to_jpeg(sfx);

            if (s_snap_done_sem) {
                xSemaphoreGive(s_snap_done_sem);
            }
            continue;
        }

        /* 4. Live streaming maintenance: FPS meter + periodic Hardware AWB */
        if (is_streaming) {
            xSemaphoreTake(s_frame_sem, pdMS_TO_TICKS(60));
            int64_t now_us = esp_timer_get_time();

            if ((now_us - last_fps_us) >= 1000000LL) {
                uint32_t cur_seq = s_frame_seq;
                uint32_t df = cur_seq - last_fps_seq;
                uint32_t dt_ms = (uint32_t)((now_us - last_fps_us) / 1000ULL);
                uint32_t fps_x10 = (dt_ms > 0) ? (df * 10000U) / dt_ms : 0;
                last_fps_seq = cur_seq;
                last_fps_us = now_us;

                lock_st();
                s_st.frame_count = cur_seq;
                s_st.fps_x10 = fps_x10;
                unlock_st();
            }

            if (s_st.awb_enabled && (now_us - last_awb_us) >= 600000LL) {
                last_awb_us = now_us;
                run_awb_step(&cur_wb_r, &cur_wb_b);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(40));
        }
    }
}

/* ==================== Public API ==================== */

esp_err_t camera_engine_start(void)
{
    if (!s_st_lock)       s_st_lock = xSemaphoreCreateMutex();
    if (!s_jpg_lock)      s_jpg_lock = xSemaphoreCreateMutex();
    if (!s_frame_sem)     s_frame_sem = xSemaphoreCreateBinary();
    if (!s_snap_done_sem) s_snap_done_sem = xSemaphoreCreateBinary();
    if (!s_st_lock || !s_jpg_lock || !s_frame_sem || !s_snap_done_sem) {
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(camera_worker_task, "cam_eng", 6144, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(camera_worker_task, "cam_eng", 6144, NULL, 4, NULL, 0);
    }
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void camera_engine_get_status(camera_status_t *out)
{
    if (!out) return;
    lock_st();
    *out = s_st;
    unlock_st();
}

void camera_engine_set_streaming(bool enable)
{
    s_want_stream = enable;
}

const uint8_t *camera_engine_acquire_display_frame(uint32_t *io_last_seq)
{
    if (!io_last_seq || !s_fb[0]) return NULL;

    uint8_t *ret = NULL;
    portENTER_CRITICAL(&s_buf_mux);
    if (s_frame_seq != *io_last_seq) {
        int tmp = s_disp_idx;
        s_disp_idx = s_ready_idx;
        s_ready_idx = tmp;
        *io_last_seq = s_frame_seq;
        ret = s_fb[s_disp_idx];
    }
    portEXIT_CRITICAL(&s_buf_mux);

    if (ret) {
        esp_cache_msync(ret, CAM_FRAME_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
        if (s_flip_180) {
            flip_rgb565_180_inplace((uint16_t *)ret, CAM_IMG_WIDTH * CAM_IMG_HEIGHT);
        }
    }
    return ret;
}

bool camera_engine_copy_frame_rgb565(uint8_t *dst_buf, uint32_t *io_last_seq)
{
    if (!dst_buf || !io_last_seq || !s_fb[0] || !s_st.ready) return false;
    uint8_t *src = NULL;
    portENTER_CRITICAL(&s_buf_mux);
    if (s_frame_seq != *io_last_seq) {
        *io_last_seq = s_frame_seq;
        src = s_fb[s_ready_idx];
    }
    portEXIT_CRITICAL(&s_buf_mux);
    if (!src) return false;

    esp_cache_msync(src, CAM_FRAME_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    memcpy(dst_buf, src, CAM_FRAME_SIZE);
    if (s_flip_180) {
        flip_rgb565_180_inplace((uint16_t *)dst_buf, CAM_IMG_WIDTH * CAM_IMG_HEIGHT);
    }
    return true;
}

void camera_engine_request_capture(bool play_sfx)
{
    s_want_capture_sfx = play_sfx;
    s_want_capture = true;
}

esp_err_t camera_engine_capture_sync(bool play_sfx, uint32_t timeout_ms)
{
    if (!s_st.ready || !s_snap_done_sem) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_snap_done_sem, 0);
    s_want_capture_sfx = play_sfx;
    s_want_capture = true;
    if (xSemaphoreTake(s_snap_done_sem, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
        return ESP_OK;
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t camera_engine_copy_last_jpeg(uint8_t **out_buf, size_t *out_len)
{
    if (!out_buf || !out_len) return ESP_ERR_INVALID_ARG;
    *out_buf = NULL;
    *out_len = 0;

    if (!s_jpg_lock || !s_last_jpg) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_jpg_lock, portMAX_DELAY);
    size_t len = s_last_jpg_len;
    uint8_t *copy = NULL;
    if (len > 0) {
        copy = (uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (copy) {
            memcpy(copy, s_last_jpg, len);
        }
    }
    xSemaphoreGive(s_jpg_lock);

    if (len == 0) return ESP_ERR_NOT_FOUND;
    if (!copy) return ESP_ERR_NO_MEM;
    *out_buf = copy;
    *out_len = len;
    return ESP_OK;
}

void camera_engine_set_awb(bool enable)      { s_pending_awb = enable ? 1 : 0; }
void camera_engine_set_ccm(bool enable)      { s_pending_ccm = enable ? 1 : 0; }
void camera_engine_set_exposure(int level)   { s_pending_exp = level; }
void camera_engine_set_isp_preset(int preset){ s_pending_isp_preset = preset; }

const char *camera_engine_get_isp_preset_name(int preset)
{
    if (preset < 0 || preset > 3) preset = 0;
    return s_isp_preset_names[preset];
}

esp_err_t camera_engine_grab_stream_jpeg(uint8_t **out_jpg, size_t *out_len, uint8_t quality)
{
    if (!out_jpg || !out_len || !s_fb[0] || !s_jpeg_in || !s_st.ready) {
        return ESP_ERR_INVALID_STATE;
    }
    int snap_idx = 0;
    portENTER_CRITICAL(&s_buf_mux);
    snap_idx = s_ready_idx;
    portEXIT_CRITICAL(&s_buf_mux);

    uint8_t *src = s_fb[snap_idx];
    esp_cache_msync(src, CAM_FRAME_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    if (s_jpg_lock) xSemaphoreTake(s_jpg_lock, portMAX_DELAY);
    memcpy(s_jpeg_in, src, CAM_FRAME_SIZE);
    if (s_flip_180) {
        flip_rgb565_180_inplace((uint16_t *)s_jpeg_in, CAM_IMG_WIDTH * CAM_IMG_HEIGHT);
    }
    esp_cache_msync(s_jpeg_in, CAM_FRAME_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    jpeg_encode_cfg_t enc_cfg = {
        .width = CAM_IMG_WIDTH,
        .height = CAM_IMG_HEIGHT,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV420,
        .image_quality = quality ? quality : 52,
        .pixel_reverse = false,
    };
    uint32_t jpg_size = 0;
    esp_err_t err = jpeg_encoder_process(s_jpeg_enc, &enc_cfg,
                                         s_jpeg_in, CAM_FRAME_SIZE,
                                         s_jpeg_out, (uint32_t)s_jpeg_out_alloc,
                                         &jpg_size);
    if (err == ESP_OK && jpg_size > 0 && jpg_size <= s_jpeg_out_alloc) {
        uint8_t *copy = (uint8_t *)heap_caps_malloc(jpg_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (copy) {
            memcpy(copy, s_jpeg_out, jpg_size);
            *out_jpg = copy;
            *out_len = jpg_size;
        } else {
            err = ESP_ERR_NO_MEM;
        }
    } else if (err == ESP_OK) {
        err = ESP_FAIL;
    }
    if (s_jpg_lock) xSemaphoreGive(s_jpg_lock);
    return err;
}

void camera_engine_set_flip180(bool enable)
{
    s_flip_180 = enable;
    lock_st();
    s_st.flip_180 = enable;
    unlock_st();
}

esp_err_t camera_engine_encode_rgb565_to_jpeg(const uint8_t *rgb565, uint32_t w, uint32_t h,
                                              uint8_t quality, uint8_t **out_jpg, size_t *out_len)
{
    if (!rgb565 || !out_jpg || !out_len || !s_jpeg_enc || !s_jpeg_out || s_jpeg_out_alloc == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    *out_jpg = NULL;
    *out_len = 0;

    jpeg_encode_cfg_t enc_cfg = {
        .width = w,
        .height = h,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV420,
        .image_quality = quality ? quality : 68,
        .pixel_reverse = false,
    };

    uint32_t jpg_size = 0;
    if (s_jpg_lock) xSemaphoreTake(s_jpg_lock, portMAX_DELAY);
    esp_err_t err = jpeg_encoder_process(s_jpeg_enc, &enc_cfg,
                                         rgb565, w * h * 2U,
                                         s_jpeg_out, (uint32_t)s_jpeg_out_alloc,
                                         &jpg_size);
    if (err == ESP_OK && jpg_size > 0 && jpg_size <= s_jpeg_out_alloc) {
        uint8_t *copy = heap_caps_malloc(jpg_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!copy) copy = malloc(jpg_size);
        if (copy) {
            memcpy(copy, s_jpeg_out, jpg_size);
            *out_jpg = copy;
            *out_len = jpg_size;
        } else {
            err = ESP_ERR_NO_MEM;
        }
    } else if (err == ESP_OK) {
        err = ESP_FAIL;
    }
    if (s_jpg_lock) xSemaphoreGive(s_jpg_lock);
    return err;
}
