#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_SAMPLE_RATE       16000
#define AUDIO_MAX_RECORD_SEC    10
#define AUDIO_VIS_BARS          20
#define PLAYER_HISTORY 8
typedef enum { PLAYER_PC = 1, PLAYER_BOARD, PLAYER_RANDOM, PLAYER_PREV, PLAYER_TOGGLE, PLAYER_NEXT,
               PLAYER_PAUSE, PLAYER_RESUME, PLAYER_STOP } player_action_t;
void audio_player_command(player_action_t action);

typedef enum {
    AUDIO_MODE_MONITOR = 0,   /* Continuous mic VU meter & VAD */
    AUDIO_MODE_RECORDING,     /* Recording voice into 32MB PSRAM */
    AUDIO_MODE_PLAYING_REC,   /* Playing back recorded voice */
    AUDIO_MODE_PLAYING_TONE,  /* Playing synth chime / melody */
    AUDIO_MODE_ECHO,          /* Real-time 0.35s voice echo (zero howling!) */
    AUDIO_MODE_TAB_STREAM,
} audio_mode_t;

typedef struct {
    bool ready;
    audio_mode_t mode;
    int volume;               /* 0..100 */
    int mic_gain_db;          /* 18, 24, 30, 36 */
    uint8_t mic_level;        /* 0..100 live RMS level */
    bool voice_active;        /* ESP-SR WebRTC VAD + energy voice detection */
    bool sr_ns_ready;         /* ESP-SR Noise Suppression active */
    bool sr_vad_ready;        /* ESP-SR WebRTC Acoustic VAD active */
    bool sr_agc_ready;        /* ESP-SR Automatic Gain Control active */
    bool sr_aec_ready;        /* ESP-SR Full-Duplex AEC active */
    uint32_t rec_ms;          /* Current recorded duration in ms */
    uint32_t play_ms;         /* Current playback position in ms */
    uint8_t bars[AUDIO_VIS_BARS]; /* 0..100 scrolling waveform/energy bars */
    char note[64];
    uint32_t player_seq;
    uint8_t player_actions[PLAYER_HISTORY];
} audio_status_t;

/**
 * @brief Start full-duplex ES8311 + NS4150B PA + I2S 16kHz audio task on Core 0.
 */
esp_err_t audio_engine_start(void);

/**
 * @brief Thread-safe snapshot of live audio engine status & visualizer bars.
 */
void audio_engine_get_status(audio_status_t *out);

/**
 * @brief Returns true while the speaker is playing TTS/chime/recording or has a playback queued.
 *        Used by Hands-Free Auto-Voice Wakeup to prevent speaker acoustic echo self-triggering.
 */
bool audio_engine_is_speaking(void);

/**
 * @brief Atomically checks and clears the full-duplex voice barge-in flag.
 *        Returns true when the user spoke loudly over TTS playback to interrupt Jarvis.
 */
bool audio_engine_consume_barge_in(void);

/**
 * @brief Play soft sci-fi Jarvis chime through the 8-ohm 2W speaker.
 */
void audio_engine_play_chime(void);

/**
 * @brief Play a crisp camera shutter click sound when taking a photo.
 */
void audio_engine_play_shutter(void);

/**
 * @brief Play a futuristic 3-note chime when Jarvis AI finishes answering.
 */
void audio_engine_play_ai_ready(void);

/**
 * @brief Play clear 8-note C-major scale melody to test speaker clarity.
 */
void audio_engine_play_melody(void);

/**
 * @brief Start or stop recording voice from onboard MEMS microphone into PSRAM (up to 10s).
 */
void audio_engine_toggle_record(void);

/**
 * @brief Explicitly start or stop microphone recording into PSRAM (for AI Voice Ask).
 */
void audio_engine_start_record(void);
void audio_engine_stop_record(void);

/**
 * @brief Export the last recorded microphone clip as a standard 16kHz 16-bit Mono WAV in PSRAM.
 *        Caller must free(*out_wav). Returns ESP_ERR_NOT_FOUND if no clip is recorded yet.
 */
esp_err_t audio_engine_export_wav(uint8_t **out_wav, size_t *out_len, uint32_t *out_ms);

/**
 * @brief Play a PCM or WAV audio buffer (e.g. Cloud TTS reply) through the 8-ohm 2W speaker.
 *        Automatically parses RIFF/WAVE headers or treats raw data as signed 16-bit Mono at default_rate.
 */
esp_err_t audio_engine_play_tts_buffer(const uint8_t *data, size_t len, uint32_t default_rate);

/**
 * @brief Stream a WAV file of unlimited length directly from /sdcard or /usb to the 8-ohm speaker.
 */
esp_err_t audio_engine_play_file(const char *path);

/**
 * @brief Play back the last recorded voice clip from PSRAM.
 */
void audio_engine_play_recording(void);

/**
 * @brief Toggle real-time 0.35s voice echo test (speak -> hear yourself echoed cleanly).
 */
void audio_engine_toggle_echo(void);

/**
 * @brief Stop any active playback/recording/echo and return to monitor mode.
 */
void audio_engine_stop(void);

/* A nonzero session owns the speaker until stop or a network timeout. */
esp_err_t audio_stream_update(uint32_t session, const char *action, const int16_t *samples, size_t count);

/**
 * @brief Ultra-low-latency Chunked Streaming TTS API (60ms jitter prebuffer, zero-drop backpressure,
 *        full-duplex barge-in safe) reusing the PSRAM RingBuffer for <800ms TTFA voice interaction.
 */
esp_err_t audio_engine_tts_stream_begin(uint32_t session);
esp_err_t audio_engine_tts_stream_feed(uint32_t session, const int16_t *samples, size_t count);
void audio_engine_tts_stream_finish(uint32_t session, bool drain_wait);

/**
 * @brief Set hardware ES8311 speaker volume (0..100).
 */
void audio_engine_set_volume(int vol);

/**
 * @brief Set hardware ES8311 microphone gain in dB (e.g., 24, 30, 36).
 */
void audio_engine_set_mic_gain(int gain_db);

#ifdef __cplusplus
}
#endif
