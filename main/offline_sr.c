#include "offline_sr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "model_path.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"

#include "ai_brain.h"
#include "audio_engine.h"
#include "camera_engine.h"
#include "face_who.h"
#include "net_manager.h"
#include "rf_radar.h"

static const char *TAG = "OFFLINE_SR";

/* Slim WakeNet9L engine binding (avoids linking unused wn9s/wn10 backends) */
extern const esp_wn_iface_t esp_sr_wakenet9l_quantized;

int esp_sr_get_debug_mode(void) { return 0; }
void esp_sr_set_debug_mode(int enabled) { (void)enabled; }

const esp_wn_iface_t *esp_wn_handle_from_name(const char *model_name)
{
    if (model_name && (strncmp(model_name, "wn9_", 4) == 0 || strncmp(model_name, "wn9l_", 5) == 0)) {
        return &esp_sr_wakenet9l_quantized;
    }
    return NULL;
}

typedef enum {
    CMD_TAKE_PHOTO = 1,
    CMD_FACE_ON,
    CMD_FACE_OFF,
    CMD_FACE_ENROLL,
    CMD_VOL_UP,
    CMD_VOL_DOWN,
    CMD_BRIGHT_UP,
    CMD_BRIGHT_DOWN,
    CMD_AUDIO_STOP,
    CMD_SWITCH_ENGINE,
    CMD_SCAN_LTE,
    CMD_OPEN_DPP_QR,
    CMD_STANDBY_ON,
    CMD_STANDBY_OFF,
    CMD_DARK_ON,
    CMD_DARK_OFF,
} offline_cmd_id_t;

typedef struct {
    int id;
    const char *pinyin;
    const char *zh_label;
} offline_cmd_def_t;

static const offline_cmd_def_t s_cmd_table[] = {
    { CMD_TAKE_PHOTO,    "pai zhao",            "拍照" },
    { CMD_TAKE_PHOTO,    "pai yi zhang zhao",   "拍一张照" },
    { CMD_FACE_ON,       "da kai ren lian",     "打开人脸识别" },
    { CMD_FACE_ON,       "kai qi ren lian",     "开启人脸识别" },
    { CMD_FACE_OFF,      "guan bi ren lian",    "关闭人脸识别" },
    { CMD_FACE_ENROLL,   "lu ru ren lian",      "录入人脸" },
    { CMD_VOL_UP,        "zeng da yin liang",   "增大音量" },
    { CMD_VOL_UP,        "sheng yin da yi dian","声音大一点" },
    { CMD_VOL_DOWN,      "jian xiao yin liang", "减小音量" },
    { CMD_VOL_DOWN,      "sheng yin xiao yi dian","声音小一点" },
    { CMD_BRIGHT_UP,     "tiao liang ping mu",  "调亮屏幕" },
    { CMD_BRIGHT_UP,     "liang yi dian",       "亮一点" },
    { CMD_BRIGHT_DOWN,   "tiao an ping mu",     "调暗屏幕" },
    { CMD_BRIGHT_DOWN,   "an yi dian",          "暗一点" },
    { CMD_AUDIO_STOP,    "ting zhi bo fang",    "停止播放" },
    { CMD_AUDIO_STOP,    "bie shuo le",         "别说了" },
    { CMD_SWITCH_ENGINE, "qie huan yin qing",   "切换 AI 引擎" },
    { CMD_SCAN_LTE,      "sao miao ji zhan",    "扫描 4G 基站" },
    { CMD_SCAN_LTE,      "sao miao si ji",      "扫描 4G" },
    { CMD_OPEN_DPP_QR,   "sao ma pei wang",     "扫码配网" },
    { CMD_STANDBY_ON,    "dai ji shi zhong",    "待机时钟" },
    { CMD_STANDBY_ON,    "xi ping dai ji",      "息屏待机" },
    { CMD_STANDBY_OFF,   "tui chu dai ji",      "退出待机" },
    { CMD_DARK_ON,       "shen se mo shi",      "深色模式" },
    { CMD_DARK_OFF,      "qian se mo shi",      "浅色模式" },
};

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static offline_sr_hw_cb_t s_hw = {0};
static offline_sr_status_t s_st = {0};

static srmodel_list_t *s_models = NULL;
static const esp_wn_iface_t *s_wn = NULL;
static model_iface_data_t *s_wn_data = NULL;
static int s_wn_chunk = 512;

static const esp_mn_iface_t *s_mn = NULL;
static model_iface_data_t *s_mn_data = NULL;
static int s_mn_chunk = 512;

static int16_t *s_pcm_ring = NULL;
static int s_pcm_fill = 0;

static volatile bool s_wake_pending = false;
static volatile int64_t s_cmd_window_until_us = 0;
static volatile int64_t s_last_cmd_handled_us = 0;
static volatile bool s_switch_req = false;
static char s_switch_target[32] = {0};

static const char *wake_model_to_label(const char *m)
{
    if (!m) return "--";
    if (strstr(m, "xiaozhi")) return "你好小智";
    if (strstr(m, "jarvis"))  return "Jarvis";
    if (strstr(m, "hilexin")) return "Hi LeXin";
    return m;
}

static const char *cmd_id_to_zh(int id)
{
    for (size_t i = 0; i < sizeof(s_cmd_table) / sizeof(s_cmd_table[0]); i++) {
        if (s_cmd_table[i].id == id) return s_cmd_table[i].zh_label;
    }
    return "离线指令";
}

static bool load_wake_model_locked_audio_thread(const char *model_name)
{
    if (!s_models || !model_name || !model_name[0]) return false;
    const esp_wn_iface_t *wn = esp_wn_handle_from_name(model_name);
    if (!wn) {
        ESP_LOGW(TAG, "No WakeNet9 engine for model '%s'", model_name);
        return false;
    }
    if (s_wn && s_wn_data) {
        s_wn->destroy(s_wn_data);
        s_wn_data = NULL;
        s_wn = NULL;
    }
    model_iface_data_t *data = wn->create(model_name, DET_MODE_90);
    if (!data) {
        ESP_LOGW(TAG, "WakeNet9 create(%s) failed", model_name);
        return false;
    }
    s_wn = wn;
    s_wn_data = data;
    s_wn_chunk = wn->get_samp_chunksize(data);
    if (s_wn_chunk <= 0 || s_wn_chunk > 1024) s_wn_chunk = 512;

    portENTER_CRITICAL(&s_mux);
    s_st.wn_ready = true;
    snprintf(s_st.active_wake_word, sizeof(s_st.active_wake_word), "%s", model_name);
    snprintf(s_st.wake_label, sizeof(s_st.wake_label), "%s", wake_model_to_label(model_name));
    snprintf(s_st.note, sizeof(s_st.note), "0ms 离线唤醒就绪（喊【%s】）", s_st.wake_label);
    portEXIT_CRITICAL(&s_mux);

    ESP_LOGI(TAG, "WakeNet9 active: %s (%s), chunk=%d samples", model_name, wake_model_to_label(model_name), s_wn_chunk);
    return true;
}

static void execute_offline_command(int cmd_id)
{
    const char *zh = cmd_id_to_zh(cmd_id);
    char banner[96] = {0};

    switch (cmd_id) {
    case CMD_TAKE_PHOTO:
        camera_engine_request_capture(true);
        snprintf(banner, sizeof(banner), "离线指令: 正在通过 OV5647 拍照...");
        break;
    case CMD_FACE_ON:
        camera_engine_set_streaming(true);
        face_who_set_enabled(true, true);
        snprintf(banner, sizeof(banner), "离线指令: 已开启 ESP-WHO 人脸识别");
        break;
    case CMD_FACE_OFF:
        face_who_set_enabled(false, false);
        snprintf(banner, sizeof(banner), "离线指令: 已关闭 ESP-WHO 人脸识别");
        break;
    case CMD_FACE_ENROLL:
        camera_engine_set_streaming(true);
        face_who_set_enabled(true, true);
        face_who_request_enroll();
        snprintf(banner, sizeof(banner), "离线指令: 请正对镜头录入人脸...");
        break;
    case CMD_VOL_UP: {
        audio_status_t ast; audio_engine_get_status(&ast);
        int nv = ast.volume + 15;
        if (nv > 100) nv = 100;
        audio_engine_set_volume(nv);
        snprintf(banner, sizeof(banner), "离线指令: 音量已调至 %d%%", nv);
        break;
    }
    case CMD_VOL_DOWN: {
        audio_status_t ast; audio_engine_get_status(&ast);
        int nv = ast.volume - 15;
        if (nv < 10) nv = 10;
        audio_engine_set_volume(nv);
        snprintf(banner, sizeof(banner), "离线指令: 音量已调至 %d%%", nv);
        break;
    }
    case CMD_BRIGHT_UP: {
        int nb = (s_hw.get_brightness ? s_hw.get_brightness() : 60) + 20;
        if (nb > 100) nb = 100;
        if (s_hw.set_brightness) s_hw.set_brightness(nb);
        snprintf(banner, sizeof(banner), "离线指令: 屏幕亮度已调至 %d%%", nb);
        break;
    }
    case CMD_BRIGHT_DOWN: {
        int nb = (s_hw.get_brightness ? s_hw.get_brightness() : 60) - 20;
        if (nb < 15) nb = 15;
        if (s_hw.set_brightness) s_hw.set_brightness(nb);
        snprintf(banner, sizeof(banner), "离线指令: 屏幕亮度已调至 %d%%", nb);
        break;
    }
    case CMD_AUDIO_STOP:
        audio_engine_stop();
        snprintf(banner, sizeof(banner), "离线指令: 已停止播放");
        break;
    case CMD_SWITCH_ENGINE: {
        ai_engine_mode_t cur = ai_brain_get_engine_mode();
        ai_engine_mode_t nxt = (cur == AI_ENGINE_MUSE) ? AI_ENGINE_XIAOP : AI_ENGINE_MUSE;
        ai_brain_set_engine_mode(nxt);
        snprintf(banner, sizeof(banner), "离线指令: 已切换至 %s 引擎", nxt == AI_ENGINE_MUSE ? "Muse" : "小P");
        break;
    }
    case CMD_SCAN_LTE:
        rf_radar_lte_send_cmd("scan");
        snprintf(banner, sizeof(banner), "离线指令: 正在扫描 4G LTE 基站...");
        break;
    case CMD_OPEN_DPP_QR:
        net_manager_dpp_start();
        if (s_hw.open_dpp_qr) s_hw.open_dpp_qr();
        snprintf(banner, sizeof(banner), "离线指令: 已弹出扫码配网二维码");
        break;
    case CMD_STANDBY_ON:
        if (s_hw.set_standby) s_hw.set_standby(true);
        snprintf(banner, sizeof(banner), "离线指令: 已进入极简待机时钟屏保");
        break;
    case CMD_STANDBY_OFF:
        if (s_hw.set_standby) s_hw.set_standby(false);
        snprintf(banner, sizeof(banner), "离线指令: 已唤醒桌面");
        break;
    case CMD_DARK_ON:
        if (s_hw.set_dark_mode) s_hw.set_dark_mode(true);
        snprintf(banner, sizeof(banner), "离线指令: 已切换夜间深色护眼主题");
        break;
    case CMD_DARK_OFF:
        if (s_hw.set_dark_mode) s_hw.set_dark_mode(false);
        snprintf(banner, sizeof(banner), "离线指令: 已切换浅色珠光白主题");
        break;
    default:
        snprintf(banner, sizeof(banner), "离线指令: %s", zh);
        break;
    }

    s_last_cmd_handled_us = esp_timer_get_time();
    ai_brain_set_live_stage(banner, 0);
    audio_engine_play_ai_ready();

    portENTER_CRITICAL(&s_mux);
    s_st.cmd_count++;
    s_st.last_cmd_id = cmd_id;
    snprintf(s_st.last_cmd_text, sizeof(s_st.last_cmd_text), "%s", zh);
    snprintf(s_st.note, sizeof(s_st.note), "已离线执行: %s", zh);
    portEXIT_CRITICAL(&s_mux);

    ESP_LOGI(TAG, "MultiNet7 OFFLINE CMD #%d executed locally: %s", cmd_id, zh);
}

void offline_sr_set_hw_callbacks(const offline_sr_hw_cb_t *cbs)
{
    if (cbs) s_hw = *cbs;
}

esp_err_t offline_sr_init(void)
{
    if (s_models) return ESP_OK;

    s_pcm_ring = (int16_t *)heap_caps_aligned_calloc(16, 1024, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_pcm_ring) return ESP_ERR_NO_MEM;

    s_models = esp_srmodel_init("model");
    if (!s_models || s_models->num <= 0) {
        portENTER_CRITICAL(&s_mux);
        s_st.models_mounted = false;
        snprintf(s_st.note, sizeof(s_st.note), "待烧录 srmodels.bin（0xA10000）即可启用 0ms 离线唤醒");
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGW(TAG, "Partition 'model' has no srmodels.bin yet — offline WakeNet9/MultiNet7 dormant");
        return ESP_ERR_NOT_FOUND;
    }

    portENTER_CRITICAL(&s_mux);
    s_st.models_mounted = true;
    portEXIT_CRITICAL(&s_mux);

    ESP_LOGI(TAG, "Loaded %d ESP-SR models from 'model' Flash partition!", s_models->num);
    for (int i = 0; i < s_models->num; i++) {
        ESP_LOGI(TAG, "  SR model[%d]: %s", i, s_models->model_name[i]);
    }

    /* 1. Initialize WakeNet9 (prefer wn9_nihaoxiaozhi -> wn9_jarvis_tts -> wn9_hilexin -> any wn9) */
    char *wn_name = esp_srmodel_filter(s_models, ESP_WN_PREFIX, "xiaozhi");
    if (!wn_name) wn_name = esp_srmodel_filter(s_models, ESP_WN_PREFIX, "jarvis");
    if (!wn_name) wn_name = esp_srmodel_filter(s_models, ESP_WN_PREFIX, NULL);
    if (wn_name) {
        load_wake_model_locked_audio_thread(wn_name);
    }

    /* 2. Initialize MultiNet7 Chinese offline commands (weights loaded into 32MB PSRAM) */
    char *mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_CHINESE);
    if (mn_name) {
        s_mn = esp_mn_handle_from_name(mn_name);
        if (s_mn) {
            s_mn_data = s_mn->create(mn_name, 5760);
            if (s_mn_data) {
                if (s_mn->switch_loader_mode) {
                    s_mn->switch_loader_mode(s_mn_data, ESP_MN_LOAD_FROM_PSRAM);
                }
                s_mn_chunk = s_mn->get_samp_chunksize(s_mn_data);
                if (s_mn_chunk <= 0 || s_mn_chunk > 1024) s_mn_chunk = 512;

                esp_mn_commands_alloc(s_mn, s_mn_data);
                esp_mn_commands_clear();
                for (size_t i = 0; i < sizeof(s_cmd_table) / sizeof(s_cmd_table[0]); i++) {
                    esp_mn_commands_add(s_cmd_table[i].id, s_cmd_table[i].pinyin);
                }
                esp_mn_commands_update();

                portENTER_CRITICAL(&s_mux);
                s_st.mn_ready = true;
                portEXIT_CRITICAL(&s_mux);
                ESP_LOGI(TAG, "MultiNet7 CN active (%s): %u offline Chinese commands ready (chunk=%d)",
                         mn_name, (unsigned)(sizeof(s_cmd_table) / sizeof(s_cmd_table[0])), s_mn_chunk);
            }
        }
    }

    return ESP_OK;
}

void offline_sr_feed_pcm(const int16_t *pcm_320, bool allow_detect)
{
    if (!pcm_320 || !s_pcm_ring) return;

    /* Handle live wake-word switching cleanly on audio worker thread */
    if (s_switch_req && s_models) {
        s_switch_req = false;
        char target[32] = {0};
        portENTER_CRITICAL(&s_mux);
        snprintf(target, sizeof(target), "%s", s_switch_target);
        portEXIT_CRITICAL(&s_mux);
        char *found = esp_srmodel_filter(s_models, ESP_WN_PREFIX, target);
        if (found) {
            load_wake_model_locked_audio_thread(found);
        }
    }

    if (!allow_detect || (!s_wn_data && !s_mn_data)) {
        s_pcm_fill = 0;
        return;
    }

    int64_t now_us = esp_timer_get_time();
    bool in_cmd_win = (s_mn_data != NULL && now_us < s_cmd_window_until_us);
    int chunk = in_cmd_win ? s_mn_chunk : s_wn_chunk;
    if (chunk <= 0 || chunk > 1024) chunk = 512;

    int pos = 0;
    while (pos < 320) {
        int take = chunk - s_pcm_fill;
        if (take > 320 - pos) take = 320 - pos;
        memcpy(s_pcm_ring + s_pcm_fill, pcm_320 + pos, (size_t)take * sizeof(int16_t));
        s_pcm_fill += take;
        pos += take;

        if (s_pcm_fill >= chunk) {
            s_pcm_fill = 0;

            if (in_cmd_win && s_mn && s_mn_data) {
                esp_mn_state_t ms = s_mn->detect(s_mn_data, s_pcm_ring);
                if (ms == ESP_MN_STATE_DETECTED) {
                    esp_mn_results_t *res = s_mn->get_results(s_mn_data);
                    int cid = (res && res->num > 0) ? res->command_id[0] : 0;
                    s_mn->clean(s_mn_data);
                    s_cmd_window_until_us = 0;
                    portENTER_CRITICAL(&s_mux);
                    s_st.listening_cmd = false;
                    portEXIT_CRITICAL(&s_mux);
                    if (cid > 0) {
                        execute_offline_command(cid);
                    }
                    in_cmd_win = false;
                    continue;
                } else if (ms == ESP_MN_STATE_TIMEOUT) {
                    s_mn->clean(s_mn_data);
                    s_cmd_window_until_us = 0;
                    portENTER_CRITICAL(&s_mux);
                    s_st.listening_cmd = false;
                    portEXIT_CRITICAL(&s_mux);
                    in_cmd_win = false;
                }
            } else if (s_wn && s_wn_data) {
                wakenet_state_t ws = s_wn->detect(s_wn_data, s_pcm_ring);
                if (ws == WAKENET_DETECTED) {
                    s_wake_pending = true;
                    if (s_mn && s_mn_data) {
                        s_mn->clean(s_mn_data);
                        s_cmd_window_until_us = now_us + 6000000LL; /* 6s offline command window */
                        in_cmd_win = true;
                    }
                    portENTER_CRITICAL(&s_mux);
                    s_st.wake_count++;
                    s_st.listening_cmd = (s_mn_data != NULL);
                    snprintf(s_st.note, sizeof(s_st.note), "0ms 已唤醒【%s】！请说指令...", s_st.wake_label);
                    portEXIT_CRITICAL(&s_mux);

                    audio_engine_play_chime();
                    ESP_LOGI(TAG, "=== 0ms OFFLINE WAKENET9 DETECTED (%s) ===", s_st.wake_label);
                }
            }
        }
    }

    if (s_st.listening_cmd && now_us >= s_cmd_window_until_us) {
        portENTER_CRITICAL(&s_mux);
        s_st.listening_cmd = false;
        portEXIT_CRITICAL(&s_mux);
    }
}

esp_err_t offline_sr_set_wake_word(const char *key)
{
    if (!key || !key[0]) return ESP_ERR_INVALID_ARG;
    const char *kw = "xiaozhi";
    if (strstr(key, "jarvis")) kw = "jarvis";
    else if (strstr(key, "lexin") || strstr(key, "hilexin")) kw = "hilexin";
    else if (strstr(key, "xiaozhi")) kw = "xiaozhi";
    else kw = key;

    portENTER_CRITICAL(&s_mux);
    snprintf(s_switch_target, sizeof(s_switch_target), "%s", kw);
    portEXIT_CRITICAL(&s_mux);
    s_switch_req = true;
    return ESP_OK;
}

bool offline_sr_consume_wake(char *out_label, size_t sz)
{
    if (!s_wake_pending) return false;
    s_wake_pending = false;
    if (out_label && sz > 0) {
        portENTER_CRITICAL(&s_mux);
        snprintf(out_label, sz, "%s", s_st.wake_label[0] ? s_st.wake_label : "你好小智");
        portEXIT_CRITICAL(&s_mux);
    }
    return true;
}

bool offline_sr_recently_handled_cmd(void)
{
    int64_t t = s_last_cmd_handled_us;
    if (t <= 0) return false;
    return ((esp_timer_get_time() - t) < 2000000LL);
}

void offline_sr_get_status(offline_sr_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
}
