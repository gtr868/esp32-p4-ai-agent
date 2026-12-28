#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CAM_IMG_WIDTH       800
#define CAM_IMG_HEIGHT      640
#define CAM_FRAME_SIZE      (CAM_IMG_WIDTH * CAM_IMG_HEIGHT * 2) /* RGB565 = 1,024,000 bytes */

typedef struct {
    bool ready;
    bool streaming;
    bool awb_enabled;
    bool ccm_enabled;
    bool flip_180;
    int exposure_level;      /* 0=Dark(48), 1=Auto(80), 2=Bright(120), 3=Max(165) */
    int isp_preset;          /* 0=标准自然, 1=电影通透, 2=夜景降噪, 3=文档锐化 */
    uint32_t fps_x10;        /* Live sensor FPS * 10 (e.g. 500 = 50.0 fps) */
    uint32_t frame_count;    /* Total captured CSI frames */
    uint32_t photo_count;    /* Total JPEG photos taken */
    uint32_t last_jpg_bytes; /* Size of last captured JPEG in bytes */
    uint32_t last_enc_ms;    /* Hardware JPEG encode duration in ms */
    uint16_t wb_r;           /* Current ISP WBG R gain (256 = 1.0x) */
    uint16_t wb_b;           /* Current ISP WBG B gain (256 = 1.0x) */
    char sensor_name[24];
    char last_saved_path[64];
    char note[64];
} camera_status_t;

/**
 * @brief Start OV5647 MIPI-CSI + Hardware ISP + Hardware JPEG camera task on Core 0.
 */
esp_err_t camera_engine_start(void);

/**
 * @brief Thread-safe snapshot of live camera & ISP status.
 */
void camera_engine_get_status(camera_status_t *out);

/**
 * @brief Enable or pause live MIPI-CSI streaming (pauses DMA when Vision Studio is closed).
 */
void camera_engine_set_streaming(bool enable);

/**
 * @brief Zero-copy triple-buffer frame acquisition for LVGL 9 display thread.
 *        Returns pointer to cache-synced 800x640 RGB565 buffer if a newer frame arrived,
 *        or NULL if no new frame since *io_last_seq.
 */
const uint8_t *camera_engine_acquire_display_frame(uint32_t *io_last_seq);

/**
 * @brief Thread-safe RGB565 frame copy into caller-owned PSRAM buffer for ESP-WHO AI inference.
 *        Returns true if a newer frame was copied, false otherwise.
 */
bool camera_engine_copy_frame_rgb565(uint8_t *dst_buf, uint32_t *io_last_seq);

/**
 * @brief Trigger a Hardware JPEG photo capture (async-safe from UI or Web).
 *        If play_sfx is true, triggers a crisp shutter click on the ES8311 speaker.
 */
void camera_engine_request_capture(bool play_sfx);

/**
 * @brief Synchronous capture helper for Web Console (/api/live.jpg) with timeout.
 */
esp_err_t camera_engine_capture_sync(bool play_sfx, uint32_t timeout_ms);

/**
 * @brief Copy the latest Hardware-encoded JPEG photo into caller-allocated buffer.
 *        Caller must free(*out_buf). Returns ESP_ERR_NOT_FOUND if no photo exists yet.
 */
esp_err_t camera_engine_copy_last_jpeg(uint8_t **out_buf, size_t *out_len);

/**
 * @brief Toggle Hardware ISP Auto White Balance (AWB -> WBG loop).
 */
void camera_engine_set_awb(bool enable);

/**
 * @brief Toggle Hardware ISP Vivid Color Correction Matrix (CCM).
 */
void camera_engine_set_ccm(bool enable);

/**
 * @brief Toggle 180-degree software image flip (preserves exact Bayer color!).
 */
void camera_engine_set_flip180(bool enable);

/**
 * @brief Cycle or set OV5647 hardware Auto-Exposure brightness target (0..3).
 */
void camera_engine_set_exposure(int level);

/**
 * @brief Switch ESP32-P4 Hardware ISP Pro preset (BF Denoise + Sharpen + Color):
 *        0=标准自然, 1=电影通透, 2=夜景降噪, 3=文档锐化 (0% CPU overhead!).
 */
void camera_engine_set_isp_preset(int preset);
const char *camera_engine_get_isp_preset_name(int preset);

/**
 * @brief Grab latest live 800x640 RGB565 frame and hardware-encode to JPEG for MJPEG streaming.
 *        Allocates *out_jpg in PSRAM (caller must free).
 */
esp_err_t camera_engine_grab_stream_jpeg(uint8_t **out_jpg, size_t *out_len, uint8_t quality);

/**
 * @brief Shared thread-safe ESP32-P4 Hardware JPEG encoder helper for screen mirroring.
 *        Input buffer must be cache-aligned PSRAM/DMA memory of size w*h*2 (RGB565).
 *        Allocates *out_jpg via heap_caps_malloc(SPIRAM) — caller must free(*out_jpg).
 */
esp_err_t camera_engine_encode_rgb565_to_jpeg(const uint8_t *rgb565, uint32_t w, uint32_t h,
                                              uint8_t quality, uint8_t **out_jpg, size_t *out_len);

#ifdef __cplusplus
}
#endif
