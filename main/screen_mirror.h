#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Register the active MIPI-DSI panel handle (used when display is initialized directly).
 */
void screen_mirror_set_panel(esp_lcd_panel_handle_t panel);

/**
 * @brief Initialize ESP32-P4 Hardware-JPEG Screen Mirror (MUSE_MIRROR style) + Cable Serial Listener.
 *        Captures live 1280x800 MIPI-DSI framebuffer -> 640x400 Hardware JPEG (~8ms, ~22KB)
 *        with bidirectional remote virtual touch & keyboard injection.
 */
esp_err_t screen_mirror_start(void);

/**
 * @brief Capture current 10.1" LVGL screen as a crisp 640x400 landscape JPEG in PSRAM.
 *        Caller must free(*out_jpg).
 */
esp_err_t screen_mirror_capture_jpeg(uint8_t **out_jpg, size_t *out_len);

/**
 * @brief Inject remote virtual pointer event from PC Mirror Viewer or Web Console.
 *        action: 0=release, 1=press/move, 2=tap (press 80ms then auto-release)
 */
void screen_mirror_inject_touch(int32_t x, int32_t y, int action);

/**
 * @brief Read active virtual pointer override (returns true if remote mirror pointer is active).
 */
bool screen_mirror_get_touch(int32_t *out_x, int32_t *out_y, bool *out_pressed);

/**
 * @brief Inject / pop virtual ASCII/control key from PC Mirror Viewer.
 */
void screen_mirror_inject_key(char ch);
bool screen_mirror_pop_key(char *out_ch);

#ifdef __cplusplus
}
#endif
