#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int  (*get_brightness)(void);
    void (*set_brightness)(int brightness);
    void (*open_dpp_qr)(void);
    void (*set_standby)(bool enable);
    void (*set_dark_mode)(bool enable);
} offline_sr_hw_cb_t;

typedef struct {
    bool models_mounted;
    bool wn_ready;
    bool mn_ready;
    bool listening_cmd;
    char active_wake_word[32];
    char wake_label[32];
    uint32_t wake_count;
    uint32_t cmd_count;
    int last_cmd_id;
    char last_cmd_text[48];
    char note[96];
} offline_sr_status_t;

/**
 * @brief Register hardware callbacks for offline voice commands (brightness / DPP QR).
 */
void offline_sr_set_hw_callbacks(const offline_sr_hw_cb_t *cbs);

/**
 * @brief Initialize ESP-SR WakeNet9 + MultiNet7 (mn7_cn) from the 'model' Flash partition.
 *        Gracefully stays dormant if srmodels.bin is not flashed yet.
 */
esp_err_t offline_sr_init(void);

/**
 * @brief Feed 20ms (320 samples @ 16kHz) cleaned (NS+AGC) PCM from audio_engine.
 *        Runs WakeNet9 (0ms local wakeup) and 6-second MultiNet7 offline command window.
 */
void offline_sr_feed_pcm(const int16_t *pcm_320, bool allow_detect);

/**
 * @brief Switch active offline WakeNet9 wake word: "nihaoxiaozhi" | "jarvis" | "hilexin".
 */
esp_err_t offline_sr_set_wake_word(const char *key);

/**
 * @brief Atomically consume a 0ms offline wake-word trigger (for ai_brain hands-free mode).
 */
bool offline_sr_consume_wake(char *out_label, size_t sz);

/**
 * @brief Returns true if a local offline MultiNet7 command was just executed in the last 1.5s
 *        (lets ai_brain skip redundant cloud STT for locally handled commands).
 */
bool offline_sr_recently_handled_cmd(void);

/**
 * @brief Thread-safe snapshot of offline WakeNet9 + MultiNet7 status.
 */
void offline_sr_get_status(offline_sr_status_t *out);

#ifdef __cplusplus
}
#endif
