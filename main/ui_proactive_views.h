#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Build the 3 Jarvis Proactive OS 10.1" views:
 *   1) Full-screen AIDA64 Esports PC Telemetry Sub-Screen (CPU/GPU/RAM Arcs + Live Chart + Net Speed)
 *   2) Stream Deck 4-Device Scene Studio + ESP-WHO Presence Guard + Focus Pomodoro
 *   3) Proactive Watchdog Alert & Confirm-to-Send WeChat Overlay
 */
void ui_proactive_build(lv_obj_t *scr, void (*close_all_modals_cb)(void));

void ui_proactive_open_pc_dash(void);
void ui_proactive_close_pc_dash(void);
bool ui_proactive_is_pc_dash_open(void);

void ui_proactive_open_scenes(void);
void ui_proactive_close_scenes(void);
bool ui_proactive_is_scenes_open(void);

void ui_proactive_close_all(void);
bool ui_proactive_any_open(void);

/* Refresh telemetry gauges, Pomodoro timer, presence status & alert popups (~250ms-1s) */
void ui_proactive_tick(float p4_temp_c, uint32_t p4_fps);

#ifdef __cplusplus
}
#endif
