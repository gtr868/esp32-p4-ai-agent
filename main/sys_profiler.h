#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_system.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILER_MAX_TASKS 10

typedef struct {
    char name[16];
    int8_t core_id;            /* 0, 1, or -1 (no affinity) */
    uint8_t priority;
    uint8_t cpu_pct;           /* 0..100% of one core */
    uint32_t stack_hwm_bytes;  /* Remaining minimum free stack watermark (bytes) */
} profiler_task_info_t;

typedef struct {
    uint32_t seq;
    uint32_t stt_ms;           /* Local SenseVoice / Cloud ASR latency */
    uint32_t ttft_ms;          /* LLM Time-To-First-Token */
    uint32_t llm_ms;           /* Total LLM generation / tool execution time */
    uint32_t tts_first_ms;     /* First clause TTS synthesis latency */
    uint32_t ttfa_ms;          /* End-to-End Time-To-First-Audio (Wake/Stop -> Speaker opens!) */
    uint32_t total_ms;         /* Complete turn duration */
    bool streaming;            /* True when single-pass chunked streaming pipeline was used */
    bool barge_in;             /* True if interrupted mid-sentence by full-duplex barge-in */
    char model[32];
} e2e_latency_t;

typedef struct {
    uint32_t boot_count;
    uint32_t panic_count;
    uint32_t wdt_count;
    uint32_t brownout_count;
    uint32_t prev_uptime_sec;
    esp_reset_reason_t last_reset_reason;
    char reset_reason_zh[32];
} crash_blackbox_t;

typedef struct {
    uint32_t uptime_sec;
    uint8_t core0_cpu_pct;     /* Real FreeRTOS Core 0 utilization (0..100%) */
    uint8_t core1_cpu_pct;     /* Real FreeRTOS Core 1 utilization (0..100%) */
    uint16_t task_count;
    uint32_t iram_free_kb;
    uint32_t iram_largest_kb;
    uint32_t iram_min_kb;
    uint8_t iram_frag_pct;     /* 100 - largest*100/free */
    uint32_t psram_free_kb;
    uint32_t psram_largest_kb;
    uint32_t psram_total_kb;
    uint8_t top_task_count;
    profiler_task_info_t top_tasks[PROFILER_MAX_TASKS];
    e2e_latency_t last_e2e;
    uint32_t e2e_samples;
    uint32_t avg_ttfa_ms;
    uint32_t avg_stt_ms;
    uint32_t streaming_turns;
    crash_blackbox_t blackbox;
} sys_profiler_snapshot_t;

/**
 * @brief Initialize crash blackbox (RTC_NOINIT + NVS counters).
 *        MUST be called from internal-SRAM-stack app_main() before PSRAM tasks start.
 */
void sys_profiler_init(void);

/**
 * @brief Sample FreeRTOS dual-core CPU utilization, task stack high-water marks,
 *        and internal/PSRAM heap fragmentation. Safe to call at 1Hz from any task.
 */
void sys_profiler_sample(void);

/**
 * @brief Record a completed AI voice/text turn's end-to-end latency breakdown.
 */
void sys_profiler_record_e2e(const e2e_latency_t *rec);

/**
 * @brief Thread-safe snapshot for 10.1" UI and GET /api/profiler HTTP endpoint.
 */
void sys_profiler_get_snapshot(sys_profiler_snapshot_t *out);

#ifdef __cplusplus
}
#endif
