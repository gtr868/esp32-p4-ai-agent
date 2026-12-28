#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Callbacks from ui_tablet_os back into main.c so all hardware controls,
 * iOS Liquid Glass Control Center actions, modal coordination, theme switching,
 * and brightness sync stay single-source-of-truth.
 */
typedef struct {
    int  (*get_brightness)(void);
    void (*set_brightness)(int pct);
    void (*open_dpp_qr)(void);
    void (*close_all_modals)(void);
    void (*capture_photo_ask)(void);
    void (*apply_dark_theme)(bool dark);
    void (*open_wifi_app)(void);
    void (*open_vision_app)(void);
    void (*open_rf_app)(void);
    void (*open_pc_dash)(void);
    void (*open_scenes_app)(void);
    void (*start_voice_chat)(void);
} ui_tablet_os_cb_t;

/**
 * @brief Build the iOS Liquid Glass 2-Page Control Center (supports both Swipe-UP & Swipe-DOWN),
 *        StandBy Ambient Clock Screensaver, and 3 dedicated Tablet OS Apps:
 *        - 跨端遥控 (Remote Control for PC + Huawei MatePad Pro)
 *        - 离线语音 (ESP-SR WakeNet9 + MultiNet7 16-Command Center)
 *        - 系统智控 (P4 Telemetry + Live lv_chart Waveform + ESP-IDF Diagnostics + Xiaozhi MCP 20 Tools)
 */
void ui_tablet_os_build(lv_obj_t *scr, const ui_tablet_os_cb_t *cbs);

/* iOS Liquid Glass Control Center (from_bottom=true animates upward like iPhone swipe-up) */
void ui_tablet_os_open_cc(bool from_bottom);
void ui_tablet_os_toggle_cc(void);
void ui_tablet_os_close_cc(void);
bool ui_tablet_os_is_cc_open(void);

/* StandBy Ambient Clock Screensaver (OLED-style low-brightness clock) */
void ui_tablet_os_set_standby(bool enable);
bool ui_tablet_os_is_standby(void);

/* Day Pearl-White <-> Night Dark-Glass Theme Toggle */
void ui_tablet_os_set_dark_mode(bool dark);
bool ui_tablet_os_is_dark_mode(void);

/* Dedicated Tablet OS App Modals (with smooth lv_anim open/close & swipe-right back) */
void ui_tablet_os_open_remote(void);
void ui_tablet_os_open_sr(void);
void ui_tablet_os_open_sys(void);
void ui_tablet_os_close_apps(void);
bool ui_tablet_os_any_app_open(void);

/* Called periodically (~350ms-1s) from ui_tick_timer_cb() to refresh open OS overlays & live chart */
void ui_tablet_os_tick(float chip_temp_c, uint32_t ui_fps);

#ifdef __cplusplus
}
#endif
