#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AI_STATE_IDLE = 0,
    AI_STATE_CAPTURING_PHOTO,
    AI_STATE_RECORDING_VOICE,
    AI_STATE_TRANSCRIBING,
    AI_STATE_THINKING,
    AI_STATE_SPEAKING,
    AI_STATE_ERROR,
} ai_state_t;

typedef struct {
    char chat_url[192];
    char api_key[160];
    char model[64];
    char stt_url[192];
    char stt_api_key[160];
    char stt_model[64];
    char tts_url[192];
    char tts_api_key[160];
    char tts_model[64];
    char tts_voice[64];
    char system_prompt[256];
    bool native_audio_llm;
    bool auto_speak_tts;
} ai_config_t;

typedef struct {
    ai_state_t state;
    bool busy;
    bool configured;
    bool has_api_key;
    bool stt_ready;
    bool tts_ready;
    bool voice_recording;
    bool voice_with_vision;
    bool handsfree_enabled;
    uint32_t req_count;
    uint32_t reply_seq;
    uint32_t last_latency_ms;
    char active_model[64];
    char status_note[96];
    char live_stage[128];
    char last_prompt[256];
    char last_reply[1024];
} ai_status_t;

/**
 * @brief Start Stage 5 Multimodal AI Brain worker task on Core 0 and load NVS config.
 */
esp_err_t ai_brain_start(void);

/**
 * @brief Thread-safe snapshot of AI brain runtime state and latest reply.
 */
void ai_brain_get_status(ai_status_t *out);

/**
 * @brief Thread-safe read of current AI configuration.
 */
void ai_brain_get_config(ai_config_t *out);

/**
 * @brief Update AI configuration and persist to NVS Flash.
 *        If a secret field (api_key/stt_api_key/tts_api_key) equals "__KEEP__", existing value is kept.
 */
esp_err_t ai_brain_save_config(const ai_config_t *cfg);

/**
 * @brief Ask AI with optional live OV5647 photo capture (Vision + Text or Text-only).
 */
esp_err_t ai_brain_ask_text(const char *prompt, bool with_vision);

/**
 * @brief Toggle on-board MEMS microphone voice capture for AI (Tap to start speaking, tap again to send!).
 */
esp_err_t ai_brain_toggle_voice_ask(bool with_vision);

/**
 * @brief Run a quick 1-click API connectivity self-test.
 */
esp_err_t ai_brain_test_connection(void);

/**
 * @brief Stop any active voice recording cleanly without sending.
 */
void ai_brain_cancel_voice(void);

/**
 * @brief Enable or disable Hands-Free Auto-Voice Wakeup (VAD + wake-word filtered voice chat).
 */
void ai_brain_set_handsfree(bool enable);

/**
 * @brief Push real-time live agent activity text (e.g. "正在打开淘宝中...", "正在加入购物车中...") to the 10.1" screen.
 */
void ai_brain_set_live_stage(const char *stage, int state_hint);
bool ai_brain_get_handsfree(void);

typedef enum {
    AI_TARGET_PC = 0,
    AI_TARGET_PHONE = 1,
    AI_TARGET_AUTO = 2,
} ai_control_target_t;

void ai_brain_set_control_target(ai_control_target_t target);
ai_control_target_t ai_brain_get_control_target(void);

typedef enum {
    AI_ENGINE_XIAOP = 0,
    AI_ENGINE_MUSE  = 1,
} ai_engine_mode_t;

void ai_brain_set_engine_mode(ai_engine_mode_t mode);
ai_engine_mode_t ai_brain_get_engine_mode(void);

#ifdef __cplusplus
}
#endif
