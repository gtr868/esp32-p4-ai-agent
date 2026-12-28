#include "proactive_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "ai_brain.h"
#include "audio_engine.h"
#include "camera_engine.h"
#include "face_who.h"

static const char *TAG = "PROACTIVE_OS";

typedef struct {
    char path[96];
    char body[256];
} gw_post_job_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static proactive_ui_cb_t s_ui_cb = {0};
static QueueHandle_t s_job_q = NULL;

static pc_telemetry_t s_pc = {
    .gpu_name = "等待电脑网关推送",
    .active_app = "未连接",
};
static proactive_alert_t s_alert = {0};
static proactive_presence_t s_pres = {
    .guard_enabled = false,
    .status_note = "存在感知待机（可在【场景流台】开启）",
};

static bool extract_gateway_base_url(char *out_base, size_t sz)
{
    ai_config_t cfg;
    ai_brain_get_config(&cfg);
    const char *u = cfg.chat_url;
    if (!u || strncmp(u, "http://", 7) != 0) return false;
    const char *host_start = u + 7;
    const char *slash = strchr(host_start, '/');
    size_t len = slash ? (size_t)(slash - u) : strlen(u);
    if (len < 10 || len + 1 >= sz) return false;
    memcpy(out_base, u, len);
    out_base[len] = '\0';
    return true;
}

static void enqueue_gw_post(const char *path, const char *json_body)
{
    if (!s_job_q || !path) return;
    gw_post_job_t job;
    memset(&job, 0, sizeof(job));
    snprintf(job.path, sizeof(job.path), "%s", path);
    if (json_body) snprintf(job.body, sizeof(job.body), "%s", json_body);
    xQueueSend(s_job_q, &job, 0);
}

static void execute_gw_post(const gw_post_job_t *job)
{
    char base[96] = {0};
    if (!extract_gateway_base_url(base, sizeof(base))) {
        ESP_LOGW(TAG, "No local PC Gateway URL configured in ai_config.chat_url");
        return;
    }
    char full_url[200];
    snprintf(full_url, sizeof(full_url), "%s%s", base, job->path);

    esp_http_client_config_t hcfg = {
        .url = full_url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 5000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) return;

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, job->body, (int)strlen(job->body));
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int code = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "POST %s -> HTTP %d", full_url, code);
    } else {
        ESP_LOGW(TAG, "POST %s failed: %s", full_url, esp_err_to_name(err));
    }
    esp_http_client_cleanup(client);
}

static void proactive_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Jarvis Proactive OS Worker started on Core %d", xPortGetCoreID());

    int64_t last_tick_us = esp_timer_get_time();
    int64_t last_stranger_snap_us = 0;
    int64_t last_sit_alert_sec = 0;

    while (1) {
        /* 1. Drain any pending async HTTP notifications / Scene triggers to PC Gateway */
        gw_post_job_t job;
        while (s_job_q && xQueueReceive(s_job_q, &job, pdMS_TO_TICKS(200)) == pdTRUE) {
            execute_gw_post(&job);
        }

        /* 2. Exact 1-second state machine tick */
        int64_t now_us = esp_timer_get_time();
        if ((now_us - last_tick_us) < 1000000LL) continue;
        last_tick_us = now_us;
        uint32_t now_ms = (uint32_t)(now_us / 1000ULL);

        /* Mark PC telemetry stale after 8s silence */
        portENTER_CRITICAL(&s_mux);
        if (s_pc.online && (now_ms - s_pc.last_rx_ms) > 8000U) {
            s_pc.online = false;
        }
        bool guard_on = s_pres.guard_enabled;
        bool pomo_on  = s_pres.pomodoro_active;
        portEXIT_CRITICAL(&s_mux);

        /* 3. Focus Pomodoro countdown */
        if (pomo_on) {
            bool finished = false;
            portENTER_CRITICAL(&s_mux);
            if (s_pres.pomodoro_rem_sec > 0) {
                s_pres.pomodoro_rem_sec--;
                if (s_pres.pomodoro_rem_sec == 0) {
                    s_pres.pomodoro_active = false;
                    finished = true;
                }
            }
            portEXIT_CRITICAL(&s_mux);
            if (finished) {
                audio_engine_play_chime();
                proactive_os_push_alert(
                    PROACTIVE_ALERT_INFO,
                    "专注番茄钟完成！",
                    "辛苦啦！本轮专注时间已结束，快起身喝杯水、远眺放松 5 分钟吧。",
                    "");
                ai_brain_set_live_stage("专注番茄钟完成！记得起身活动喝水~", 0);
            }
        }

        /* 4. Visual Presence & Privacy Guard (uses ESP-WHO local face detection/recognition) */
        if (guard_on) {
            face_who_status_t fst;
            face_who_get_status(&fst);

            bool is_master = (fst.face_count > 0 && fst.last_recognized_id > 0);
            bool any_face  = (fst.face_count > 0);
            bool is_stranger = (any_face && fst.enrolled_count > 0 && fst.last_recognized_id == 0);

            bool ev_arrived = false;
            bool ev_left    = false;
            bool ev_stranger = false;
            bool ev_sit_warn = false;
            int arrived_id = 0;

            portENTER_CRITICAL(&s_mux);
            if (is_master || (any_face && fst.enrolled_count == 0)) {
                if (s_pres.away_triggered) {
                    ev_arrived = true;
                    arrived_id = fst.last_recognized_id;
                    s_pres.away_triggered = false;
                }
                s_pres.master_present = true;
                s_pres.away_sec = 0;
                s_pres.seated_sec++;
                snprintf(s_pres.status_note, sizeof(s_pres.status_note),
                         "存在感知守护中：主人在座 (%lu分%02lu秒)",
                         (unsigned long)(s_pres.seated_sec / 60U),
                         (unsigned long)(s_pres.seated_sec % 60U));
                if (s_pres.seated_sec >= 3000U && (s_pres.seated_sec - last_sit_alert_sec) >= 3000U) {
                    last_sit_alert_sec = s_pres.seated_sec;
                    ev_sit_warn = true;
                }
            } else if (is_stranger && s_pres.away_triggered) {
                if ((now_us - last_stranger_snap_us) >= 30000000LL) {
                    last_stranger_snap_us = now_us;
                    s_pres.stranger_alerts++;
                    ev_stranger = true;
                }
                snprintf(s_pres.status_note, sizeof(s_pres.status_note),
                         "防窥警戒：检测到陌生人靠近桌面！（已静默抓拍 %lu 次）",
                         (unsigned long)s_pres.stranger_alerts);
            } else {
                s_pres.master_present = false;
                s_pres.away_sec++;
                if (s_pres.away_sec >= 60U && !s_pres.away_triggered) {
                    s_pres.away_triggered = true;
                    s_pres.seated_sec = 0;
                    last_sit_alert_sec = 0;
                    ev_left = true;
                }
                snprintf(s_pres.status_note, sizeof(s_pres.status_note),
                         s_pres.away_triggered
                             ? "主人已离座 -> 已进入防窥锁屏保护"
                             : "未检测到人脸，%lu 秒后自动防窥保护...",
                         (unsigned long)(60U - (s_pres.away_sec < 60U ? s_pres.away_sec : 60U)));
            }
            portEXIT_CRITICAL(&s_mux);

            if (ev_arrived) {
                if (s_ui_cb.set_standby) s_ui_cb.set_standby(false);
                audio_engine_play_ai_ready();
                char body[96];
                snprintf(body, sizeof(body), "{\"event\":\"master_arrived\",\"face_id\":%d}", arrived_id);
                enqueue_gw_post("/api/gw/proactive/event", body);
            }
            if (ev_left) {
                if (s_ui_cb.set_standby) s_ui_cb.set_standby(true);
                enqueue_gw_post("/api/gw/proactive/event", "{\"event\":\"left_desk\"}");
            }
            if (ev_stranger) {
                camera_engine_request_capture(false);
                enqueue_gw_post("/api/gw/proactive/event", "{\"event\":\"stranger_alert\"}");
            }
            if (ev_sit_warn) {
                audio_engine_play_chime();
                proactive_os_push_alert(
                    PROACTIVE_ALERT_INFO,
                    "久坐健康提醒",
                    "你已经在桌前连续专注 50 分钟啦，建议站起来喝口水伸展一下肩颈！",
                    "");
            }
        }
    }
}

/* ==================== Public API ==================== */

esp_err_t proactive_os_start(const proactive_ui_cb_t *cbs)
{
    if (cbs) s_ui_cb = *cbs;
    if (!s_job_q) {
        s_job_q = xQueueCreate(8, sizeof(gw_post_job_t));
    }
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        proactive_worker_task, "proactive_os", 6144, NULL, 3, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(proactive_worker_task, "proactive_os", 6144, NULL, 3, NULL, 0);
    }
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void proactive_os_update_pc_telemetry(const pc_telemetry_t *t)
{
    if (!t) return;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    portENTER_CRITICAL(&s_mux);
    uint32_t seq = s_pc.update_seq + 1U;
    s_pc = *t;
    s_pc.online = true;
    s_pc.last_rx_ms = now_ms;
    s_pc.update_seq = seq;
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_get_pc_telemetry(pc_telemetry_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_pc;
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_push_alert(proactive_alert_type_t type, const char *title,
                             const char *message, const char *confirm_id)
{
    portENTER_CRITICAL(&s_mux);
    s_alert.active = true;
    s_alert.seq++;
    s_alert.type = type;
    snprintf(s_alert.title, sizeof(s_alert.title), "%s", (title && title[0]) ? title : "小P 主动提醒");
    snprintf(s_alert.message, sizeof(s_alert.message), "%s", message ? message : "");
    snprintf(s_alert.confirm_id, sizeof(s_alert.confirm_id), "%s", confirm_id ? confirm_id : "");
    portEXIT_CRITICAL(&s_mux);

    if (s_ui_cb.set_standby) {
        s_ui_cb.set_standby(false);
    }
    audio_engine_play_chime();
    ESP_LOGI(TAG, "Proactive Alert pushed [%d]: %s", (int)type, title ? title : "");
}

void proactive_os_get_alert(proactive_alert_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_alert;
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_dismiss_alert(void)
{
    portENTER_CRITICAL(&s_mux);
    s_alert.active = false;
    s_alert.seq++;
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_confirm_alert(bool approved)
{
    char cid[40] = {0};
    portENTER_CRITICAL(&s_mux);
    snprintf(cid, sizeof(cid), "%s", s_alert.confirm_id);
    s_alert.active = false;
    s_alert.seq++;
    portEXIT_CRITICAL(&s_mux);

    if (cid[0]) {
        char body[128];
        snprintf(body, sizeof(body), "{\"confirm_id\":\"%s\",\"approved\":%s}",
                 cid, approved ? "true" : "false");
        enqueue_gw_post("/api/gw/proactive/confirm", body);
    }
}

void proactive_os_set_guard(bool enable)
{
    if (enable) {
        camera_engine_set_streaming(true);
        face_who_set_enabled(true, true);
    }
    portENTER_CRITICAL(&s_mux);
    s_pres.guard_enabled = enable;
    s_pres.away_sec = 0;
    s_pres.away_triggered = false;
    snprintf(s_pres.status_note, sizeof(s_pres.status_note),
             enable ? "视觉存在感知守护已开启（ESP-WHO 本地运行）"
                    : "存在感知守护已暂停");
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_start_pomodoro(int minutes)
{
    portENTER_CRITICAL(&s_mux);
    if (minutes <= 0) {
        s_pres.pomodoro_active = false;
        s_pres.pomodoro_rem_sec = 0;
    } else {
        s_pres.pomodoro_active = true;
        s_pres.pomodoro_total_sec = (uint32_t)minutes * 60U;
        s_pres.pomodoro_rem_sec = (uint32_t)minutes * 60U;
    }
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_get_presence(proactive_presence_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_pres;
    portEXIT_CRITICAL(&s_mux);
}

void proactive_os_trigger_scene(const char *scene_id)
{
    if (!scene_id || !scene_id[0]) return;
    portENTER_CRITICAL(&s_mux);
    snprintf(s_pres.last_scene, sizeof(s_pres.last_scene), "%s", scene_id);
    portEXIT_CRITICAL(&s_mux);

    /* Immediate local board reaction alongside 4-device Gateway execution */
    if (strcmp(scene_id, "work") == 0) {
        proactive_os_start_pomodoro(25);
        ai_brain_set_live_stage("正在启动【一键工作科研模式】...", 2);
    } else if (strcmp(scene_id, "relax") == 0) {
        proactive_os_start_pomodoro(0);
        ai_brain_set_live_stage("正在启动【一键摸鱼刷剧模式】...", 0);
    } else if (strcmp(scene_id, "goodnight") == 0) {
        proactive_os_start_pomodoro(0);
        ai_brain_set_live_stage("晚安模式启动：电脑平板休眠中...", 0);
    } else if (strcmp(scene_id, "care_msg") == 0) {
        ai_brain_set_live_stage("正在查郑州天气并拟好关心文案，请稍候确认...", 2);
    }

    char body[96];
    snprintf(body, sizeof(body), "{\"scene\":\"%s\",\"source\":\"esp32p4\"}", scene_id);
    enqueue_gw_post("/api/gw/scene", body);
    audio_engine_play_ai_ready();
}

void proactive_os_add_watcher(const char *kind, const char *name, int delay_min)
{
    if (!kind || !name) return;
    char body[192];
    snprintf(body, sizeof(body),
             "{\"action\":\"add\",\"kind\":\"%s\",\"name\":\"%s\",\"delay_min\":%d}",
             kind, name, delay_min);
    enqueue_gw_post("/api/gw/proactive/watcher", body);
    audio_engine_play_ai_ready();
    char st[112];
    snprintf(st, sizeof(st), "已从大屏挂载后台哨兵: %s", name);
    ai_brain_set_live_stage(st, 0);
}

void proactive_os_request_pc_dashboard(bool enable)
{
    if (s_ui_cb.open_pc_dashboard) {
        s_ui_cb.open_pc_dashboard(enable);
    }
}
