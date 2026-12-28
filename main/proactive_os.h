#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Real-time Windows PC hardware telemetry pushed from PC AI Gateway (1-2Hz) */
typedef struct {
    bool online;
    uint32_t last_rx_ms;
    uint32_t update_seq;
    int cpu_pct;
    int cpu_temp_c;
    int gpu_pct;
    int gpu_temp_c;
    int gpu_vram_used_mb;
    int gpu_vram_total_mb;
    int ram_pct;
    float ram_used_gb;
    float ram_total_gb;
    float net_down_kbps;
    float net_up_kbps;
    int mem_count;
    int watcher_count;
    char gpu_name[40];
    char active_app[48];
} pc_telemetry_t;

typedef enum {
    PROACTIVE_ALERT_INFO = 0,
    PROACTIVE_ALERT_CONFIRM = 1,
    PROACTIVE_ALERT_SECURITY = 2,
} proactive_alert_type_t;

typedef struct {
    bool active;
    uint32_t seq;
    proactive_alert_type_t type;
    char confirm_id[40];
    char title[64];
    char message[256];
} proactive_alert_t;

typedef struct {
    bool guard_enabled;
    bool master_present;
    bool away_triggered;
    uint32_t seated_sec;
    uint32_t away_sec;
    uint32_t stranger_alerts;
    bool pomodoro_active;
    uint32_t pomodoro_total_sec;
    uint32_t pomodoro_rem_sec;
    char last_scene[24];
    char status_note[96];
} proactive_presence_t;

typedef struct {
    void (*set_standby)(bool enable);
    void (*open_pc_dashboard)(bool enable);
} proactive_ui_cb_t;

/**
 * @brief Start ESP32-P4 Proactive OS background worker (presence state machine,
 *        Pomodoro focus timer, and async PC Gateway scene/event HTTP dispatcher).
 */
esp_err_t proactive_os_start(const proactive_ui_cb_t *cbs);

/* Telemetry feed from POST /api/pc/telemetry */
void proactive_os_update_pc_telemetry(const pc_telemetry_t *t);
void proactive_os_get_pc_telemetry(pc_telemetry_t *out);

/* Proactive alert / confirm card from POST /api/proactive/notify */
void proactive_os_push_alert(proactive_alert_type_t type, const char *title,
                             const char *message, const char *confirm_id);
void proactive_os_get_alert(proactive_alert_t *out);
void proactive_os_dismiss_alert(void);
void proactive_os_confirm_alert(bool approved);

/* Visual Presence Guard & Focus Pomodoro controls */
void proactive_os_set_guard(bool enable);
void proactive_os_start_pomodoro(int minutes); /* 0 = stop */
void proactive_os_get_presence(proactive_presence_t *out);

/* Trigger a 4-device Stream Deck Scene Macro on PC Gateway ("work"|"relax"|"goodnight"|"care_msg") */
void proactive_os_trigger_scene(const char *scene_id);

/* Mount a PC Background Watcher directly from the 10.1" screen (e.g. timer / gpu_idle) */
void proactive_os_add_watcher(const char *kind, const char *name, int delay_min);

/* Remote open/close AIDA64 PC Telemetry Dashboard (for Xiaozhi MCP tool #18) */
void proactive_os_request_pc_dashboard(bool enable);

#ifdef __cplusplus
}
#endif
