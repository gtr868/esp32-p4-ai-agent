#include "audio_engine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/i2s_std.h"
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "esp_ns.h"
#include "esp_vad.h"
#include "esp_agc.h"
#include "esp_aec.h"
#include "esp_aec_models.h"
#include "offline_sr.h"

/* Bind slim ESP32-P4 PIE SIMD SR_AEC s16 engine (zero multi-MB neural AECNet bloat) */
extern const esp_aec_iface_t esp_aec_sr_s16;
const esp_aec_iface_t *esp_aec_handle_from_mode(aec_mode_t mode)
{
    (void)mode;
    return &esp_aec_sr_s16;
}

static const char *TAG = "AUDIO_ENG";

#define FRAME_SAMPLES       320 /* 20ms @ 16kHz */
#define MAX_REC_SAMPLES     (AUDIO_SAMPLE_RATE * AUDIO_MAX_RECORD_SEC)
#define ECHO_DELAY_SAMPLES  5600 /* 0.35s @ 16kHz (prevents acoustic feedback howl) */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef enum {
    ACMD_NONE = 0,
    ACMD_PLAY_CHIME,
    ACMD_PLAY_SHUTTER,
    ACMD_PLAY_AI_READY,
    ACMD_PLAY_MELODY,
    ACMD_TOGGLE_REC,
    ACMD_START_REC,
    ACMD_STOP_REC,
    ACMD_PLAY_REC,
    ACMD_PLAY_TTS,
    ACMD_PLAY_FILE,
    ACMD_TOGGLE_ECHO,
    ACMD_STOP,
} audio_cmd_t;

static SemaphoreHandle_t s_lock = NULL;
static SemaphoreHandle_t s_tts_lock = NULL;
static audio_status_t s_st = {
    .ready = false,
    .mode = AUDIO_MODE_MONITOR,
    .volume = 72,
    .mic_gain_db = 30,
};

static volatile audio_cmd_t s_pending_cmd = ACMD_NONE;
static volatile bool s_barge_in_flag = false;
static volatile int s_pending_vol = -1;
static volatile int s_pending_gain = -1;

static esp_codec_dev_handle_t s_codec = NULL;
static ns_handle_t s_sr_ns = NULL;
static vad_handle_t s_sr_vad = NULL;
static void *s_sr_agc = NULL;
static aec_handle_t *s_sr_aec = NULL;
static int s_sr_aec_chunk = 0;
static int16_t *s_aec_mic_buf = NULL;
static int16_t *s_aec_ref_buf = NULL;
static int16_t *s_aec_out_buf = NULL;
static int16_t *s_rec_buf = NULL;
static uint32_t s_rec_samples = 0;
static int16_t *s_echo_ring = NULL;
static int16_t *s_tts_buf = NULL;
static uint32_t s_tts_samples = 0;
static char s_play_file_path[256] = {0};

#define STREAM_CAPACITY 32768
static int16_t *s_stream;
static uint32_t s_session;
static size_t s_read, s_used;
static bool s_buffering;
static bool s_tts_stream_lowlat;
static bool s_tts_stream_eof;
static TickType_t s_last_packet;

static void lock_st(void)
{
    if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock_st(void)
{
    if (s_lock) xSemaphoreGive(s_lock);
}

static void init_esp_sr_afe_dsp(void)
{
    /* 1. ESP-SR WebRTC Noise Suppression (strictly 10ms = 160 samples @ 16kHz per call) */
    s_sr_ns = ns_create(10);
    /* 2. ESP-SR WebRTC Acoustic Voice Activity Detector (rejects fan/taps/hum) */
    s_sr_vad = vad_create(VAD_MODE_2);
    /* 3. ESP-SR Digital Automatic Gain Control + Anti-Clipping Limiter */
    s_sr_agc = esp_agc_open(AGC_MODE_2, AUDIO_SAMPLE_RATE);
    if (s_sr_agc) {
        set_agc_config(s_sr_agc, 12, 1, -3);
    }
    /* 4. ESP-SR Full-Duplex Acoustic Echo Cancellation + NLP (allocated in 32MB PSRAM!) */
    aec_config_t aec_cfg = {
        .mic_num = 1,
        .ref_num = 1,
        .out_num = 1,
        .filter_length = 4,
        .sample_rate = AUDIO_SAMPLE_RATE,
        .caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
        .mode = AEC_MODE_FD_LOW_COST,
        .nlp_level = AEC_NLP_LEVEL_AGGR,
    };
    s_sr_aec = aec_create_from_config(&aec_cfg);
    if (s_sr_aec) {
        s_sr_aec_chunk = aec_get_chunksize(s_sr_aec);
        if (s_sr_aec_chunk > 0 && s_sr_aec_chunk <= 1024) {
            s_aec_mic_buf = heap_caps_aligned_calloc(16, s_sr_aec_chunk, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            s_aec_ref_buf = heap_caps_aligned_calloc(16, s_sr_aec_chunk, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            s_aec_out_buf = heap_caps_aligned_calloc(16, s_sr_aec_chunk, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!s_aec_mic_buf || !s_aec_ref_buf || !s_aec_out_buf) {
                aec_destroy(s_sr_aec);
                s_sr_aec = NULL;
                s_sr_aec_chunk = 0;
            }
        }
    }

    lock_st();
    s_st.sr_ns_ready  = (s_sr_ns != NULL);
    s_st.sr_vad_ready = (s_sr_vad != NULL);
    s_st.sr_agc_ready = (s_sr_agc != NULL);
    s_st.sr_aec_ready = (s_sr_aec != NULL);
    unlock_st();

    ESP_LOGI(TAG, "ESP-SR Audio Front-End Ready: NS=%d VAD=%d AGC=%d AEC=%d (chunk=%d)",
             s_sr_ns != NULL, s_sr_vad != NULL, s_sr_agc != NULL, s_sr_aec != NULL, s_sr_aec_chunk);
}

static void dsp_clean_mic_frame(const int16_t *in_320, int16_t *out_320)
{
    int16_t tmp[FRAME_SAMPLES];
    const int16_t *src = in_320;
    if (s_sr_ns) {
        /* WebRTC NS operates on strict 10ms (160 samples @ 16kHz) frames */
        ns_process(s_sr_ns, (int16_t *)src, tmp);
        ns_process(s_sr_ns, (int16_t *)(src + 160), tmp + 160);
        src = tmp;
    }
    if (s_sr_agc) {
        /* AGC operates on 10ms (160 samples @ 16kHz) chunks */
        esp_agc_process(s_sr_agc, (short *)src, (short *)out_320, 160, AUDIO_SAMPLE_RATE);
        esp_agc_process(s_sr_agc, (short *)(src + 160), (short *)(out_320 + 160), 160, AUDIO_SAMPLE_RATE);
    } else if (src != out_320) {
        memcpy(out_320, src, FRAME_SAMPLES * sizeof(int16_t));
    }
}

static uint8_t compute_level_0_100(const int16_t *pcm, size_t count)
{
    if (!pcm || count == 0) return 0;

    /* Remove DC bias first, then compute RMS */
    int64_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum += pcm[i];
    }
    int32_t mean = (int32_t)(sum / (int64_t)count);

    uint64_t sq = 0;
    for (size_t i = 0; i < count; i++) {
        int32_t d = (int32_t)pcm[i] - mean;
        sq += (uint64_t)(d * d);
    }
    double rms = sqrt((double)sq / (double)count);

    /* Logarithmic perceptual mapping (noise floor ~40 -> 0%, loud speech ~9000 -> 100%) */
    if (rms < 35.0) return 0;
    double db = 20.0 * log10(rms / 35.0); /* 0..~48 dB */
    int pct = (int)(db * 2.15);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return (uint8_t)pct;
}

esp_err_t audio_stream_update(uint32_t session, const char *action, const int16_t *samples, size_t count)
{
    esp_err_t result = ESP_OK;
    lock_st();
    if (!s_st.ready || !session || !s_stream) {
        result = ESP_ERR_INVALID_STATE;
    } else if (strcmp(action, "start") == 0 && (!s_session || s_session == session)) {
        s_session = session;
        s_used = s_read = 0;
        s_buffering = true;
        s_tts_stream_lowlat = false;
        s_tts_stream_eof = false;
        s_pending_cmd = ACMD_STOP; /* Interrupt any previous clip. */
        s_last_packet = xTaskGetTickCount();
    } else if (s_session != session) {
        result = ESP_ERR_INVALID_STATE;
    } else if (strcmp(action, "stop") == 0) {
        s_session = 0;
        s_used = 0;
        s_tts_stream_lowlat = false;
        s_tts_stream_eof = false;
    } else if (strcmp(action, "pcm") == 0 && samples && count && count <= STREAM_CAPACITY) {
        size_t write = (s_read + s_used) % STREAM_CAPACITY;
        size_t first = STREAM_CAPACITY - write;
        if (first > count) first = count;
        memcpy(s_stream + write, samples, first * sizeof(*samples));
        memcpy(s_stream, samples + first, (count - first) * sizeof(*samples));
        s_used += count;
        if (s_used > STREAM_CAPACITY) {
            s_read = (s_read + s_used - STREAM_CAPACITY) % STREAM_CAPACITY;
            s_used = STREAM_CAPACITY;
        }
        s_last_packet = xTaskGetTickCount();
    } else {
        result = ESP_ERR_INVALID_ARG;
    }
    unlock_st();
    return result;
}

static bool next_stream_frame(int16_t *frame)
{
    lock_st();
    if (xTaskGetTickCount() - s_last_packet > pdMS_TO_TICKS(4000)) s_session = 0;
    if (!s_session) {
        if (s_st.mode == AUDIO_MODE_TAB_STREAM) {
            s_st.mode = AUDIO_MODE_MONITOR;
            snprintf(s_st.note, sizeof(s_st.note), "网页音频已停止");
        }
        unlock_st();
        return false;
    }
    if (s_st.mode != AUDIO_MODE_TAB_STREAM) {
        s_st.mode = AUDIO_MODE_TAB_STREAM;
        snprintf(s_st.note, sizeof(s_st.note),
                 s_tts_stream_lowlat ? "流式 AI 语音边收边播中..." : "正在播放电脑网页音频");
    }
    size_t prebuf = s_tts_stream_lowlat ? (FRAME_SAMPLES * 3U) : (FRAME_SAMPLES * 20U);
    if (s_used >= prebuf || (s_tts_stream_eof && s_used > 0)) s_buffering = false;
    size_t count = s_buffering ? 0 : (s_used < FRAME_SAMPLES ? s_used : FRAME_SAMPLES);
    if (count < FRAME_SAMPLES && !s_tts_stream_eof) s_buffering = true;
    for (size_t i = 0; i < count; i++) {
        frame[i] = s_stream[s_read];
        s_read = (s_read + 1) % STREAM_CAPACITY;
    }
    s_used -= count;
    memset(frame + count, 0, (FRAME_SAMPLES - count) * sizeof(*frame));
    if (s_tts_stream_eof && s_used == 0) {
        s_session = 0;
        s_tts_stream_lowlat = false;
        s_tts_stream_eof = false;
    }
    unlock_st();
    return true;
}

esp_err_t audio_engine_tts_stream_begin(uint32_t session)
{
    if (!session) return ESP_ERR_INVALID_ARG;
    lock_st();
    if (!s_st.ready || !s_stream) {
        unlock_st();
        return ESP_ERR_INVALID_STATE;
    }
    s_session = session;
    s_read = 0;
    s_used = 0;
    s_buffering = true;
    s_tts_stream_lowlat = true;
    s_tts_stream_eof = false;
    s_barge_in_flag = false;
    s_pending_cmd = ACMD_STOP;
    s_last_packet = xTaskGetTickCount();
    unlock_st();
    return ESP_OK;
}

esp_err_t audio_engine_tts_stream_feed(uint32_t session, const int16_t *samples, size_t count)
{
    if (!session || !samples || count == 0) return ESP_OK;
    size_t offset = 0;
    while (offset < count) {
        if (s_barge_in_flag) {
            lock_st();
            if (s_session == session) {
                s_session = 0;
                s_used = 0;
                s_tts_stream_lowlat = false;
                s_tts_stream_eof = false;
            }
            unlock_st();
            return ESP_ERR_INVALID_STATE;
        }
        lock_st();
        if (s_session != session || !s_stream) {
            unlock_st();
            return ESP_ERR_INVALID_STATE;
        }
        size_t free_sp = (STREAM_CAPACITY > s_used) ? (STREAM_CAPACITY - s_used) : 0;
        if (free_sp < FRAME_SAMPLES) {
            s_last_packet = xTaskGetTickCount();
            unlock_st();
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        size_t chunk = count - offset;
        if (chunk > free_sp) chunk = free_sp;
        size_t write = (s_read + s_used) % STREAM_CAPACITY;
        size_t first = STREAM_CAPACITY - write;
        if (first > chunk) first = chunk;
        memcpy(s_stream + write, samples + offset, first * sizeof(int16_t));
        if (chunk > first) {
            memcpy(s_stream, samples + offset + first, (chunk - first) * sizeof(int16_t));
        }
        s_used += chunk;
        s_last_packet = xTaskGetTickCount();
        unlock_st();
        offset += chunk;
    }
    return ESP_OK;
}

void audio_engine_tts_stream_finish(uint32_t session, bool drain_wait)
{
    if (!session) return;
    lock_st();
    if (s_session == session) {
        s_tts_stream_eof = true;
        s_buffering = false;
        s_last_packet = xTaskGetTickCount();
    }
    unlock_st();

    if (!drain_wait) return;
    int64_t t_end = esp_timer_get_time() + 15000000LL;
    while (esp_timer_get_time() < t_end) {
        if (s_barge_in_flag) {
            lock_st();
            if (s_session == session) {
                s_session = 0;
                s_used = 0;
                s_tts_stream_lowlat = false;
                s_tts_stream_eof = false;
            }
            unlock_st();
            return;
        }
        lock_st();
        bool active = (s_session == session && s_used > 0);
        if (active) s_last_packet = xTaskGetTickCount();
        unlock_st();
        if (!active) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void push_visualizer_bar(uint8_t level, bool vad)
{
    lock_st();
    s_st.mic_level = level;
    s_st.voice_active = vad;
    memmove(&s_st.bars[0], &s_st.bars[1], AUDIO_VIS_BARS - 1);
    s_st.bars[AUDIO_VIS_BARS - 1] = level;
    unlock_st();
}

static esp_err_t init_es8311_full_duplex(void)
{
    ESP_ERROR_CHECK(bsp_i2c_init());
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();
    if (!i2c_bus) {
        ESP_LOGE(TAG, "I2C bus handle is NULL");
        return ESP_FAIL;
    }

    /* 1. Initialize I2S0 full-duplex 16kHz / 16-bit / Mono */
    i2s_chan_handle_t tx_chan = NULL;
    i2s_chan_handle_t rx_chan = NULL;
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan_cfg, &tx_chan, &rx_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(err));
        return err;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = BSP_I2S_MCLK,
            .bclk = BSP_I2S_SCLK,
            .ws   = BSP_I2S_LCLK,
            .dout = BSP_I2S_DOUT,
            .din  = BSP_I2S_DSIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };

    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_chan, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx_chan));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx_chan, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(rx_chan));

    audio_codec_i2s_cfg_t i2s_data_cfg = {
        .port = I2S_NUM_0,
        .tx_handle = tx_chan,
        .rx_handle = rx_chan,
    };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_data_cfg);
    if (!data_if) return ESP_FAIL;

    /* 2. ES8311 I2C control + GPIO 53 PA enable */
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = BSP_I2C_NUM,
        .addr = ES8311_CODEC_DEFAULT_ADDR,
        .bus_handle = i2c_bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (!ctrl_if) return ESP_FAIL;

    esp_codec_dev_hw_gain_t hw_gain = {
        .pa_voltage = 5.0f,
        .codec_dac_voltage = 3.3f,
    };

    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = ctrl_if,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin = BSP_POWER_AMP_IO,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
        .invert_mclk = false,
        .invert_sclk = false,
        .hw_gain = hw_gain,
    };
    const audio_codec_if_t *codec_if = es8311_codec_new(&es8311_cfg);
    if (!codec_if) return ESP_FAIL;

    esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    s_codec = esp_codec_dev_new(&dev_cfg);
    if (!s_codec) return ESP_FAIL;

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 1,
        .sample_rate = AUDIO_SAMPLE_RATE,
    };
    err = esp_codec_dev_open(s_codec, &fs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_codec_dev_set_out_vol(s_codec, s_st.volume);
    esp_codec_dev_set_in_gain(s_codec, (float)s_st.mic_gain_db);
    ESP_LOGI(TAG, "ES8311 Full-Duplex Ready! 16kHz 16-bit Mono | PA=GPIO%d | Vol=%d%% | MicGain=%ddB",
             BSP_POWER_AMP_IO, s_st.volume, s_st.mic_gain_db);
    return ESP_OK;
}

static void play_synth_notes(const float *freqs, const uint16_t *durs_ms, size_t note_cnt, const char *label)
{
    lock_st();
    s_st.mode = AUDIO_MODE_PLAYING_TONE;
    snprintf(s_st.note, sizeof(s_st.note), "%s", label);
    unlock_st();

    int16_t frame[FRAME_SAMPLES];
    int16_t silence[FRAME_SAMPLES] = {0};

    for (size_t n = 0; n < note_cnt; n++) {
        if (s_pending_cmd != ACMD_NONE) break;

        if (s_pending_vol >= 0) {
            int v = s_pending_vol;
            s_pending_vol = -1;
            esp_codec_dev_set_out_vol(s_codec, v);
            lock_st();
            s_st.volume = v;
            unlock_st();
        }

        uint32_t total = (uint32_t)((AUDIO_SAMPLE_RATE * (uint32_t)durs_ms[n]) / 1000U);
        double phase = 0.0;
        double step = 2.0 * M_PI * (double)freqs[n] / (double)AUDIO_SAMPLE_RATE;
        uint32_t produced = 0;

        while (produced < total && s_pending_cmd == ACMD_NONE) {
            size_t chunk = (total - produced > FRAME_SAMPLES) ? FRAME_SAMPLES : (total - produced);
            for (size_t i = 0; i < chunk; i++) {
                uint32_t idx = produced + i;
                /* Smooth attack (15ms) and exponential decay envelope -> warm bell-like synth */
                double env = 1.0;
                if (idx < 240) {
                    env = (double)idx / 240.0;
                } else {
                    double rem = (double)(total - idx) / (double)(total - 240 + 1);
                    env = rem * rem;
                }
                double s = sin(phase) + 0.25 * sin(phase * 2.0);
                frame[i] = (int16_t)(s * env * 13500.0);
                phase += step;
            }
            if (chunk < FRAME_SAMPLES) {
                memset(&frame[chunk], 0, (FRAME_SAMPLES - chunk) * sizeof(int16_t));
            }
            esp_codec_dev_write(s_codec, frame, sizeof(frame));
            uint8_t lvl = compute_level_0_100(frame, FRAME_SAMPLES);
            push_visualizer_bar(lvl, false);
            produced += chunk;
        }
    }

    /* Flush brief silence so speaker rests cleanly without click */
    esp_codec_dev_write(s_codec, silence, sizeof(silence));

    lock_st();
    s_st.mode = AUDIO_MODE_MONITOR;
    snprintf(s_st.note, sizeof(s_st.note), "就绪（麦克风实时监听中）");
    unlock_st();
}

static void play_jarvis_chime_impl(void)
{
    /* Warm sci-fi Jarvis boot/ack chime: C5 - E5 - G5 - C6 */
    static const float freqs[]    = { 523.25f, 659.25f, 783.99f, 1046.50f };
    static const uint16_t durs[]  = { 110,     110,     120,     320 };
    play_synth_notes(freqs, durs, 4, "播放 Jarvis 科幻提示音...");
}

static void play_shutter_click_impl(void)
{
    /* Crisp two-stage mechanical shutter click (ka-chick!) */
    static const float freqs[]    = { 1650.0f, 920.0f };
    static const uint16_t durs[]  = { 35,      55 };
    play_synth_notes(freqs, durs, 2, "咔嚓！快门声");
}

static void play_ai_ready_impl(void)
{
    /* Futuristic 3-note AI reply ready chime */
    static const float freqs[]    = { 659.25f, 880.00f, 1318.51f };
    static const uint16_t durs[]  = { 90,      90,      210 };
    play_synth_notes(freqs, durs, 3, "AI 回复已到达！");
}

static void play_tts_clip_impl(void)
{
    if (!s_tts_lock) return;
    xSemaphoreTake(s_tts_lock, portMAX_DELAY);
    int16_t *buf = s_tts_buf;
    uint32_t total = s_tts_samples;
    s_tts_buf = NULL;
    s_tts_samples = 0;
    xSemaphoreGive(s_tts_lock);

    if (!buf || total == 0) return;

    ESP_LOGI(TAG, "Playing AI TTS voice: %lu samples (%.2fs) on 8-ohm speaker",
             (unsigned long)total, (float)total / AUDIO_SAMPLE_RATE);

    lock_st();
    s_st.mode = AUDIO_MODE_PLAYING_REC;
    snprintf(s_st.note, sizeof(s_st.note), "Jarvis AI 语音播报中...");
    unlock_st();

    int16_t silence[FRAME_SAMPLES] = {0};
    static int16_t barge_mic[FRAME_SAMPLES];
    uint32_t offset = 0;
    int barge_hits = 0;
    int aec_fill = 0;
    s_barge_in_flag = false;
    while (offset < total && s_pending_cmd == ACMD_NONE) {
        if (s_pending_vol >= 0) {
            int v = s_pending_vol;
            s_pending_vol = -1;
            esp_codec_dev_set_out_vol(s_codec, v);
            lock_st();
            s_st.volume = v;
            unlock_st();
        }
        size_t chunk = (total - offset > FRAME_SAMPLES) ? FRAME_SAMPLES : (total - offset);
        int16_t out_frame[FRAME_SAMPLES];
        memcpy(out_frame, &buf[offset], chunk * sizeof(int16_t));
        if (chunk < FRAME_SAMPLES) {
            memset(&out_frame[chunk], 0, (FRAME_SAMPLES - chunk) * sizeof(int16_t));
        }
        esp_codec_dev_write(s_codec, out_frame, sizeof(out_frame));
        uint8_t spk_lvl = compute_level_0_100(out_frame, FRAME_SAMPLES);
        push_visualizer_bar(spk_lvl, spk_lvl > 18);
        offset += chunk;

        /* Full-duplex Voice Barge-In powered by ESP-SR AEC (Acoustic Echo Cancellation) + WebRTC VAD!
         * Feeds speaker reference (out_frame) + live MEMS mic (barge_mic) into ESP-SR AEC to subtract
         * speaker echo cleanly, enabling whisper-quiet interruption while talking! */
        if (esp_codec_dev_read(s_codec, barge_mic, sizeof(barge_mic)) == ESP_OK) {
            bool triggered_this_frame = false;
            if (s_sr_aec && s_sr_aec_chunk > 0 && s_aec_mic_buf && s_aec_ref_buf && s_aec_out_buf) {
                int pos = 0;
                while (pos < FRAME_SAMPLES) {
                    int take = s_sr_aec_chunk - aec_fill;
                    if (take > FRAME_SAMPLES - pos) take = FRAME_SAMPLES - pos;
                    memcpy(s_aec_mic_buf + aec_fill, barge_mic + pos, (size_t)take * sizeof(int16_t));
                    memcpy(s_aec_ref_buf + aec_fill, out_frame + pos, (size_t)take * sizeof(int16_t));
                    aec_fill += take;
                    pos += take;
                    if (aec_fill >= s_sr_aec_chunk) {
                        aec_process(s_sr_aec, s_aec_mic_buf, s_aec_ref_buf, s_aec_out_buf);
                        aec_fill = 0;
                        if (offset >= (AUDIO_SAMPLE_RATE * 3U) / 10U) {
                            uint8_t near_lvl = compute_level_0_100(s_aec_out_buf, (size_t)s_sr_aec_chunk);
                            bool vad_hit = true;
                            if (s_sr_vad && s_sr_aec_chunk >= 320) {
                                vad_hit = (vad_process(s_sr_vad, s_aec_out_buf, AUDIO_SAMPLE_RATE, 20) == VAD_SPEECH);
                            } else if (s_sr_vad && s_sr_aec_chunk >= 160) {
                                vad_hit = (vad_process(s_sr_vad, s_aec_out_buf, AUDIO_SAMPLE_RATE, 10) == VAD_SPEECH);
                            }
                            if ((vad_hit && near_lvl >= 32) || near_lvl >= 54) {
                                triggered_this_frame = true;
                            }
                        }
                    }
                }
            } else if (offset >= (AUDIO_SAMPLE_RATE * 3U) / 10U) {
                uint8_t mic_lvl = compute_level_0_100(barge_mic, FRAME_SAMPLES);
                bool louder_than_echo = (mic_lvl >= 54 && mic_lvl > ((spk_lvl * 3U) / 4U + 14U));
                bool gap_interrupt    = (spk_lvl < 15 && mic_lvl >= 34);
                triggered_this_frame = (louder_than_echo || gap_interrupt);
            }

            if (offset >= (AUDIO_SAMPLE_RATE * 3U) / 10U) {
                if (triggered_this_frame) {
                    barge_hits++;
                    if (barge_hits >= 3) {
                        ESP_LOGI(TAG, "ESP-SR AEC Voice BARGE-IN detected! (spk=%u%%) -> stopping TTS immediately",
                                 (unsigned)spk_lvl);
                        s_barge_in_flag = true;
                        break;
                    }
                } else {
                    barge_hits = 0;
                }
            }
        }
    }

    esp_codec_dev_write(s_codec, silence, sizeof(silence));
    free(buf);

    lock_st();
    s_st.mode = AUDIO_MODE_MONITOR;
    snprintf(s_st.note, sizeof(s_st.note), "就绪（麦克风实时监听中）");
    unlock_st();
}

static void play_scale_melody_impl(void)
{
    /* Crisp 8-note major scale */
    static const float freqs[]    = { 523.25f, 587.33f, 659.25f, 698.46f, 783.99f, 880.00f, 987.77f, 1046.50f };
    static const uint16_t durs[]  = { 180,     180,     180,     180,     180,     180,     180,     380 };
    play_synth_notes(freqs, durs, 8, "播放 8 音阶喇叭测试...");
}

static void play_recorded_clip_impl(void)
{
    if (!s_rec_buf || s_rec_samples == 0) {
        lock_st();
        snprintf(s_st.note, sizeof(s_st.note), "暂无录音，请先点击 [开始录音]！");
        unlock_st();
        return;
    }

    ESP_LOGI(TAG, "Playing back %lu samples (%.2fs) from PSRAM",
             (unsigned long)s_rec_samples, (float)s_rec_samples / AUDIO_SAMPLE_RATE);

    lock_st();
    s_st.mode = AUDIO_MODE_PLAYING_REC;
    s_st.play_ms = 0;
    snprintf(s_st.note, sizeof(s_st.note), "正在回放你的录音...");
    unlock_st();

    int16_t silence[FRAME_SAMPLES] = {0};
    uint32_t offset = 0;

    while (offset < s_rec_samples && s_pending_cmd == ACMD_NONE) {
        if (s_pending_vol >= 0) {
            int v = s_pending_vol;
            s_pending_vol = -1;
            esp_codec_dev_set_out_vol(s_codec, v);
            lock_st();
            s_st.volume = v;
            unlock_st();
        }

        size_t chunk = (s_rec_samples - offset > FRAME_SAMPLES) ? FRAME_SAMPLES : (s_rec_samples - offset);
        int16_t out_frame[FRAME_SAMPLES];
        memcpy(out_frame, &s_rec_buf[offset], chunk * sizeof(int16_t));
        if (chunk < FRAME_SAMPLES) {
            memset(&out_frame[chunk], 0, (FRAME_SAMPLES - chunk) * sizeof(int16_t));
        }

        esp_codec_dev_write(s_codec, out_frame, sizeof(out_frame));
        uint8_t lvl = compute_level_0_100(out_frame, FRAME_SAMPLES);
        offset += chunk;

        lock_st();
        s_st.play_ms = (offset * 1000U) / AUDIO_SAMPLE_RATE;
        s_st.mic_level = lvl;
        s_st.voice_active = (lvl > 20);
        memmove(&s_st.bars[0], &s_st.bars[1], AUDIO_VIS_BARS - 1);
        s_st.bars[AUDIO_VIS_BARS - 1] = lvl;
        unlock_st();
    }

    esp_codec_dev_write(s_codec, silence, sizeof(silence));

    lock_st();
    s_st.mode = AUDIO_MODE_MONITOR;
    s_st.play_ms = 0;
    snprintf(s_st.note, sizeof(s_st.note), "回放结束（已保存 %.1f秒）",
             (float)s_rec_samples / AUDIO_SAMPLE_RATE);
    unlock_st();
}

static __attribute__((noinline)) void play_wav_file_impl(void)
{
    static char path[256];
    static int16_t out_frame[FRAME_SAMPLES];
    static int16_t stereo_tmp[FRAME_SAMPLES * 2];
    static int16_t silence[FRAME_SAMPLES];
    memset(silence, 0, sizeof(silence));

    lock_st();
    snprintf(path, sizeof(path), "%s", s_play_file_path);
    unlock_st();
    if (!path[0]) return;

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        ESP_LOGE(TAG, "Cannot open audio file: %s", path);
        lock_st();
        s_st.mode = AUDIO_MODE_MONITOR;
        snprintf(s_st.note, sizeof(s_st.note), "无法打开本地音频文件");
        unlock_st();
        return;
    }

    /* Parse RIFF/WAVE header if present */
    uint8_t hdr[12] = {0};
    uint16_t channels = 1;
    uint32_t rate = AUDIO_SAMPLE_RATE;
    if (fread(hdr, 1, 12, fp) == 12 &&
        memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "WAVE", 4) == 0) {
        uint8_t ch[8];
        while (fread(ch, 1, 8, fp) == 8) {
            uint32_t csz = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) | ((uint32_t)ch[6] << 16) | ((uint32_t)ch[7] << 24);
            if (memcmp(ch, "fmt ", 4) == 0 && csz >= 16) {
                uint8_t fmt[16];
                if (fread(fmt, 1, 16, fp) == 16) {
                    channels = (uint16_t)fmt[2] | ((uint16_t)fmt[3] << 8);
                    rate = (uint32_t)fmt[4] | ((uint32_t)fmt[5] << 8) | ((uint32_t)fmt[6] << 16) | ((uint32_t)fmt[7] << 24);
                }
                if (csz > 16) fseek(fp, (long)(csz - 16), SEEK_CUR);
            } else if (memcmp(ch, "data", 4) == 0) {
                break;
            } else {
                fseek(fp, (long)(csz + (csz & 1)), SEEK_CUR);
            }
        }
    } else {
        fseek(fp, 0, SEEK_SET);
    }

    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    ESP_LOGI(TAG, "Streaming local WAV: %s (rate=%lu ch=%u)", base, (unsigned long)rate, channels);

    lock_st();
    s_st.mode = AUDIO_MODE_PLAYING_REC;
    s_st.play_ms = 0;
    snprintf(s_st.note, sizeof(s_st.note), "本地播放: %.40s", base);
    unlock_st();

    uint32_t played_samples = 0;

    while (s_pending_cmd == ACMD_NONE) {
        if (s_pending_vol >= 0) {
            int v = s_pending_vol;
            s_pending_vol = -1;
            esp_codec_dev_set_out_vol(s_codec, v);
            lock_st();
            s_st.volume = v;
            unlock_st();
        }
        size_t got_samples = 0;
        if (channels == 2) {
            size_t got = fread(stereo_tmp, sizeof(int16_t) * 2, FRAME_SAMPLES, fp);
            if (got == 0) break;
            for (size_t i = 0; i < got; i++) {
                out_frame[i] = (int16_t)(((int32_t)stereo_tmp[i * 2] + (int32_t)stereo_tmp[i * 2 + 1]) / 2);
            }
            got_samples = got;
        } else {
            got_samples = fread(out_frame, sizeof(int16_t), FRAME_SAMPLES, fp);
            if (got_samples == 0) break;
        }
        if (got_samples < FRAME_SAMPLES) {
            memset(&out_frame[got_samples], 0, (FRAME_SAMPLES - got_samples) * sizeof(int16_t));
        }

        esp_codec_dev_write(s_codec, out_frame, sizeof(out_frame));
        uint8_t lvl = compute_level_0_100(out_frame, FRAME_SAMPLES);
        played_samples += (uint32_t)got_samples;

        lock_st();
        s_st.play_ms = (played_samples * 1000U) / (rate ? rate : AUDIO_SAMPLE_RATE);
        s_st.mic_level = lvl;
        s_st.voice_active = (lvl > 20);
        memmove(&s_st.bars[0], &s_st.bars[1], AUDIO_VIS_BARS - 1);
        s_st.bars[AUDIO_VIS_BARS - 1] = lvl;
        unlock_st();
    }

    fclose(fp);
    esp_codec_dev_write(s_codec, silence, sizeof(silence));

    lock_st();
    s_st.mode = AUDIO_MODE_MONITOR;
    s_st.play_ms = 0;
    snprintf(s_st.note, sizeof(s_st.note), "本地播放结束（%.36s）", base);
    unlock_st();
    ESP_LOGI(TAG, "Finished streaming local WAV: %s (%.1fs)", base, (float)played_samples / (rate ? rate : AUDIO_SAMPLE_RATE));
}

static void audio_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "=== Stage 3 Audio Engine Starting (Core %d) ===", xPortGetCoreID());

    s_rec_buf = heap_caps_calloc(MAX_REC_SAMPLES, sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_stream = heap_caps_malloc(STREAM_CAPACITY * sizeof(*s_stream), MALLOC_CAP_SPIRAM);
    s_echo_ring = heap_caps_calloc(ECHO_DELAY_SAMPLES, sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!s_rec_buf || !s_echo_ring) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM audio buffers");
        vTaskDelete(NULL);
        return;
    }

    if (init_es8311_full_duplex() != ESP_OK) {
        lock_st();
        s_st.ready = false;
        snprintf(s_st.note, sizeof(s_st.note), "ES8311 初始化失败！");
        unlock_st();
        vTaskDelete(NULL);
        return;
    }

    /* Initialize ESP-SR Audio Front-End (NS + VAD + AGC + AEC);
     * offline_sr_init() is called in app_main() on internal SRAM stack so spi_flash_mmap is cache-safe! */
    init_esp_sr_afe_dsp();

    lock_st();
    s_st.ready = true;
    s_st.mode = AUDIO_MODE_MONITOR;
    snprintf(s_st.note, sizeof(s_st.note),
             s_st.sr_aec_ready ? "ES8311 + ESP-SR (降噪/回声消除/VAD) 就绪"
                               : "ES8311 已就绪（麦克风监听中）");
    unlock_st();

    /* Soft startup chime so user immediately hears the 8-ohm speaker come online! */
    vTaskDelay(pdMS_TO_TICKS(300));
    play_jarvis_chime_impl();

    int16_t rx_frame[FRAME_SAMPLES];
    int16_t clean_frame[FRAME_SAMPLES];
    int16_t tx_frame[FRAME_SAMPLES];
    int16_t silence[FRAME_SAMPLES] = {0};
    uint32_t echo_pos = 0;
    uint32_t vad_hold = 0;

    while (1) {
        /* 1. Apply hardware volume / mic gain updates */
        if (s_pending_vol >= 0) {
            int v = s_pending_vol;
            s_pending_vol = -1;
            esp_codec_dev_set_out_vol(s_codec, v);
            lock_st();
            s_st.volume = v;
            unlock_st();
            ESP_LOGI(TAG, "Speaker volume -> %d%%", v);
        }
        if (s_pending_gain >= 0) {
            int g = s_pending_gain;
            s_pending_gain = -1;
            esp_codec_dev_set_in_gain(s_codec, (float)g);
            lock_st();
            s_st.mic_gain_db = g;
            unlock_st();
            ESP_LOGI(TAG, "Mic PGA gain -> %d dB", g);
        }

        /* 2. Handle commands */
        if (next_stream_frame(tx_frame)) {
            s_pending_cmd = ACMD_NONE;
            esp_codec_dev_write(s_codec, tx_frame, sizeof(tx_frame));
            continue;
        }
        audio_cmd_t cmd = s_pending_cmd;
        s_pending_cmd = ACMD_NONE;

        if (cmd == ACMD_STOP) {
            esp_codec_dev_write(s_codec, silence, sizeof(silence));
            lock_st();
            s_st.mode = AUDIO_MODE_MONITOR;
            snprintf(s_st.note, sizeof(s_st.note), "已停止（麦克风监听中）");
            unlock_st();
        } else if (cmd == ACMD_PLAY_CHIME) {
            play_jarvis_chime_impl();
            continue;
        } else if (cmd == ACMD_PLAY_SHUTTER) {
            play_shutter_click_impl();
            continue;
        } else if (cmd == ACMD_PLAY_AI_READY) {
            play_ai_ready_impl();
            continue;
        } else if (cmd == ACMD_PLAY_MELODY) {
            play_scale_melody_impl();
            continue;
        } else if (cmd == ACMD_PLAY_REC) {
            play_recorded_clip_impl();
            continue;
        } else if (cmd == ACMD_PLAY_TTS) {
            play_tts_clip_impl();
            continue;
        } else if (cmd == ACMD_PLAY_FILE) {
            play_wav_file_impl();
            continue;
        } else if (cmd == ACMD_START_REC) {
            lock_st();
            s_rec_samples = 0;
            s_st.rec_ms = 0;
            s_st.mode = AUDIO_MODE_RECORDING;
            snprintf(s_st.note, sizeof(s_st.note), "正在聆听你的语音...");
            unlock_st();
            ESP_LOGI(TAG, "AI Voice Recording STARTED -> PSRAM");
        } else if (cmd == ACMD_STOP_REC) {
            lock_st();
            if (s_st.mode == AUDIO_MODE_RECORDING) {
                s_st.mode = AUDIO_MODE_MONITOR;
                snprintf(s_st.note, sizeof(s_st.note), "已录完语音 (%.1f秒)",
                         (float)s_rec_samples / AUDIO_SAMPLE_RATE);
            }
            unlock_st();
            ESP_LOGI(TAG, "AI Voice Recording STOPPED (%.2fs)",
                     (float)s_rec_samples / AUDIO_SAMPLE_RATE);
        } else if (cmd == ACMD_TOGGLE_REC) {
            lock_st();
            bool was_rec = (s_st.mode == AUDIO_MODE_RECORDING);
            if (was_rec) {
                s_st.mode = AUDIO_MODE_MONITOR;
                snprintf(s_st.note, sizeof(s_st.note), "已录 %.1f秒，点 [回放录音] 试听",
                         (float)s_rec_samples / AUDIO_SAMPLE_RATE);
            } else {
                s_rec_samples = 0;
                s_st.rec_ms = 0;
                s_st.mode = AUDIO_MODE_RECORDING;
                snprintf(s_st.note, sizeof(s_st.note), "正在录音...（最长10秒）");
            }
            unlock_st();
            ESP_LOGI(TAG, "%s", was_rec ? "Recording stopped" : "Recording started -> PSRAM");
        } else if (cmd == ACMD_TOGGLE_ECHO) {
            lock_st();
            bool was_echo = (s_st.mode == AUDIO_MODE_ECHO);
            if (was_echo) {
                s_st.mode = AUDIO_MODE_MONITOR;
                snprintf(s_st.note, sizeof(s_st.note), "回声已关闭（监听中）");
            } else {
                memset(s_echo_ring, 0, ECHO_DELAY_SAMPLES * sizeof(int16_t));
                echo_pos = 0;
                s_st.mode = AUDIO_MODE_ECHO;
                snprintf(s_st.note, sizeof(s_st.note), "0.35秒回声实时开启，请说话！");
            }
            unlock_st();
            if (was_echo) {
                esp_codec_dev_write(s_codec, silence, sizeof(silence));
            } else {
                /* Prime 1 silence frame into TX DMA so full-duplex echo never underruns */
                esp_codec_dev_write(s_codec, silence, sizeof(silence));
            }
            ESP_LOGI(TAG, "Echo mode -> %s", was_echo ? "OFF" : "ON (0.35s delay)");
        }

        /* 3. Read 20ms live microphone frame from ES8311 ADC -> ESP-SR NS + AGC + WebRTC VAD */
        if (esp_codec_dev_read(s_codec, rx_frame, sizeof(rx_frame)) == ESP_OK) {
            dsp_clean_mic_frame(rx_frame, clean_frame);
            uint8_t lvl = compute_level_0_100(clean_frame, FRAME_SAMPLES);
            bool sr_speech = s_sr_vad ? (vad_process(s_sr_vad, clean_frame, AUDIO_SAMPLE_RATE, 20) == VAD_SPEECH) : true;
            if ((sr_speech && lvl >= 20) || lvl >= 40) {
                vad_hold = 12; /* ~240ms voice hangover */
            } else if (vad_hold > 0) {
                vad_hold--;
            }
            bool vad = (vad_hold > 0);
            push_visualizer_bar(lvl, vad);

            lock_st();
            audio_mode_t cur_mode = s_st.mode;
            unlock_st();

            /* Feed cleaned NS+AGC audio into 0ms offline WakeNet9 + MultiNet7 engine! */
            offline_sr_feed_pcm(clean_frame, cur_mode == AUDIO_MODE_MONITOR || cur_mode == AUDIO_MODE_RECORDING);

            if (cur_mode == AUDIO_MODE_RECORDING) {
                uint32_t room = MAX_REC_SAMPLES - s_rec_samples;
                uint32_t copy = (room > FRAME_SAMPLES) ? FRAME_SAMPLES : room;
                if (copy > 0) {
                    memcpy(&s_rec_buf[s_rec_samples], clean_frame, copy * sizeof(int16_t));
                    s_rec_samples += copy;
                    lock_st();
                    s_st.rec_ms = (s_rec_samples * 1000U) / AUDIO_SAMPLE_RATE;
                    unlock_st();
                }
                if (s_rec_samples >= MAX_REC_SAMPLES) {
                    lock_st();
                    s_st.mode = AUDIO_MODE_MONITOR;
                    snprintf(s_st.note, sizeof(s_st.note), "已录满 10秒，点 [回放录音] 试听");
                    unlock_st();
                    ESP_LOGI(TAG, "Max 10s recording complete");
                }
            } else if (cur_mode == AUDIO_MODE_ECHO) {
                /* 0.35s delayed echo with mild 0.65x attenuation -> fun, clean, zero howl */
                for (size_t i = 0; i < FRAME_SAMPLES; i++) {
                    int16_t delayed = s_echo_ring[echo_pos];
                    tx_frame[i] = (int16_t)((delayed * 3) / 4);
                    s_echo_ring[echo_pos] = rx_frame[i];
                    echo_pos = (echo_pos + 1) % ECHO_DELAY_SAMPLES;
                }
                esp_codec_dev_write(s_codec, tx_frame, sizeof(tx_frame));
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

/* ==================== Public API ==================== */

esp_err_t audio_engine_start(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) return ESP_ERR_NO_MEM;
    }
    if (!s_tts_lock) {
        s_tts_lock = xSemaphoreCreateMutex();
        if (!s_tts_lock) return ESP_ERR_NO_MEM;
    }

    lock_st();
    snprintf(s_st.note, sizeof(s_st.note), "正在初始化 ES8311...");
    unlock_st();

    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(audio_worker_task, "audio_eng", 12288, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCore(audio_worker_task, "audio_eng", 8192, NULL, 5, NULL, 0);
    }
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void audio_engine_get_status(audio_status_t *out)
{
    if (!out) return;
    lock_st();
    *out = s_st;
    unlock_st();
}

void audio_player_command(player_action_t action)
{
    lock_st();
    s_st.player_actions[s_st.player_seq % PLAYER_HISTORY] = (uint8_t)action;
    s_st.player_seq++;
    unlock_st();
}

void audio_engine_play_chime(void)     { s_pending_cmd = ACMD_PLAY_CHIME; }
void audio_engine_play_shutter(void)   { s_pending_cmd = ACMD_PLAY_SHUTTER; }
void audio_engine_play_ai_ready(void)  { s_pending_cmd = ACMD_PLAY_AI_READY; }
void audio_engine_play_melody(void)    { s_pending_cmd = ACMD_PLAY_MELODY; }
void audio_engine_toggle_record(void)  { s_pending_cmd = ACMD_TOGGLE_REC; }
void audio_engine_start_record(void)   { s_pending_cmd = ACMD_START_REC; }
void audio_engine_stop_record(void)    { s_pending_cmd = ACMD_STOP_REC; }
void audio_engine_play_recording(void) { s_pending_cmd = ACMD_PLAY_REC; }
esp_err_t audio_engine_play_file(const char *path)
{
    if (!path || !path[0]) return ESP_ERR_INVALID_ARG;
    lock_st();
    s_session = 0;
    s_used = 0;
    snprintf(s_play_file_path, sizeof(s_play_file_path), "%s", path);
    s_pending_cmd = ACMD_PLAY_FILE;
    unlock_st();
    return ESP_OK;
}
void audio_engine_toggle_echo(void)    { s_pending_cmd = ACMD_TOGGLE_ECHO; }
void audio_engine_stop(void)
{
    lock_st();
    s_session = 0;
    s_used = 0;
    s_pending_cmd = ACMD_STOP;
    unlock_st();
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

esp_err_t audio_engine_export_wav(uint8_t **out_wav, size_t *out_len, uint32_t *out_ms)
{
    if (!out_wav || !out_len) return ESP_ERR_INVALID_ARG;
    *out_wav = NULL;
    *out_len = 0;
    if (out_ms) *out_ms = 0;

    lock_st();
    uint32_t samples = s_rec_samples;
    if (samples > MAX_REC_SAMPLES) samples = MAX_REC_SAMPLES;
    if (!s_rec_buf || samples < (AUDIO_SAMPLE_RATE / 10)) {
        unlock_st();
        return ESP_ERR_NOT_FOUND;
    }

    /* Trim dead trailing silence (keep 160ms tail) -> faster upload & faster STT! */
    uint32_t trim_end = samples;
    while (trim_end > (AUDIO_SAMPLE_RATE / 4) + FRAME_SAMPLES) {
        uint8_t blk_lvl = compute_level_0_100(&s_rec_buf[trim_end - FRAME_SAMPLES], FRAME_SAMPLES);
        if (blk_lvl >= 14) break;
        trim_end -= FRAME_SAMPLES;
    }
    trim_end += (AUDIO_SAMPLE_RATE * 160U) / 1000U;
    if (trim_end > samples) trim_end = samples;
    samples = trim_end;

    uint32_t data_bytes = samples * 2U;
    size_t total_bytes = 44U + data_bytes;
    uint8_t *wav = (uint8_t *)heap_caps_malloc(total_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!wav) {
        unlock_st();
        return ESP_ERR_NO_MEM;
    }

    /* Standard 44-byte RIFF/WAVE header: 16kHz, 16-bit signed PCM, Mono */
    memcpy(wav + 0,  "RIFF", 4);
    put_le32(wav + 4,  36U + data_bytes);
    memcpy(wav + 8,  "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4);
    put_le32(wav + 16, 16U);
    put_le16(wav + 20, 1U);                   /* PCM */
    put_le16(wav + 22, 1U);                   /* Mono */
    put_le32(wav + 24, AUDIO_SAMPLE_RATE);    /* 16000 Hz */
    put_le32(wav + 28, AUDIO_SAMPLE_RATE * 2U);
    put_le16(wav + 32, 2U);                   /* BlockAlign */
    put_le16(wav + 34, 16U);                  /* BitsPerSample */
    memcpy(wav + 36, "data", 4);
    put_le32(wav + 40, data_bytes);
    memcpy(wav + 44, s_rec_buf, data_bytes);
    unlock_st();

    *out_wav = wav;
    *out_len = total_bytes;
    if (out_ms) *out_ms = (samples * 1000U) / AUDIO_SAMPLE_RATE;
    return ESP_OK;
}

esp_err_t audio_engine_play_tts_buffer(const uint8_t *data, size_t len, uint32_t default_rate)
{
    if (!data || len < 64 || !s_tts_lock) return ESP_ERR_INVALID_ARG;

    uint32_t src_rate = default_rate ? default_rate : 24000U;
    uint16_t channels = 1;
    const uint8_t *pcm_bytes = data;
    size_t pcm_len = len;

    /* Auto-parse RIFF/WAVE header if present (works with WAV responses from SiliconFlow/OpenAI/etc.) */
    if (len >= 44 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0) {
        size_t pos = 12;
        bool found_data = false;
        while (pos + 8 <= len) {
            uint32_t csz = get_le32(data + pos + 4);
            if (memcmp(data + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= len) {
                channels = get_le16(data + pos + 10);
                uint32_t r = get_le32(data + pos + 12);
                if (r >= 8000 && r <= 48000) src_rate = r;
            } else if (memcmp(data + pos, "data", 4) == 0) {
                pcm_bytes = data + pos + 8;
                size_t avail = len - (pos + 8);
                pcm_len = (csz > 0 && csz <= avail) ? csz : avail;
                found_data = true;
                break;
            }
            if (csz == 0 || pos + 8 + csz > len) break;
            pos += 8 + csz + (csz & 1U);
        }
        if (!found_data) {
            pcm_bytes = data + 44;
            pcm_len = len - 44;
        }
    }

    if (channels < 1 || channels > 2) channels = 1;
    size_t src_frames = pcm_len / (2U * channels);
    if (src_frames < 16) return ESP_ERR_INVALID_SIZE;

    /* Linear resample to native 16kHz Mono in PSRAM (cap at 30 seconds) */
    uint32_t dst_samples = (uint32_t)(((uint64_t)src_frames * AUDIO_SAMPLE_RATE) / src_rate);
    if (dst_samples > AUDIO_SAMPLE_RATE * 30U) dst_samples = AUDIO_SAMPLE_RATE * 30U;
    if (dst_samples == 0) return ESP_ERR_INVALID_SIZE;

    int16_t *out = (int16_t *)heap_caps_malloc(dst_samples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) return ESP_ERR_NO_MEM;

    const int16_t *src = (const int16_t *)pcm_bytes;
    double step = (double)src_rate / (double)AUDIO_SAMPLE_RATE;
    for (uint32_t i = 0; i < dst_samples; i++) {
        double fpos = (double)i * step;
        size_t idx0 = (size_t)fpos;
        size_t idx1 = (idx0 + 1 < src_frames) ? (idx0 + 1) : idx0;
        double frac = fpos - (double)idx0;

        int32_t s0 = (channels == 2) ? (((int32_t)src[idx0 * 2] + src[idx0 * 2 + 1]) / 2) : src[idx0];
        int32_t s1 = (channels == 2) ? (((int32_t)src[idx1 * 2] + src[idx1 * 2 + 1]) / 2) : src[idx1];
        out[i] = (int16_t)((double)s0 * (1.0 - frac) + (double)s1 * frac);
    }

    xSemaphoreTake(s_tts_lock, portMAX_DELAY);
    if (s_tts_buf) free(s_tts_buf);
    s_tts_buf = out;
    s_tts_samples = dst_samples;
    xSemaphoreGive(s_tts_lock);

    s_pending_cmd = ACMD_PLAY_TTS;
    return ESP_OK;
}

void audio_engine_set_volume(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    s_pending_vol = vol;
}

void audio_engine_set_mic_gain(int gain_db)
{
    if (gain_db < 0) gain_db = 0;
    if (gain_db > 42) gain_db = 42;
    s_pending_gain = gain_db;
}

bool audio_engine_consume_barge_in(void)
{
    if (s_barge_in_flag) {
        s_barge_in_flag = false;
        return true;
    }
    return false;
}

bool audio_engine_is_speaking(void)
{
    audio_cmd_t cmd = s_pending_cmd;
    if (cmd == ACMD_PLAY_CHIME || cmd == ACMD_PLAY_SHUTTER ||
        cmd == ACMD_PLAY_AI_READY || cmd == ACMD_PLAY_MELODY ||
        cmd == ACMD_PLAY_REC || cmd == ACMD_PLAY_TTS) {
        return true;
    }
    lock_st();
    bool spk = (s_session || s_st.mode == AUDIO_MODE_PLAYING_REC ||
                s_st.mode == AUDIO_MODE_PLAYING_TONE ||
                s_st.mode == AUDIO_MODE_ECHO);
    unlock_st();
    return spk;
}
