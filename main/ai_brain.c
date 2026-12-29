#include "ai_brain.h"
#include "camera_engine.h"
#include "audio_engine.h"
#include "offline_sr.h"
#include "net_manager.h"
#include "sys_profiler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "mbedtls/base64.h"
#include "cJSON.h"

static const char *TAG = "AI_BRAIN";

#define AI_NVS_NAMESPACE    "jarvis_ai"
#define AI_NVS_KEY_CFG      "cfg_v1"
#define AI_HTTP_RESP_MAX    (32 * 1024)
#define AI_SSE_LINE_MAX     (128 * 1024)
#define AI_TTS_RESP_MAX     (960 * 1024)

typedef enum {
    AI_JOB_NONE = 0,
    AI_JOB_TEXT,
    AI_JOB_VISION_TEXT,
    AI_JOB_VOICE,
    AI_JOB_VOICE_VISION,
    AI_JOB_HF_VOICE,
    AI_JOB_TEST,
    AI_JOB_SYNC_TARGET,
    AI_JOB_SYNC_ENGINE,
} ai_job_type_t;

typedef struct {
    ai_job_type_t type;
    char prompt[256];
} ai_job_t;

static SemaphoreHandle_t s_lock = NULL;
static QueueHandle_t s_job_q = NULL;
static volatile bool s_hf_recording = false;
static volatile ai_control_target_t s_ctrl_target = AI_TARGET_AUTO;
static volatile ai_engine_mode_t s_engine_mode = AI_ENGINE_XIAOP;
static int64_t s_hf_cooldown_until_us = 0;

static ai_config_t s_cfg;
static ai_status_t s_st = {
    .state = AI_STATE_IDLE,
    .status_note = "AI 就绪 - 请在网页端配置 API Key",
    .last_reply = "欢迎使用 P4-Jarvis 多模态 AI 大脑！\n请用手机或电脑打开网页控制台，一键选择预设（如智谱免费 GLM-4V-Flash / 硅基流动 / 阿里云百炼 / 本地 Ollama）填入 Key 并保存，即可点击上方 [拍图识物] 或 [语音+识图] 体验！",
};

static void lock_ai(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock_ai(void) { if (s_lock) xSemaphoreGive(s_lock); }

static bool is_https_url(const char *url)
{
    return (url && strncmp(url, "https://", 8) == 0);
}

static bool is_local_http_url(const char *url)
{
    return (url && strncmp(url, "http://", 7) == 0);
}

static const char *active_display_model(const char *cfg_model)
{
    if (s_engine_mode == AI_ENGINE_MUSE) {
        return "Muse";
    }
    return (cfg_model && cfg_model[0]) ? cfg_model : "xiaop-7b";
}

static void refresh_config_flags_locked(void)
{
    s_st.has_api_key = (s_cfg.api_key[0] != '\0');
    s_st.configured = (s_cfg.chat_url[0] != '\0' && s_cfg.model[0] != '\0' &&
                       (s_st.has_api_key || is_local_http_url(s_cfg.chat_url)));
    s_st.stt_ready = (s_cfg.stt_url[0] != '\0' || s_cfg.native_audio_llm);
    s_st.tts_ready = (s_cfg.tts_url[0] != '\0' ||
                      (s_cfg.native_audio_llm && s_cfg.auto_speak_tts && strstr(s_cfg.model, "omni") != NULL));
    snprintf(s_st.active_model, sizeof(s_st.active_model), "%s", active_display_model(s_cfg.model));
}

static void set_default_config(ai_config_t *c)
{
    memset(c, 0, sizeof(*c));
    snprintf(c->chat_url, sizeof(c->chat_url),
             "https://cn-beijing.maas.qianwenaiapi.com/compatible-mode/v1/chat/completions");
    snprintf(c->model, sizeof(c->model), "qwen3-omni-flash");
    snprintf(c->stt_model, sizeof(c->stt_model), "FunAudioLLM/SenseVoiceSmall");
    snprintf(c->tts_model, sizeof(c->tts_model), "FunAudioLLM/CosyVoice2-0.5B");
    snprintf(c->tts_voice, sizeof(c->tts_voice), "Ethan");
    snprintf(c->system_prompt, sizeof(c->system_prompt),
             "你是 ESP32-P4 上的桌面 AI 助手 P4-Jarvis。"
             "请直接用 1 句简短自然的中文回答（不超过30字），不要使用 Markdown 或长篇解释。");
    c->native_audio_llm = true;
    c->auto_speak_tts = true;
}

static void load_config_from_nvs(void)
{
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    set_default_config(&s_cfg);

    nvs_handle_t h;
    if (nvs_open(AI_NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t sz = sizeof(ai_config_t);
        ai_config_t tmp;
        if (nvs_get_blob(h, AI_NVS_KEY_CFG, &tmp, &sz) == ESP_OK && sz == sizeof(ai_config_t)) {
            s_cfg = tmp;
            ESP_LOGI(TAG, "Loaded AI config from NVS: model=%s url=%s", s_cfg.model, s_cfg.chat_url);
        }
        uint8_t saved_eng = 0, saved_tgt = AI_TARGET_AUTO;
        if (nvs_get_u8(h, "eng_mode", &saved_eng) == ESP_OK && saved_eng <= AI_ENGINE_MUSE) {
            s_engine_mode = (ai_engine_mode_t)saved_eng;
        }
        if (nvs_get_u8(h, "ctrl_tgt", &saved_tgt) == ESP_OK && saved_tgt <= AI_TARGET_AUTO) {
            s_ctrl_target = (ai_control_target_t)saved_tgt;
        }
        nvs_close(h);
    }

    lock_ai();
    refresh_config_flags_locked();
    if (s_st.configured) {
        snprintf(s_st.status_note, sizeof(s_st.status_note), "已就绪 (%.48s)", active_display_model(s_cfg.model));
    } else {
        snprintf(s_st.status_note, sizeof(s_st.status_note), "未配置 API Key（请打开网页端设置）");
    }
    unlock_ai();
}

/* ==================== PSRAM HTTP Response Collector ==================== */

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    bool overflow;
} http_buf_t;

static esp_err_t http_event_collector(esp_http_client_event_t *evt)
{
    http_buf_t *hb = (http_buf_t *)evt->user_data;
    if (!hb || !hb->buf) return ESP_OK;

    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        size_t room = (hb->cap > 1 && hb->len < hb->cap - 1) ? (hb->cap - 1 - hb->len) : 0;
        size_t copy = ((size_t)evt->data_len < room) ? (size_t)evt->data_len : room;
        if (copy > 0) {
            memcpy(hb->buf + hb->len, evt->data, copy);
            hb->len += copy;
            hb->buf[hb->len] = '\0';
        }
        if ((size_t)evt->data_len > room) {
            hb->overflow = true;
        }
    }
    return ESP_OK;
}

static esp_err_t http_post_psram(const char *url,
                                 const char *api_key,
                                 const char *content_type,
                                 const uint8_t *body,
                                 size_t body_len,
                                 uint8_t *resp_buf,
                                 size_t resp_cap,
                                 size_t *out_resp_len,
                                 int *out_http_status)
{
    if (out_resp_len) *out_resp_len = 0;
    if (out_http_status) *out_http_status = 0;

    http_buf_t hb = {
        .buf = resp_buf,
        .len = 0,
        .cap = resp_cap,
        .overflow = false,
    };
    resp_buf[0] = '\0';

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 65000,
        .buffer_size = 16384,
        .buffer_size_tx = 16384,
        .keep_alive_enable = true,
        .event_handler = http_event_collector,
        .user_data = &hb,
        .crt_bundle_attach = is_https_url(url) ? esp_crt_bundle_attach : NULL,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_ERR_NO_MEM;

    esp_http_client_set_header(client, "Content-Type", content_type);
    if (api_key && api_key[0] != '\0') {
        char auth[200];
        snprintf(auth, sizeof(auth), "Bearer %.159s", api_key);
        esp_http_client_set_header(client, "Authorization", auth);
    }

    esp_http_client_set_post_field(client, (const char *)body, (int)body_len);
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (out_http_status) *out_http_status = status;
    if (out_resp_len) *out_resp_len = hb.len;
    return err;
}

/* ==================== Omni SSE Streaming Collector (Text + 24kHz PCM Audio) ==================== */

typedef struct {
    char *line_buf;
    size_t line_len;
    size_t line_cap;
    char *text_out;
    size_t text_len;
    size_t text_cap;
    uint8_t *pcm_out;
    size_t pcm_len;
    size_t pcm_cap;
    char *raw_err;
    size_t raw_err_len;
    size_t raw_err_cap;
    bool got_sse;
    bool got_content;
    uint32_t audio_chunks;
    int64_t last_ui_push_us;
} sse_omni_ctx_t;

/* Replace Unicode punctuation/emojis absent from font_zh_20 with clean glyphs (zero tofu boxes!) */
static void sanitize_lvgl_utf8(char *s)
{
    if (!s) return;
    unsigned char *r = (unsigned char *)s;
    unsigned char *w = (unsigned char *)s;
    while (*r) {
        /* 4-byte UTF-8 (emojis U+10000+): strip cleanly */
        if ((r[0] & 0xF8) == 0xF0) {
            r += 1;
            for (int k = 0; k < 3 && (*r & 0xC0) == 0x80; k++) r++;
            continue;
        }
        /* 3-byte UTF-8 punctuation not in font_zh_20 */
        if (r[0] == 0xE3 && r[1] == 0x80 && (r[2] == 0x8C || r[2] == 0x8E)) {
            /* 「 / 『 -> 【 (E3 80 90) */
            w[0] = 0xE3; w[1] = 0x80; w[2] = 0x90;
            w += 3; r += 3;
            continue;
        }
        if (r[0] == 0xE3 && r[1] == 0x80 && (r[2] == 0x8D || r[2] == 0x8F)) {
            /* 」 / 』 -> 】 (E3 80 91) */
            w[0] = 0xE3; w[1] = 0x80; w[2] = 0x91;
            w += 3; r += 3;
            continue;
        }
        if (r[0] == 0xE2 && r[1] == 0x9C && (r[2] == 0x95 || r[2] == 0x96 || r[2] == 0x85)) {
            /* ✕ / ✖ / ✅ -> X / ✓ */
            if (r[2] == 0x85) { w[0] = 0xE2; w[1] = 0x9C; w[2] = 0x93; w += 3; }
            else { *w++ = 'X'; }
            r += 3;
            continue;
        }
        if (r[0] == 0xEF && r[1] == 0xB8 && r[2] == 0x8F) {
            /* Variation selector-16 (emoji modifier): strip */
            r += 3;
            continue;
        }
        *w++ = *r++;
    }
    *w = '\0';
}

static void sse_append_str(char *dst, size_t *len, size_t cap, const char *src)
{
    if (!dst || !len || !src || cap <= 1) return;
    size_t slen = strlen(src);
    size_t room = (cap - 1 > *len) ? (cap - 1 - *len) : 0;
    size_t copy = (slen < room) ? slen : room;
    if (copy > 0) {
        memcpy(dst + *len, src, copy);
        *len += copy;
        dst[*len] = '\0';
    }
}

static void sse_process_line(sse_omni_ctx_t *ctx, char *line, size_t len)
{
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
        line[--len] = '\0';
    }
    if (len == 0) return;

    if (strncmp(line, "data:", 5) != 0) {
        sse_append_str(ctx->raw_err, &ctx->raw_err_len, ctx->raw_err_cap, line);
        return;
    }

    ctx->got_sse = true;
    const char *p = line + 5;
    while (*p == ' ') p++;
    if (strcmp(p, "[DONE]") == 0) return;

    cJSON *j = cJSON_Parse(p);
    if (!j) return;

    cJSON *choices = cJSON_GetObjectItem(j, "choices");
    cJSON *c0 = cJSON_IsArray(choices) ? cJSON_GetArrayItem(choices, 0) : NULL;
    cJSON *delta = c0 ? cJSON_GetObjectItem(c0, "delta") : NULL;
    if (delta) {
        size_t prev_len = ctx->text_len;
        cJSON *content = cJSON_GetObjectItem(delta, "content");
        if (cJSON_IsString(content) && content->valuestring[0] != '\0') {
            ctx->got_content = true;
            sse_append_str(ctx->text_out, &ctx->text_len, ctx->text_cap, content->valuestring);
        }
        cJSON *aud = cJSON_GetObjectItem(delta, "audio");
        if (cJSON_IsObject(aud)) {
            cJSON *tr = cJSON_GetObjectItem(aud, "transcript");
            if (!ctx->got_content && cJSON_IsString(tr) && tr->valuestring[0] != '\0') {
                sse_append_str(ctx->text_out, &ctx->text_len, ctx->text_cap, tr->valuestring);
            }
            cJSON *b64 = cJSON_GetObjectItem(aud, "data");
            if (cJSON_IsString(b64) && b64->valuestring[0] != '\0' && ctx->pcm_out && ctx->pcm_len < ctx->pcm_cap) {
                size_t in_len = strlen(b64->valuestring);
                size_t room = ctx->pcm_cap - ctx->pcm_len;
                size_t out_n = 0;
                if (mbedtls_base64_decode(ctx->pcm_out + ctx->pcm_len, room, &out_n,
                                          (const unsigned char *)b64->valuestring, in_len) == 0 && out_n > 0) {
                    ctx->pcm_len += out_n;
                    ctx->audio_chunks++;
                }
            }
        }
        /* Push streaming Chinese text to the 10.1" screen immediately while voice downloads */
        int64_t now_us = esp_timer_get_time();
        if (ctx->text_len > prev_len && (now_us - ctx->last_ui_push_us) >= 220000LL) {
            ctx->last_ui_push_us = now_us;
            lock_ai();
            snprintf(s_st.last_reply, sizeof(s_st.last_reply), "%s", ctx->text_out);
            sanitize_lvgl_utf8(s_st.last_reply);
            snprintf(s_st.status_note, sizeof(s_st.status_note), "正在接收回复与语音...");
            s_st.reply_seq++;
            unlock_ai();
        }
    }
    cJSON_Delete(j);
}

static esp_err_t sse_http_event_handler(esp_http_client_event_t *evt)
{
    sse_omni_ctx_t *ctx = (sse_omni_ctx_t *)evt->user_data;
    if (!ctx || !ctx->line_buf) return ESP_OK;

    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        const char *d = (const char *)evt->data;
        size_t n = (size_t)evt->data_len;
        for (size_t i = 0; i < n; i++) {
            char ch = d[i];
            if (ch == '\n') {
                ctx->line_buf[ctx->line_len] = '\0';
                sse_process_line(ctx, ctx->line_buf, ctx->line_len);
                ctx->line_len = 0;
            } else if (ctx->line_len + 1 < ctx->line_cap) {
                ctx->line_buf[ctx->line_len++] = ch;
            }
        }
    }
    return ESP_OK;
}

static esp_err_t http_post_omni_sse(const char *url,
                                    const char *api_key,
                                    const uint8_t *body,
                                    size_t body_len,
                                    char *out_text,
                                    size_t out_text_cap,
                                    uint8_t *out_pcm,
                                    size_t out_pcm_cap,
                                    size_t *out_pcm_len,
                                    char *raw_err,
                                    size_t raw_err_cap,
                                    int *out_http_status)
{
    if (out_pcm_len) *out_pcm_len = 0;
    if (out_http_status) *out_http_status = 0;
    out_text[0] = '\0';
    raw_err[0] = '\0';

    char *line_buf = (char *)heap_caps_malloc(AI_SSE_LINE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!line_buf) return ESP_ERR_NO_MEM;

    sse_omni_ctx_t ctx = {
        .line_buf = line_buf,
        .line_len = 0,
        .line_cap = AI_SSE_LINE_MAX,
        .text_out = out_text,
        .text_len = 0,
        .text_cap = out_text_cap,
        .pcm_out = out_pcm,
        .pcm_len = 0,
        .pcm_cap = out_pcm_cap,
        .raw_err = raw_err,
        .raw_err_len = 0,
        .raw_err_cap = raw_err_cap,
        .got_sse = false,
        .audio_chunks = 0,
    };

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 40000,
        .buffer_size = 16384,
        .buffer_size_tx = 16384,
        .keep_alive_enable = true,
        .event_handler = sse_http_event_handler,
        .user_data = &ctx,
        .crt_bundle_attach = is_https_url(url) ? esp_crt_bundle_attach : NULL,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        free(line_buf);
        return ESP_ERR_NO_MEM;
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    if (api_key && api_key[0] != '\0') {
        char auth[200];
        snprintf(auth, sizeof(auth), "Bearer %.159s", api_key);
        esp_http_client_set_header(client, "Authorization", auth);
    }

    esp_http_client_set_post_field(client, (const char *)body, (int)body_len);
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (ctx.line_len > 0) {
        ctx.line_buf[ctx.line_len] = '\0';
        sse_process_line(&ctx, ctx.line_buf, ctx.line_len);
    }
    free(line_buf);

    if (out_http_status) *out_http_status = status;
    if (out_pcm_len) *out_pcm_len = ctx.pcm_len;
    if (ctx.audio_chunks > 0) {
        ESP_LOGI(TAG, "Omni SSE received %lu audio chunks -> %.1f KB 24kHz PCM",
                 (unsigned long)ctx.audio_chunks, (float)ctx.pcm_len / 1024.0f);
    }
    return err;
}

/* ==================== Speech-to-Text (Multipart WAV -> Whisper / SenseVoice) ==================== */

static esp_err_t call_stt_transcribe(const ai_config_t *cfg,
                                     const uint8_t *wav,
                                     size_t wav_len,
                                     bool handsfree,
                                     char *out_text,
                                     size_t out_size,
                                     char *err_msg,
                                     size_t err_size)
{
    static const char *BOUNDARY = "----P4JarvisWavBoundary98765";
    char head[320];
    char tail[256];

    int hlen = snprintf(head, sizeof(head),
                        "--%s\r\n"
                        "Content-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\n"
                        "Content-Type: audio/wav\r\n\r\n",
                        BOUNDARY);
    int tlen = snprintf(tail, sizeof(tail),
                        "\r\n--%s\r\n"
                        "Content-Disposition: form-data; name=\"model\"\r\n\r\n"
                        "%s\r\n"
                        "--%s--\r\n",
                        BOUNDARY,
                        cfg->stt_model[0] ? cfg->stt_model : "FunAudioLLM/SenseVoiceSmall",
                        BOUNDARY);

    size_t body_len = (size_t)hlen + wav_len + (size_t)tlen;
    uint8_t *body = (uint8_t *)heap_caps_malloc(body_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *resp = (uint8_t *)heap_caps_malloc(AI_HTTP_RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body || !resp) {
        free(body);
        free(resp);
        snprintf(err_msg, err_size, "PSRAM alloc failed for STT");
        return ESP_ERR_NO_MEM;
    }

    memcpy(body, head, (size_t)hlen);
    memcpy(body + hlen, wav, wav_len);
    memcpy(body + hlen + wav_len, tail, (size_t)tlen);

    char ctype[96];
    snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", BOUNDARY);

    const char *key = cfg->stt_api_key[0] ? cfg->stt_api_key : cfg->api_key;
    char stt_url[224];
    if (handsfree && cfg->stt_url[0] != '\0') {
        snprintf(stt_url, sizeof(stt_url), "%s%shandsfree=1",
                 cfg->stt_url, strchr(cfg->stt_url, '?') ? "&" : "?");
    } else {
        snprintf(stt_url, sizeof(stt_url), "%s", cfg->stt_url);
    }
    size_t resp_len = 0;
    int http_code = 0;
    esp_err_t err = http_post_psram(stt_url, key, ctype, body, body_len,
                                    resp, AI_HTTP_RESP_MAX, &resp_len, &http_code);
    free(body);

    if (err != ESP_OK) {
        snprintf(err_msg, err_size, "语音识别连接失败 (%s)，请检查电脑网关", esp_err_to_name(err));
        free(resp);
        return err;
    }

    cJSON *root = cJSON_Parse((const char *)resp);
    if (http_code < 200 || http_code >= 300) {
        const char *em = NULL;
        if (root) {
            cJSON *eo = cJSON_GetObjectItem(root, "error");
            if (cJSON_IsObject(eo)) {
                cJSON *m = cJSON_GetObjectItem(eo, "message");
                if (cJSON_IsString(m)) em = m->valuestring;
            }
        }
        snprintf(err_msg, err_size, "STT HTTP %d: %.64s", http_code, em ? em : (const char *)resp);
        if (root) cJSON_Delete(root);
        free(resp);
        return ESP_FAIL;
    }

    esp_err_t res = ESP_FAIL;
    if (root) {
        cJSON *txt = cJSON_GetObjectItem(root, "text");
        if (cJSON_IsString(txt) && txt->valuestring[0] != '\0') {
            snprintf(out_text, out_size, "%s", txt->valuestring);
            res = ESP_OK;
        } else {
            snprintf(err_msg, err_size, "未听清语音，请靠近麦克风正常说话后再点发送");
        }
        cJSON_Delete(root);
    } else {
        snprintf(err_msg, err_size, "语音识别服务返回格式异常");
    }

    free(resp);
    return res;
}

/* ==================== Multimodal Chat Completions (Text + JPEG + Optional Audio) ==================== */

static bool is_qwen_compatible(const ai_config_t *cfg)
{
    return (strstr(cfg->model, "qwen") != NULL ||
            strstr(cfg->model, "Qwen") != NULL ||
            strstr(cfg->chat_url, "qianwen") != NULL ||
            strstr(cfg->chat_url, "dashscope") != NULL);
}

static bool use_omni_native_voice_out(const ai_config_t *cfg)
{
    return (cfg->native_audio_llm &&
            cfg->auto_speak_tts &&
            cfg->tts_url[0] == '\0' &&
            strstr(cfg->model, "omni") != NULL);
}

static esp_err_t call_chat_completions(const ai_config_t *cfg,
                                       const char *prompt,
                                       const uint8_t *jpg,
                                       size_t jpg_len,
                                       const uint8_t *wav,
                                       size_t wav_len,
                                       bool force_text_only,
                                       char *out_reply,
                                       size_t out_size,
                                       uint8_t **out_omni_pcm,
                                       size_t *out_omni_pcm_len,
                                       char *err_msg,
                                       size_t err_size)
{
    if (out_omni_pcm) *out_omni_pcm = NULL;
    if (out_omni_pcm_len) *out_omni_pcm_len = 0;

    bool omni_voice_out = (!force_text_only && use_omni_native_voice_out(cfg));

    cJSON *root = cJSON_CreateObject();
    if (!root) return ESP_ERR_NO_MEM;

    cJSON_AddStringToObject(root, "model", cfg->model);
    cJSON_AddNumberToObject(root, "max_tokens", force_text_only ? 64 : 90);
    cJSON_AddNumberToObject(root, "temperature", 0.5);
    if (is_qwen_compatible(cfg)) {
        /* Disable hidden chain-of-thought reasoning for instant sub-second flash replies */
        cJSON_AddBoolToObject(root, "enable_thinking", false);
    }

    if (omni_voice_out) {
        cJSON_AddBoolToObject(root, "stream", true);
        cJSON *mods = cJSON_AddArrayToObject(root, "modalities");
        cJSON_AddItemToArray(mods, cJSON_CreateString("text"));
        cJSON_AddItemToArray(mods, cJSON_CreateString("audio"));
        cJSON *aud_cfg = cJSON_AddObjectToObject(root, "audio");
        const char *voice = "Ethan";
        if (cfg->tts_voice[0] != '\0' &&
            strchr(cfg->tts_voice, ':') == NULL &&
            strchr(cfg->tts_voice, '/') == NULL) {
            voice = cfg->tts_voice;
        }
        cJSON_AddStringToObject(aud_cfg, "voice", voice);
        cJSON_AddStringToObject(aud_cfg, "format", "wav");
    }

    cJSON *msgs = cJSON_AddArrayToObject(root, "messages");
    if (cfg->system_prompt[0] != '\0') {
        cJSON *sys = cJSON_CreateObject();
        cJSON_AddStringToObject(sys, "role", "system");
        cJSON_AddStringToObject(sys, "content", cfg->system_prompt);
        cJSON_AddItemToArray(msgs, sys);
    }

    cJSON *usr = cJSON_CreateObject();
    cJSON_AddStringToObject(usr, "role", "user");

    bool has_img = (jpg != NULL && jpg_len > 0);
    bool has_aud = (wav != NULL && wav_len > 0);

    if (!has_img && !has_aud) {
        cJSON_AddStringToObject(usr, "content", prompt);
    } else {
        cJSON *parts = cJSON_AddArrayToObject(usr, "content");

        cJSON *ptxt = cJSON_CreateObject();
        cJSON_AddStringToObject(ptxt, "type", "text");
        cJSON_AddStringToObject(ptxt, "text", prompt);
        cJSON_AddItemToArray(parts, ptxt);

        if (has_img) {
            size_t b64_len = 0;
            mbedtls_base64_encode(NULL, 0, &b64_len, jpg, jpg_len);
            size_t data_url_len = 24 + b64_len;
            char *data_url = (char *)heap_caps_malloc(data_url_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!data_url) {
                cJSON_Delete(root);
                snprintf(err_msg, err_size, "PSRAM 内存不足 (JPEG Base64)");
                return ESP_ERR_NO_MEM;
            }
            const char *prefix = "data:image/jpeg;base64,";
            size_t plen = strlen(prefix);
            memcpy(data_url, prefix, plen);
            size_t written = 0;
            mbedtls_base64_encode((unsigned char *)(data_url + plen), b64_len, &written, jpg, jpg_len);
            data_url[plen + written] = '\0';

            cJSON *pimg = cJSON_CreateObject();
            cJSON_AddStringToObject(pimg, "type", "image_url");
            cJSON *iurl = cJSON_AddObjectToObject(pimg, "image_url");
            cJSON_AddStringToObject(iurl, "url", data_url);
            cJSON_AddItemToArray(parts, pimg);
            free(data_url);
        }

        if (has_aud) {
            const char *aud_prefix = is_qwen_compatible(cfg) ? "data:;base64," : "";
            size_t plen = strlen(aud_prefix);
            size_t b64_len = 0;
            mbedtls_base64_encode(NULL, 0, &b64_len, wav, wav_len);
            char *b64 = (char *)heap_caps_malloc(plen + b64_len + 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!b64) {
                cJSON_Delete(root);
                snprintf(err_msg, err_size, "PSRAM 内存不足 (WAV Base64)");
                return ESP_ERR_NO_MEM;
            }
            if (plen > 0) memcpy(b64, aud_prefix, plen);
            size_t written = 0;
            mbedtls_base64_encode((unsigned char *)(b64 + plen), b64_len + 2, &written, wav, wav_len);
            b64[plen + written] = '\0';

            cJSON *paud = cJSON_CreateObject();
            cJSON_AddStringToObject(paud, "type", "input_audio");
            cJSON *ia = cJSON_AddObjectToObject(paud, "input_audio");
            cJSON_AddStringToObject(ia, "data", b64);
            cJSON_AddStringToObject(ia, "format", "wav");
            cJSON_AddItemToArray(parts, paud);
            free(b64);
        }
    }
    cJSON_AddItemToArray(msgs, usr);

    char *json_body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_body) {
        snprintf(err_msg, err_size, "JSON 序列化失败");
        return ESP_ERR_NO_MEM;
    }

    size_t body_len = strlen(json_body);
    ESP_LOGI(TAG, "POST %s | model=%s | payload=%.1f KB (img=%s, aud=%s, omni_voice=%s)",
             cfg->chat_url, cfg->model, (float)body_len / 1024.0f,
             has_img ? "YES" : "NO", has_aud ? "YES" : "NO",
             omni_voice_out ? "YES" : "NO");

    if (omni_voice_out) {
        uint8_t *pcm = (uint8_t *)heap_caps_malloc(AI_TTS_RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        char *raw_err = (char *)heap_caps_calloc(1, 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!pcm || !raw_err) {
            free(pcm);
            free(raw_err);
            free(json_body);
            snprintf(err_msg, err_size, "PSRAM 内存不足 (Omni PCM)");
            return ESP_ERR_NO_MEM;
        }

        size_t pcm_len = 0;
        int http_code = 0;
        esp_err_t err = http_post_omni_sse(cfg->chat_url, cfg->api_key,
                                           (const uint8_t *)json_body, body_len,
                                           out_reply, out_size,
                                           pcm, AI_TTS_RESP_MAX, &pcm_len,
                                           raw_err, 1024, &http_code);
        free(json_body);

        if (err != ESP_OK) {
            snprintf(err_msg, err_size, "HTTPS 请求失败: %s（请检查网络）", esp_err_to_name(err));
            free(pcm);
            free(raw_err);
            return err;
        }
        if (http_code < 200 || http_code >= 300) {
            snprintf(err_msg, err_size, "API HTTP %d: %.160s", http_code, raw_err[0] ? raw_err : "请求被拒绝");
            ESP_LOGW(TAG, "%s", err_msg);
            free(pcm);
            free(raw_err);
            return ESP_FAIL;
        }
        free(raw_err);

        if (out_reply[0] == '\0' && pcm_len == 0) {
            snprintf(err_msg, err_size, "AI 返回为空 (HTTP %d)", http_code);
            free(pcm);
            return ESP_FAIL;
        }
        if (out_reply[0] == '\0') {
            snprintf(out_reply, out_size, "（AI 已通过语音回复）");
        }
        if (pcm_len > 256 && out_omni_pcm && out_omni_pcm_len) {
            *out_omni_pcm = pcm;
            *out_omni_pcm_len = pcm_len;
        } else {
            free(pcm);
        }
        return ESP_OK;
    }

    uint8_t *resp = (uint8_t *)heap_caps_malloc(AI_HTTP_RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp) {
        free(json_body);
        snprintf(err_msg, err_size, "PSRAM 内存不足 (AI 响应)");
        return ESP_ERR_NO_MEM;
    }

    size_t resp_len = 0;
    int http_code = 0;
    esp_err_t err = http_post_psram(cfg->chat_url, cfg->api_key, "application/json",
                                    (const uint8_t *)json_body, body_len,
                                    resp, AI_HTTP_RESP_MAX, &resp_len, &http_code);
    free(json_body);

    if (err != ESP_OK) {
        snprintf(err_msg, err_size, "连接 AI 网关失败 (%s)，请检查 Wi-Fi 或电脑网关", esp_err_to_name(err));
        free(resp);
        return err;
    }

    cJSON *rjson = cJSON_Parse((const char *)resp);
    if (http_code < 200 || http_code >= 300) {
        const char *em = NULL;
        if (rjson) {
            cJSON *eo = cJSON_GetObjectItem(rjson, "error");
            if (cJSON_IsObject(eo)) {
                cJSON *m = cJSON_GetObjectItem(eo, "message");
                if (cJSON_IsString(m)) em = m->valuestring;
            } else if (cJSON_IsString(eo)) {
                em = eo->valuestring;
            }
            if (!em) {
                cJSON *m = cJSON_GetObjectItem(rjson, "message");
                if (cJSON_IsString(m)) em = m->valuestring;
            }
        }
        snprintf(err_msg, err_size, "API HTTP %d: %.120s", http_code, em ? em : (const char *)resp);
        ESP_LOGW(TAG, "%s", err_msg);
        if (rjson) cJSON_Delete(rjson);
        free(resp);
        return ESP_FAIL;
    }

    esp_err_t res = ESP_FAIL;
    if (rjson) {
        cJSON *choices = cJSON_GetObjectItem(rjson, "choices");
        cJSON *c0 = cJSON_IsArray(choices) ? cJSON_GetArrayItem(choices, 0) : NULL;
        cJSON *msg = c0 ? cJSON_GetObjectItem(c0, "message") : NULL;
        cJSON *content = msg ? cJSON_GetObjectItem(msg, "content") : NULL;

        if (cJSON_IsString(content) && content->valuestring[0] != '\0') {
            snprintf(out_reply, out_size, "%s", content->valuestring);
            res = ESP_OK;
        } else if (cJSON_IsArray(content)) {
            out_reply[0] = '\0';
            cJSON *it = NULL;
            cJSON_ArrayForEach(it, content) {
                cJSON *t = cJSON_GetObjectItem(it, "text");
                if (cJSON_IsString(t)) {
                    size_t cur = strlen(out_reply);
                    if (cur + 1 < out_size) {
                        snprintf(out_reply + cur, out_size - cur, "%s", t->valuestring);
                    }
                }
            }
            if (out_reply[0] != '\0') res = ESP_OK;
        }
        if (res != ESP_OK) {
            snprintf(err_msg, err_size, "AI 暂未返回内容 (HTTP %d)", http_code);
        }
        cJSON_Delete(rjson);
    } else {
        snprintf(err_msg, err_size, "AI 网关返回格式异常");
    }

    free(resp);
    return res;
}

/* ==================== Cloud TTS -> 8-Ohm 2W Speaker ==================== */

static void call_tts_and_speak(const ai_config_t *cfg, const char *text)
{
    if (!cfg->auto_speak_tts || cfg->tts_url[0] == '\0' || !text || text[0] == '\0') {
        audio_engine_play_ai_ready();
        return;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        audio_engine_play_ai_ready();
        return;
    }
    cJSON_AddStringToObject(root, "model", cfg->tts_model[0] ? cfg->tts_model : "FunAudioLLM/CosyVoice2-0.5B");
    cJSON_AddStringToObject(root, "input", text);
    cJSON_AddStringToObject(root, "voice", cfg->tts_voice[0] ? cfg->tts_voice : "alloy");
    cJSON_AddStringToObject(root, "response_format", "wav");
    cJSON_AddNumberToObject(root, "sample_rate", 16000);

    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) {
        audio_engine_play_ai_ready();
        return;
    }

    uint8_t *resp = (uint8_t *)heap_caps_malloc(AI_TTS_RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp) {
        free(body);
        audio_engine_play_ai_ready();
        return;
    }

    lock_ai();
    s_st.state = AI_STATE_SPEAKING;
    snprintf(s_st.status_note, sizeof(s_st.status_note), "正在合成 AI 语音 (TTS)...");
    unlock_ai();

    const char *key = cfg->tts_api_key[0] ? cfg->tts_api_key : cfg->api_key;
    size_t resp_len = 0;
    int http_code = 0;
    esp_err_t err = http_post_psram(cfg->tts_url, key, "application/json",
                                    (const uint8_t *)body, strlen(body),
                                    resp, AI_TTS_RESP_MAX, &resp_len, &http_code);
    free(body);

    if (err == ESP_OK && http_code >= 200 && http_code < 300 && resp_len > 128) {
        ESP_LOGI(TAG, "Cloud TTS received %.1f KB audio -> playing on 8-ohm speaker!",
                 (float)resp_len / 1024.0f);
        if (audio_engine_play_tts_buffer(resp, resp_len, 24000) != ESP_OK) {
            audio_engine_play_ai_ready();
        }
    } else {
        ESP_LOGW(TAG, "Cloud TTS failed (err=%s http=%d len=%u) -> fallback chime",
                 esp_err_to_name(err), http_code, (unsigned)resp_len);
        audio_engine_play_ai_ready();
    }

    free(resp);
}

/* ==================== Single-Pass Streaming Voice Pipeline (WAV -> Chunked TLV Text + 16kHz PCM) ==================== */

typedef enum {
    STREAM_RES_FALLBACK = 0,
    STREAM_RES_OK,
    STREAM_RES_IGNORED,
    STREAM_RES_BARGE_IN,
} stream_turn_res_t;

static bool http_read_exact_stream(esp_http_client_handle_t client, uint8_t *dst, size_t need, bool check_barge, bool *out_barge)
{
    size_t got = 0;
    while (got < need) {
        if (check_barge && audio_engine_consume_barge_in()) {
            if (out_barge) *out_barge = true;
            return false;
        }
        int r = esp_http_client_read(client, (char *)(dst + got), (int)(need - got));
        if (r > 0) {
            got += (size_t)r;
        } else if (r == 0) {
            return false;
        } else {
            return false;
        }
    }
    return true;
}

static stream_turn_res_t call_gateway_chat_stream(const ai_config_t *cfg,
                                                  const uint8_t *wav_buf,
                                                  size_t wav_len,
                                                  bool is_hf,
                                                  int64_t t0_us)
{
    const char *scheme = strstr(cfg->chat_url, "://");
    if (!scheme || strstr(cfg->chat_url, ":8765/") == NULL) {
        return STREAM_RES_FALLBACK;
    }
    const char *path_start = strchr(scheme + 3, '/');
    size_t base_len = path_start ? (size_t)(path_start - cfg->chat_url) : strlen(cfg->chat_url);
    if (base_len == 0 || base_len >= 160) return STREAM_RES_FALLBACK;

    char url[240];
    snprintf(url, sizeof(url), "%.*s/v1/audio/chat_stream?handsfree=%d",
             (int)base_len, cfg->chat_url, is_hf ? 1 : 0);

    esp_http_client_config_t hcfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 65000,
        .buffer_size = 8192,
        .buffer_size_tx = 8192,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hcfg);
    if (!client) return STREAM_RES_FALLBACK;

    esp_http_client_set_header(client, "Content-Type", "audio/wav");
    if (esp_http_client_open(client, (int)wav_len) != ESP_OK) {
        esp_http_client_cleanup(client);
        return STREAM_RES_FALLBACK;
    }

    size_t sent = 0;
    while (sent < wav_len) {
        int w = esp_http_client_write(client, (const char *)(wav_buf + sent), (int)(wav_len - sent));
        if (w <= 0) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return STREAM_RES_FALLBACK;
        }
        sent += (size_t)w;
    }

    if (esp_http_client_fetch_headers(client) < 0) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return STREAM_RES_FALLBACK;
    }
    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGW(TAG, "chat_stream returned HTTP %d -> fallback classic path", status);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return STREAM_RES_FALLBACK;
    }

    uint8_t *frame_buf = (uint8_t *)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!frame_buf) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return STREAM_RES_FALLBACK;
    }

    static uint32_t s_stream_sid_counter = 0x50340001U;
    uint32_t stream_sid = ++s_stream_sid_counter;
    bool audio_started = false;
    bool barge_in = false;
    bool ignored = false;
    bool got_done = false;
    char reply_acc[1024] = {0};
    size_t reply_len = 0;

    e2e_latency_t e2e;
    memset(&e2e, 0, sizeof(e2e));
    e2e.streaming = true;
    snprintf(e2e.model, sizeof(e2e.model), "%.31s", active_display_model(cfg->model));

    while (1) {
        uint8_t hdr[5];
        if (!http_read_exact_stream(client, hdr, 5, audio_started, &barge_in)) {
            break;
        }
        uint8_t ftype = hdr[0];
        uint32_t flen = (uint32_t)hdr[1] | ((uint32_t)hdr[2] << 8) |
                        ((uint32_t)hdr[3] << 16) | ((uint32_t)hdr[4] << 24);
        if (flen > 16383) {
            ESP_LOGW(TAG, "chat_stream TLV frame too large (%lu)", (unsigned long)flen);
            break;
        }
        if (flen > 0 && !http_read_exact_stream(client, frame_buf, flen, audio_started, &barge_in)) {
            break;
        }
        frame_buf[flen] = '\0';

        if (ftype == 0x01) {
            /* META_JSON: {"prompt":"...","stt_ms":110,"action":"ok|wake|ignore"} */
            cJSON *j = cJSON_Parse((const char *)frame_buf);
            if (j) {
                const cJSON *j_act = cJSON_GetObjectItem(j, "action");
                const cJSON *j_pr  = cJSON_GetObjectItem(j, "prompt");
                const cJSON *j_stt = cJSON_GetObjectItem(j, "stt_ms");
                if (cJSON_IsNumber(j_stt)) e2e.stt_ms = (uint32_t)j_stt->valueint;
                const char *act = (cJSON_IsString(j_act) && j_act->valuestring) ? j_act->valuestring : "ok";
                if (strcmp(act, "ignore") == 0) {
                    ignored = true;
                    cJSON_Delete(j);
                    break;
                }
                lock_ai();
                if (cJSON_IsString(j_pr) && j_pr->valuestring[0]) {
                    snprintf(s_st.last_prompt, sizeof(s_st.last_prompt), "%s", j_pr->valuestring);
                    sanitize_lvgl_utf8(s_st.last_prompt);
                }
                s_st.last_reply[0] = '\0';
                s_st.state = AI_STATE_THINKING;
                snprintf(s_st.status_note, sizeof(s_st.status_note),
                         "流式推理中 (ASR %lums)...", (unsigned long)e2e.stt_ms);
                s_st.reply_seq++;
                unlock_ai();
                cJSON_Delete(j);
            }
        } else if (ftype == 0x02 && flen > 0) {
            /* TEXT_DELTA: live incremental tokens on 10.1" display */
            if (e2e.ttft_ms == 0) {
                e2e.ttft_ms = (uint32_t)((esp_timer_get_time() - t0_us) / 1000ULL);
            }
            size_t room = sizeof(reply_acc) - 1 - reply_len;
            size_t cp = (flen < room) ? flen : room;
            if (cp > 0) {
                memcpy(reply_acc + reply_len, frame_buf, cp);
                reply_len += cp;
                reply_acc[reply_len] = '\0';
                lock_ai();
                snprintf(s_st.last_reply, sizeof(s_st.last_reply), "%s", reply_acc);
                sanitize_lvgl_utf8(s_st.last_reply);
                s_st.reply_seq++;
                unlock_ai();
            }
        } else if (ftype == 0x03 && flen >= 2) {
            /* PCM_CHUNK: raw 16kHz 16-bit Mono PCM -> zero-delay RingBuffer playback! */
            if (!audio_started) {
                e2e.ttfa_ms = (uint32_t)((esp_timer_get_time() - t0_us) / 1000ULL);
                if (audio_engine_tts_stream_begin(stream_sid) == ESP_OK) {
                    audio_started = true;
                    lock_ai();
                    s_st.state = AI_STATE_SPEAKING;
                    snprintf(s_st.status_note, sizeof(s_st.status_note),
                             "流式边生边播 (首声 %lums)", (unsigned long)e2e.ttfa_ms);
                    unlock_ai();
                }
            }
            if (audio_started) {
                if (audio_engine_tts_stream_feed(stream_sid, (const int16_t *)frame_buf, flen / 2U) != ESP_OK) {
                    barge_in = true;
                    break;
                }
            }
        } else if (ftype == 0x04) {
            /* DONE_JSON: final summary & timing breakdown */
            got_done = true;
            cJSON *j = cJSON_Parse((const char *)frame_buf);
            if (j) {
                const cJSON *j_rep = cJSON_GetObjectItem(j, "reply");
                const cJSON *j_stt = cJSON_GetObjectItem(j, "stt_ms");
                const cJSON *j_ttft = cJSON_GetObjectItem(j, "ttft_ms");
                const cJSON *j_llm = cJSON_GetObjectItem(j, "llm_ms");
                const cJSON *j_tts1 = cJSON_GetObjectItem(j, "tts_first_ms");
                const cJSON *j_mod = cJSON_GetObjectItem(j, "model");
                if (cJSON_IsNumber(j_stt))  e2e.stt_ms = (uint32_t)j_stt->valueint;
                if (cJSON_IsNumber(j_ttft)) e2e.ttft_ms = (uint32_t)j_ttft->valueint;
                if (cJSON_IsNumber(j_llm))  e2e.llm_ms = (uint32_t)j_llm->valueint;
                if (cJSON_IsNumber(j_tts1)) e2e.tts_first_ms = (uint32_t)j_tts1->valueint;
                if (cJSON_IsString(j_mod) && j_mod->valuestring[0]) {
                    snprintf(e2e.model, sizeof(e2e.model), "%.31s", j_mod->valuestring);
                }
                if (cJSON_IsString(j_rep) && j_rep->valuestring[0]) {
                    snprintf(reply_acc, sizeof(reply_acc), "%s", j_rep->valuestring);
                }
                cJSON_Delete(j);
            }
            break;
        }
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    free(frame_buf);

    if (ignored) {
        if (audio_started) audio_engine_tts_stream_finish(stream_sid, false);
        return STREAM_RES_IGNORED;
    }

    e2e.total_ms = (uint32_t)((esp_timer_get_time() - t0_us) / 1000ULL);
    if (e2e.ttfa_ms == 0) e2e.ttfa_ms = e2e.total_ms;
    e2e.barge_in = barge_in;

    if (audio_started) {
        audio_engine_tts_stream_finish(stream_sid, !barge_in);
    } else if (got_done) {
        audio_engine_play_ai_ready();
    }

    if (!got_done && !audio_started && reply_acc[0] == '\0') {
        return STREAM_RES_FALLBACK;
    }

    sys_profiler_record_e2e(&e2e);

    lock_ai();
    s_st.req_count++;
    s_st.last_latency_ms = e2e.ttfa_ms;
    s_st.live_stage[0] = '\0';
    if (reply_acc[0]) {
        snprintf(s_st.last_reply, sizeof(s_st.last_reply), "%s", reply_acc);
        sanitize_lvgl_utf8(s_st.last_reply);
    }
    snprintf(s_st.status_note, sizeof(s_st.status_note),
             "流式完成 首声 %lums (ASR %lu / %.24s)",
             (unsigned long)e2e.ttfa_ms, (unsigned long)e2e.stt_ms, e2e.model);
    s_st.reply_seq++;
    unlock_ai();

    return barge_in ? STREAM_RES_BARGE_IN : STREAM_RES_OK;
}

/* ==================== Core 0 AI Brain Worker Task ==================== */

static void ai_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "=== Stage 5 Multimodal AI Brain Starting (Core %d) ===", xPortGetCoreID());
    load_config_from_nvs();

    ai_job_t job;
    int hf_voice_ticks = 0;
    int64_t hf_rec_start_us = 0;
    int64_t hf_last_voice_us = 0;

    while (1) {
        if (xQueueReceive(s_job_q, &job, pdMS_TO_TICKS(50)) != pdTRUE) {
            /* Lightweight 20Hz Hands-Free Auto-Voice Wakeup state machine (zero extra tasks!) */
            bool hf_on = false, configured = false, manual_rec = false, busy = false;
            lock_ai();
            hf_on = s_st.handsfree_enabled;
            configured = s_st.configured;
            busy = s_st.busy;
            manual_rec = s_st.voice_recording;
            unlock_ai();

            if (!hf_on) {
                if (s_hf_recording) {
                    s_hf_recording = false;
                    lock_ai();
                    s_st.voice_recording = false;
                    if (!s_st.busy) s_st.state = AI_STATE_IDLE;
                    unlock_ai();
                    audio_engine_stop_record();
                }
                hf_voice_ticks = 0;
                continue;
            }

            if (!configured || busy || (manual_rec && !s_hf_recording)) {
                hf_voice_ticks = 0;
                continue;
            }

            int64_t now_us = esp_timer_get_time();
            static int64_t s_offline_wake_until_us = 0;
            char wake_lbl[32] = {0};
            if (offline_sr_consume_wake(wake_lbl, sizeof(wake_lbl))) {
                /* 0ms Offline WakeNet9 wakeup -> immediately open active listening (no cloud wake STT!) */
                s_offline_wake_until_us = now_us + 18000000LL;
                s_hf_cooldown_until_us = 0;
                s_hf_recording = true;
                hf_voice_ticks = 0;
                hf_rec_start_us = now_us;
                hf_last_voice_us = now_us;
                lock_ai();
                s_st.voice_recording = true;
                s_st.voice_with_vision = false;
                s_st.state = AI_STATE_RECORDING_VOICE;
                snprintf(s_st.status_note, sizeof(s_st.status_note), "0ms 已唤醒【%s】，请直接说指令...", wake_lbl);
                unlock_ai();
                audio_engine_start_record();
                ESP_LOGI(TAG, "[OfflineSR] 0ms WakeNet9 (%s) -> recording user command immediately!", wake_lbl);
                continue;
            }
            if (audio_engine_consume_barge_in()) {
                /* User interrupted Jarvis mid-speech -> skip echo cooldown and record immediately! */
                s_hf_cooldown_until_us = 0;
                s_hf_recording = true;
                hf_voice_ticks = 0;
                hf_rec_start_us = now_us;
                hf_last_voice_us = now_us;
                lock_ai();
                s_st.voice_recording = true;
                s_st.voice_with_vision = false;
                s_st.state = AI_STATE_RECORDING_VOICE;
                snprintf(s_st.status_note, sizeof(s_st.status_note), "已打断小P，正在听你说...");
                unlock_ai();
                audio_engine_start_record();
                ESP_LOGI(TAG, "[HandsFree] BARGE-IN -> immediately recording user command!");
                continue;
            }
            if (audio_engine_is_speaking()) {
                /* Acoustic echo guard: hold off 600ms after speaker finishes playing */
                s_hf_cooldown_until_us = now_us + 600000LL;
                hf_voice_ticks = 0;
                continue;
            }
            if (now_us < s_hf_cooldown_until_us) {
                hf_voice_ticks = 0;
                continue;
            }

            audio_status_t ast;
            audio_engine_get_status(&ast);
            if (!ast.ready) continue;

            if (!s_hf_recording) {
                if (ast.voice_active && ast.mic_level >= 22) {
                    hf_voice_ticks++;
                    if (hf_voice_ticks >= 2) {
                        /* ~100ms sustained voice detected -> start auto capture */
                        s_hf_recording = true;
                        hf_voice_ticks = 0;
                        hf_rec_start_us = now_us;
                        hf_last_voice_us = now_us;
                        lock_ai();
                        s_st.voice_recording = true;
                        s_st.voice_with_vision = false;
                        s_st.state = AI_STATE_RECORDING_VOICE;
                        snprintf(s_st.status_note, sizeof(s_st.status_note), "检测到人声，正在极速聆听...");
                        unlock_ai();
                        audio_engine_start_record();
                        ESP_LOGI(TAG, "[HandsFree] Voice triggered (mic=%u%%), recording...", (unsigned)ast.mic_level);
                    }
                } else {
                    hf_voice_ticks = 0;
                }
                continue;
            } else {
                if (ast.mic_level >= 16) {
                    hf_last_voice_us = now_us;
                }
                int64_t dur_ms = (now_us - hf_rec_start_us) / 1000LL;
                int64_t sil_ms = (now_us - hf_last_voice_us) / 1000LL;
                /* Ultra-snappy 450ms silence endpointing (Muse-style fast turn-taking!) */
                bool stop_now = ((dur_ms >= 420 && sil_ms >= 450) ||
                                 dur_ms >= 6500 ||
                                 (dur_ms >= 300 && ast.mode != AUDIO_MODE_RECORDING));
                if (!stop_now) continue;

                s_hf_recording = false;
                lock_ai();
                s_st.voice_recording = false;
                unlock_ai();
                audio_engine_stop_record();
                vTaskDelay(pdMS_TO_TICKS(25));
                if (offline_sr_recently_handled_cmd()) {
                    ESP_LOGI(TAG, "[OfflineSR] Already executed locally by MultiNet7 -> skipping cloud STT!");
                    lock_ai();
                    if (!s_st.busy) s_st.state = AI_STATE_IDLE;
                    unlock_ai();
                    continue;
                }
                ESP_LOGI(TAG, "[HandsFree] Auto-stopped after %lld ms (sil=%lld ms)",
                         (long long)dur_ms, (long long)sil_ms);
                memset(&job, 0, sizeof(job));
                /* If woken by 0ms offline WakeNet9 within 18s, bypass cloud wake-word filter (AI_JOB_VOICE)! */
                job.type = (now_us < s_offline_wake_until_us) ? AI_JOB_VOICE : AI_JOB_HF_VOICE;
                /* Fall straight into normal AI job processing below */
            }
        }

        if (job.type == AI_JOB_SYNC_TARGET) {
            ai_config_t scfg;
            lock_ai();
            scfg = s_cfg;
            ai_control_target_t tgt = s_ctrl_target;
            unlock_ai();
            const char *tstr = (tgt == AI_TARGET_PC) ? "pc" : (tgt == AI_TARGET_PHONE ? "phone" : "auto");
            const char *scheme = strstr(scfg.chat_url, "://");
            if (scheme) {
                const char *path_start = strchr(scheme + 3, '/');
                size_t base_len = path_start ? (size_t)(path_start - scfg.chat_url) : strlen(scfg.chat_url);
                if (base_len > 0 && base_len < 160) {
                    char url[224];
                    snprintf(url, sizeof(url), "%.*s/api/gw/target?target=%s", (int)base_len, scfg.chat_url, tstr);
                    esp_http_client_config_t hcfg = {
                        .url = url,
                        .method = HTTP_METHOD_POST,
                        .timeout_ms = 3000,
                    };
                    esp_http_client_handle_t hc = esp_http_client_init(&hcfg);
                    if (hc) {
                        esp_err_t herr = esp_http_client_perform(hc);
                        int hcode = esp_http_client_get_status_code(hc);
                        ESP_LOGI(TAG, "Synced control target -> %s (%s HTTP %d)", tstr, esp_err_to_name(herr), hcode);
                        esp_http_client_cleanup(hc);
                    }
                }
            }
            continue;
        }

        if (job.type == AI_JOB_SYNC_ENGINE) {
            ai_config_t scfg;
            lock_ai();
            scfg = s_cfg;
            ai_engine_mode_t em = s_engine_mode;
            unlock_ai();
            const char *estr = (em == AI_ENGINE_MUSE) ? "muse" : "xiaop";
            const char *scheme = strstr(scfg.chat_url, "://");
            if (scheme) {
                const char *path_start = strchr(scheme + 3, '/');
                size_t base_len = path_start ? (size_t)(path_start - scfg.chat_url) : strlen(scfg.chat_url);
                if (base_len > 0 && base_len < 160) {
                    char url[224];
                    snprintf(url, sizeof(url), "%.*s/api/gw/engine?engine=%s", (int)base_len, scfg.chat_url, estr);
                    esp_http_client_config_t hcfg = {
                        .url = url,
                        .method = HTTP_METHOD_POST,
                        .timeout_ms = 3000,
                    };
                    esp_http_client_handle_t hc = esp_http_client_init(&hcfg);
                    if (hc) {
                        esp_err_t herr = esp_http_client_perform(hc);
                        int hcode = esp_http_client_get_status_code(hc);
                        ESP_LOGI(TAG, "Synced AI engine -> %s (%s HTTP %d)", estr, esp_err_to_name(herr), hcode);
                        esp_http_client_cleanup(hc);
                    }
                }
            }
            continue;
        }

        ai_config_t cfg;
        lock_ai();
        cfg = s_cfg;
        bool configured = s_st.configured;
        s_st.busy = true;
        unlock_ai();

        int64_t t0 = esp_timer_get_time();

        /* 1. Verify Network & Config */
        net_status_t nst;
        net_manager_get_status(&nst);
        bool net_up = (nst.eth_state == NET_ETH_GOT_IP || nst.wifi_state == NET_WIFI_CONNECTED);
        const char *ip = (nst.eth_state == NET_ETH_GOT_IP) ? nst.eth_ip
                       : (nst.wifi_state == NET_WIFI_CONNECTED ? nst.wifi_ip : "");

        if (!net_up) {
            lock_ai();
            s_st.busy = false;
            s_st.state = AI_STATE_ERROR;
            snprintf(s_st.status_note, sizeof(s_st.status_note), "未联网 - 请先连接 Wi-Fi 或网线");
            snprintf(s_st.last_reply, sizeof(s_st.last_reply),
                     "当前尚未联网，请先点击底部 [网络] 连接 Wi-Fi 6 或插入 RJ45 网线。");
            s_st.reply_seq++;
            unlock_ai();
            continue;
        }

        if (!configured) {
            lock_ai();
            s_st.busy = false;
            s_st.state = AI_STATE_ERROR;
            snprintf(s_st.status_note, sizeof(s_st.status_note), "尚未配置 API Key（请打开网页设置）");
            snprintf(s_st.last_reply, sizeof(s_st.last_reply),
                     "还没有配置大模型 API Key！\n请用手机或电脑浏览器打开 http://%s ，在顶部 [AI 大脑配置] 中一键选择智谱免费识图 / 硅基流动 / 阿里云百炼 / 本地 Ollama，粘贴 Key 并保存即可开始使用！", ip[0] ? ip : "<板子IP>");
            s_st.reply_seq++;
            unlock_ai();
            continue;
        }

        bool is_hf       = (job.type == AI_JOB_HF_VOICE);
        bool need_vision = (job.type == AI_JOB_VISION_TEXT || job.type == AI_JOB_VOICE_VISION);
        bool need_voice  = (job.type == AI_JOB_VOICE || job.type == AI_JOB_VOICE_VISION || is_hf);

        char prompt_buf[256] = {0};
        snprintf(prompt_buf, sizeof(prompt_buf), "%s", job.prompt);

        uint8_t *wav_buf = NULL;
        size_t wav_len = 0;
        uint8_t *send_wav_direct = NULL;
        size_t send_wav_len = 0;
        uint8_t *jpg_buf = NULL;
        size_t jpg_len = 0;
        char err_msg[320] = {0};
        bool ok = true;

        /* 2. Handle Recorded Microphone Voice (WAV -> STT or Native Audio LLM) */
        if (need_voice) {
            uint32_t dur_ms = 0;
            if (audio_engine_export_wav(&wav_buf, &wav_len, &dur_ms) != ESP_OK) {
                if (is_hf) {
                    lock_ai();
                    s_st.busy = false;
                    s_st.state = AI_STATE_IDLE;
                    snprintf(s_st.status_note, sizeof(s_st.status_note), "声控待命中（喊小P唤醒）");
                    unlock_ai();
                    s_hf_cooldown_until_us = esp_timer_get_time() + 300000LL;
                    continue;
                }
                snprintf(err_msg, sizeof(err_msg), "录音时间太短，请点击语音按钮说 1-8 秒后再点停止！");
                ok = false;
            } else if (cfg.stt_url[0] != '\0') {
                /* FAST PATH: Single-Pass Streaming Voice Pipeline (1 HTTP chunked stream: WAV -> ASR -> Stream LLM -> Clause PCM!) */
                if (!need_vision && strstr(cfg.chat_url, ":8765/") != NULL) {
                    lock_ai();
                    s_st.state = AI_STATE_TRANSCRIBING;
                    snprintf(s_st.status_note, sizeof(s_st.status_note),
                             is_hf ? "流式声控识别中 (%.1f秒)..." : "单次流式对话中 (%.1f秒)...",
                             (float)dur_ms / 1000.0f);
                    unlock_ai();

                    stream_turn_res_t sr = call_gateway_chat_stream(&cfg, wav_buf, wav_len, is_hf, t0);
                    if (sr != STREAM_RES_FALLBACK) {
                        free(wav_buf);
                        lock_ai();
                        s_st.state = AI_STATE_IDLE;
                        s_st.busy = false;
                        if (sr == STREAM_RES_IGNORED) {
                            snprintf(s_st.status_note, sizeof(s_st.status_note), "声控待命中（喊小P唤醒）");
                        }
                        unlock_ai();
                        s_hf_cooldown_until_us = esp_timer_get_time() + (sr == STREAM_RES_BARGE_IN ? 120000LL : 450000LL);
                        continue;
                    }
                }

                lock_ai();
                s_st.state = AI_STATE_TRANSCRIBING;
                snprintf(s_st.status_note, sizeof(s_st.status_note),
                         is_hf ? "声控识别唤醒词中 (%.1f秒)..." : "正在语音转文字 (%.1f秒)...",
                         (float)dur_ms / 1000.0f);
                unlock_ai();

                if (call_stt_transcribe(&cfg, wav_buf, wav_len, is_hf, prompt_buf, sizeof(prompt_buf),
                                        err_msg, sizeof(err_msg)) != ESP_OK) {
                    if (is_hf) {
                        free(wav_buf);
                        lock_ai();
                        s_st.busy = false;
                        s_st.state = AI_STATE_IDLE;
                        snprintf(s_st.status_note, sizeof(s_st.status_note), "声控待命中（喊小P唤醒）");
                        unlock_ai();
                        s_hf_cooldown_until_us = esp_timer_get_time() + 400000LL;
                        continue;
                    }
                    ok = false;
                } else if (is_hf && strcmp(prompt_buf, "__WAKE__") == 0) {
                    /* Instant Wakeup Greeting Fast-Path: skips LLM completely + 0ms pre-cached WAV! */
                    uint32_t w_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000ULL);
                    ESP_LOGI(TAG, "[HandsFree] Instant WAKE matched (%lu ms) -> greeting immediately!", (unsigned long)w_ms);
                    free(wav_buf);
                    lock_ai();
                    s_st.req_count++;
                    s_st.last_latency_ms = w_ms;
                    snprintf(s_st.last_prompt, sizeof(s_st.last_prompt), "你好，小P");
                    snprintf(s_st.last_reply, sizeof(s_st.last_reply), "我在呢，请说！");
                    snprintf(s_st.status_note, sizeof(s_st.status_note), "已唤醒！请直接说话（18秒内免喊小P）");
                    s_st.reply_seq++;
                    unlock_ai();

                    call_tts_and_speak(&cfg, "我在呢，请说！");

                    lock_ai();
                    s_st.state = AI_STATE_IDLE;
                    s_st.busy = false;
                    unlock_ai();
                    s_hf_cooldown_until_us = esp_timer_get_time() + 500000LL;
                    continue;
                } else if (is_hf && (strcmp(prompt_buf, "__IGNORE__") == 0 || prompt_buf[0] == '\0')) {
                    ESP_LOGI(TAG, "[HandsFree] Ignored non-wake background speech");
                    free(wav_buf);
                    lock_ai();
                    s_st.busy = false;
                    s_st.state = AI_STATE_IDLE;
                    snprintf(s_st.status_note, sizeof(s_st.status_note), "声控待命中（喊小P唤醒）");
                    unlock_ai();
                    s_hf_cooldown_until_us = esp_timer_get_time() + 300000LL;
                    continue;
                } else {
                    ESP_LOGI(TAG, "STT Transcript: \"%s\"", prompt_buf);
                }
            } else if (cfg.native_audio_llm) {
                /* qwen3-omni-flash does not allow mixed image+audio in one request:
                 * auto-transcribe voice first (fast text-only), then combine with camera photo! */
                if (need_vision && strstr(cfg.model, "qwen3-omni") != NULL) {
                    lock_ai();
                    s_st.state = AI_STATE_TRANSCRIBING;
                    snprintf(s_st.status_note, sizeof(s_st.status_note), "正在识别你的语音提问 (%.1f秒)...",
                             (float)dur_ms / 1000.0f);
                    unlock_ai();

                    char transcript[256] = {0};
                    if (call_chat_completions(&cfg,
                                              "请逐字转写用户这段语音内容，只输出原话文字，不要回答也不要加任何多余解释。",
                                              NULL, 0, wav_buf, wav_len, true,
                                              transcript, sizeof(transcript),
                                              NULL, NULL, err_msg, sizeof(err_msg)) != ESP_OK) {
                        ok = false;
                    } else {
                        snprintf(prompt_buf, sizeof(prompt_buf), "%s",
                                 transcript[0] ? transcript : "请结合摄像头画面用简短中文回答我。");
                        ESP_LOGI(TAG, "Omni Voice Transcript: \"%s\"", prompt_buf);
                    }
                } else {
                    send_wav_direct = wav_buf;
                    send_wav_len = wav_len;
                    snprintf(prompt_buf, sizeof(prompt_buf),
                             need_vision ? "请听我的语音提问并结合摄像头画面，用1到2句简短中文回答。"
                                         : "请听我的语音提问，用1到2句简短中文直接回答。");
                }
            } else {
                snprintf(err_msg, sizeof(err_msg),
                         "已录好 %.1f秒语音，但尚未配置语音识别(STT)地址。请在网页端 http://%.15s 一键选择【硅基流动】预设，或使用【拍图识物】/网页端语音提问！",
                         (float)dur_ms / 1000.0f, ip[0] ? ip : "<IP>");
                ok = false;
            }
        }

        /* 3. Capture Fresh 800x640 OV5647 Hardware JPEG Photo if Vision Enabled */
        if (ok && need_vision) {
            lock_ai();
            s_st.state = AI_STATE_CAPTURING_PHOTO;
            snprintf(s_st.status_note, sizeof(s_st.status_note), "正在通过 OV5647 拍照...");
            unlock_ai();

            if (camera_engine_capture_sync(true, 2500) != ESP_OK ||
                camera_engine_copy_last_jpeg(&jpg_buf, &jpg_len) != ESP_OK) {
                snprintf(err_msg, sizeof(err_msg), "摄像头拍照失败，请检查 OV5647 排线");
                ok = false;
            }
        }

        /* 4. Call Cloud / Local Multimodal LLM */
        char *reply_buf = (char *)heap_caps_calloc(1, 1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        uint8_t *omni_pcm = NULL;
        size_t omni_pcm_len = 0;
        if (ok && reply_buf) {
            lock_ai();
            s_st.state = AI_STATE_THINKING;
            snprintf(s_st.last_prompt, sizeof(s_st.last_prompt), "%s",
                     (send_wav_direct != NULL) ? "（板载麦克风原生语音提问）" : prompt_buf);
            sanitize_lvgl_utf8(s_st.last_prompt);
            snprintf(s_st.status_note, sizeof(s_st.status_note), "AI 思考中 (%.48s)...", active_display_model(cfg.model));
            unlock_ai();

            if (call_chat_completions(&cfg, prompt_buf, jpg_buf, jpg_len,
                                      send_wav_direct, send_wav_len, false,
                                      reply_buf, 1024,
                                      &omni_pcm, &omni_pcm_len,
                                      err_msg, sizeof(err_msg)) != ESP_OK) {
                ok = false;
            }
        } else if (!reply_buf) {
            snprintf(err_msg, sizeof(err_msg), "PSRAM 内存不足");
            ok = false;
        }

        free(jpg_buf);
        free(wav_buf);

        uint32_t lat_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000ULL);

        if (ok && reply_buf) {
            ESP_LOGI(TAG, "AI Reply (%lu ms): %s", (unsigned long)lat_ms, reply_buf);

            lock_ai();
            s_st.req_count++;
            s_st.last_latency_ms = lat_ms;
            s_st.live_stage[0] = '\0';
            snprintf(s_st.last_reply, sizeof(s_st.last_reply), "%s", reply_buf);
            sanitize_lvgl_utf8(s_st.last_reply);
            snprintf(s_st.status_note, sizeof(s_st.status_note), "回答完成 %.1f秒 (%.40s)",
                     (float)lat_ms / 1000.0f, active_display_model(cfg.model));
            s_st.reply_seq++;
            unlock_ai();

            /* Speak reply: native Omni 24kHz PCM first, otherwise Cloud TTS / chime */
            int64_t t_tts0 = esp_timer_get_time();
            if (omni_pcm && omni_pcm_len > 256) {
                ESP_LOGI(TAG, "Playing Omni native voice reply (%.1f KB @ 24kHz) on 8-ohm speaker!",
                         (float)omni_pcm_len / 1024.0f);
                lock_ai();
                s_st.state = AI_STATE_SPEAKING;
                unlock_ai();
                if (audio_engine_play_tts_buffer(omni_pcm, omni_pcm_len, 24000) != ESP_OK) {
                    audio_engine_play_ai_ready();
                }
            } else {
                call_tts_and_speak(&cfg, reply_buf);
            }

            {
                e2e_latency_t e2e_c;
                memset(&e2e_c, 0, sizeof(e2e_c));
                e2e_c.streaming = false;
                e2e_c.llm_ms = lat_ms;
                e2e_c.tts_first_ms = (uint32_t)((esp_timer_get_time() - t_tts0) / 1000ULL);
                e2e_c.ttfa_ms = lat_ms + e2e_c.tts_first_ms;
                e2e_c.total_ms = e2e_c.ttfa_ms;
                snprintf(e2e_c.model, sizeof(e2e_c.model), "%.31s", active_display_model(cfg.model));
                sys_profiler_record_e2e(&e2e_c);
            }

            lock_ai();
            s_st.state = AI_STATE_IDLE;
            s_st.busy = false;
            unlock_ai();
            s_hf_cooldown_until_us = esp_timer_get_time() + 900000LL;
        } else {
            ESP_LOGW(TAG, "AI Request Error: %s", err_msg);
            lock_ai();
            s_st.state = AI_STATE_ERROR;
            s_st.busy = false;
            s_st.last_latency_ms = lat_ms;
            s_st.live_stage[0] = '\0';
            snprintf(s_st.status_note, sizeof(s_st.status_note), "请求出错（请查看下方提示）");
            snprintf(s_st.last_reply, sizeof(s_st.last_reply), "[错误] %s", err_msg);
            sanitize_lvgl_utf8(s_st.last_reply);
            s_st.reply_seq++;
            unlock_ai();
        }

        free(omni_pcm);
        free(reply_buf);
    }
}

/* ==================== Public API ==================== */

esp_err_t ai_brain_start(void)
{
    if (!s_lock)  s_lock = xSemaphoreCreateMutex();
    if (!s_job_q) s_job_q = xQueueCreate(3, sizeof(ai_job_t));
    if (!s_lock || !s_job_q) return ESP_ERR_NO_MEM;

    /* ai_worker_task never touches NVS/SPI flash — place its 10KB stack in 32MB PSRAM to free internal SRAM for lwIP sockets */
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(ai_worker_task, "ai_brain", 10240, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(ai_worker_task, "ai_brain", 10240, NULL, 4, NULL, 0);
    }
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void ai_brain_get_status(ai_status_t *out)
{
    if (!out) return;
    lock_ai();
    *out = s_st;
    unlock_ai();
}

void ai_brain_get_config(ai_config_t *out)
{
    if (!out) return;
    lock_ai();
    *out = s_cfg;
    unlock_ai();
}

esp_err_t ai_brain_save_config(const ai_config_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;

    ai_config_t next = *cfg;
    lock_ai();
    if (strcmp(next.api_key, "__KEEP__") == 0) {
        snprintf(next.api_key, sizeof(next.api_key), "%s", s_cfg.api_key);
    }
    if (strcmp(next.stt_api_key, "__KEEP__") == 0) {
        snprintf(next.stt_api_key, sizeof(next.stt_api_key), "%s", s_cfg.stt_api_key);
    }
    if (strcmp(next.tts_api_key, "__KEEP__") == 0) {
        snprintf(next.tts_api_key, sizeof(next.tts_api_key), "%s", s_cfg.tts_api_key);
    }
    if (next.system_prompt[0] == '\0') {
        snprintf(next.system_prompt, sizeof(next.system_prompt), "%s", s_cfg.system_prompt);
    }
    s_cfg = next;
    refresh_config_flags_locked();
    snprintf(s_st.status_note, sizeof(s_st.status_note),
             s_st.configured ? "配置已保存！就绪 (%.36s)" : "已保存（尚未填 API Key）",
             s_cfg.model);
    unlock_ai();

    nvs_handle_t h;
    esp_err_t err = nvs_open(AI_NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, AI_NVS_KEY_CFG, &next, sizeof(ai_config_t));
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Saved AI config to NVS (model=%s, configured=%d, err=%s)",
             next.model, (int)s_st.configured, esp_err_to_name(err));
    return err;
}

esp_err_t ai_brain_ask_text(const char *prompt, bool with_vision)
{
    if (!s_job_q) return ESP_ERR_INVALID_STATE;
    ai_job_t job = {0};
    job.type = with_vision ? AI_JOB_VISION_TEXT : AI_JOB_TEXT;
    if (prompt && prompt[0] != '\0') {
        snprintf(job.prompt, sizeof(job.prompt), "%s", prompt);
    } else {
        snprintf(job.prompt, sizeof(job.prompt),
                 with_vision ? "请用2句简明中文描述你从摄像头画面里看到了什么。"
                             : "你好 P4-Jarvis！请用一句简短中文打个招呼。");
    }
    return xQueueSend(s_job_q, &job, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t ai_brain_toggle_voice_ask(bool with_vision)
{
    if (!s_job_q) return ESP_ERR_INVALID_STATE;

    lock_ai();
    if (s_st.busy) {
        unlock_ai();
        return ESP_ERR_INVALID_STATE;
    }
    bool was_rec = s_st.voice_recording;
    bool prev_vis = s_st.voice_with_vision;
    if (!was_rec) {
        s_st.voice_recording = true;
        s_st.voice_with_vision = with_vision;
        s_st.state = AI_STATE_RECORDING_VOICE;
        snprintf(s_st.status_note, sizeof(s_st.status_note),
                 with_vision ? "正在录音... 说完再点一次即可【拍照并发送】！"
                             : "正在录音... 说完再点一次即可发送给 AI！");
        unlock_ai();
        audio_engine_start_record();
        return ESP_OK;
    } else {
        s_st.voice_recording = false;
        unlock_ai();
        audio_engine_stop_record();
        /* Brief delay so final 20ms I2S frame flushes into PSRAM */
        vTaskDelay(pdMS_TO_TICKS(60));
        ai_job_t job = {
            .type = prev_vis ? AI_JOB_VOICE_VISION : AI_JOB_VOICE,
        };
        return xQueueSend(s_job_q, &job, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
    }
}

void ai_brain_cancel_voice(void)
{
    lock_ai();
    bool was = s_st.voice_recording;
    s_st.voice_recording = false;
    s_hf_recording = false;
    if (was && !s_st.busy) {
        s_st.state = AI_STATE_IDLE;
        snprintf(s_st.status_note, sizeof(s_st.status_note), "已取消语音录音");
    }
    unlock_ai();
    if (was) {
        audio_engine_stop_record();
    }
}

void ai_brain_set_handsfree(bool enable)
{
    lock_ai();
    s_st.handsfree_enabled = enable;
    if (!enable && s_hf_recording) {
        s_hf_recording = false;
        s_st.voice_recording = false;
        if (!s_st.busy) s_st.state = AI_STATE_IDLE;
        audio_engine_stop_record();
    }
    if (!s_st.busy && !s_st.voice_recording) {
        snprintf(s_st.status_note, sizeof(s_st.status_note),
                 enable ? "声控待命中（直接喊小P即可唤醒对话）" : "已关闭免按键声控唤醒");
    }
    unlock_ai();
    s_hf_cooldown_until_us = esp_timer_get_time() + 500000LL;
    ESP_LOGI(TAG, "Hands-Free Auto-Voice Wakeup -> %s", enable ? "ON" : "OFF");
}

bool ai_brain_get_handsfree(void)
{
    lock_ai();
    bool en = s_st.handsfree_enabled;
    unlock_ai();
    return en;
}

void ai_brain_set_control_target(ai_control_target_t target)
{
    if (target > AI_TARGET_AUTO) target = AI_TARGET_AUTO;
    s_ctrl_target = target;
    nvs_handle_t h;
    if (esp_ptr_internal(&h) && nvs_open(AI_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "ctrl_tgt", (uint8_t)target);
        nvs_commit(h);
        nvs_close(h);
    }
    const char *label = (target == AI_TARGET_PC) ? "电脑" : (target == AI_TARGET_PHONE ? "平板" : "任意");
    lock_ai();
    snprintf(s_st.status_note, sizeof(s_st.status_note), "控制挡位已切换 -> %s", label);
    unlock_ai();
    if (s_job_q) {
        ai_job_t j = { .type = AI_JOB_SYNC_TARGET };
        xQueueSend(s_job_q, &j, 0);
    }
    ESP_LOGI(TAG, "Control Target switched -> %s", label);
}

ai_control_target_t ai_brain_get_control_target(void)
{
    return s_ctrl_target;
}

void ai_brain_set_engine_mode(ai_engine_mode_t mode)
{
    if (mode > AI_ENGINE_MUSE) mode = AI_ENGINE_XIAOP;
    s_engine_mode = mode;
    nvs_handle_t h;
    if (esp_ptr_internal(&h) && nvs_open(AI_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "eng_mode", (uint8_t)mode);
        nvs_commit(h);
        nvs_close(h);
    }
    const char *label = (mode == AI_ENGINE_MUSE) ? "Muse" : "小P本地";
    lock_ai();
    snprintf(s_st.active_model, sizeof(s_st.active_model), "%s", active_display_model(s_cfg.model));
    snprintf(s_st.status_note, sizeof(s_st.status_note), "AI 引擎已切换 -> %s", label);
    unlock_ai();
    if (s_job_q) {
        ai_job_t j = { .type = AI_JOB_SYNC_ENGINE };
        xQueueSend(s_job_q, &j, 0);
    }
    ESP_LOGI(TAG, "AI Engine switched -> %s", label);
}

ai_engine_mode_t ai_brain_get_engine_mode(void)
{
    return s_engine_mode;
}

esp_err_t ai_brain_test_connection(void)
{
    if (!s_job_q) return ESP_ERR_INVALID_STATE;
    ai_job_t job = {
        .type = AI_JOB_TEST,
    };
    snprintf(job.prompt, sizeof(job.prompt),
             "请用一句简短欢快的中文回复，确认 P4-Jarvis 多模态 AI 大脑已成功上线。");
    return xQueueSend(s_job_q, &job, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void ai_brain_set_live_stage(const char *stage, int state_hint)
{
    lock_ai();
    if (stage && stage[0] != '\0') {
        snprintf(s_st.live_stage, sizeof(s_st.live_stage), "%s", stage);
        sanitize_lvgl_utf8(s_st.live_stage);
        snprintf(s_st.status_note, sizeof(s_st.status_note), "%.95s", s_st.live_stage);
        if (state_hint == 1) s_st.state = AI_STATE_RECORDING_VOICE;
        else if (state_hint == 2) s_st.state = AI_STATE_THINKING;
        else if (state_hint == 3) s_st.state = AI_STATE_CAPTURING_PHOTO;
    } else {
        s_st.live_stage[0] = '\0';
        if (state_hint == 0 && !s_st.busy) {
            s_st.state = AI_STATE_IDLE;
        }
    }
    unlock_ai();
}
