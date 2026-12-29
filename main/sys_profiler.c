#include "sys_profiler.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "SYS_PROF";
#define PROF_NVS_NS      "jarvis_prof"
#define RTC_MAGIC_TOKEN  0x50344A56U /* "P4JV" */

typedef struct {
    uint32_t magic;
    uint32_t uptime_sec;
    uint32_t last_e2e_ttfa_ms;
} rtc_blackbox_t;

static RTC_NOINIT_ATTR rtc_blackbox_t s_rtc_bb;

static portMUX_TYPE s_prof_mux = portMUX_INITIALIZER_UNLOCKED;
static sys_profiler_snapshot_t s_snap;

/* Rolling window for average E2E TTFA / STT */
#define E2E_AVG_WIN 8
static uint32_t s_ttfa_ring[E2E_AVG_WIN];
static uint32_t s_stt_ring[E2E_AVG_WIN];
static uint32_t s_ring_cnt = 0;

#if defined(CONFIG_FREERTOS_USE_TRACE_FACILITY) && defined(CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS)
#define MAX_TRACKED_TASKS 36
typedef struct {
    TaskHandle_t handle;
    uint32_t runtime;
} prev_task_rt_t;

static prev_task_rt_t s_prev_rt[MAX_TRACKED_TASKS];
static int s_prev_rt_cnt = 0;
static uint32_t s_prev_total_rt = 0;
static bool s_rt_primed = false;

static uint32_t lookup_prev_rt(TaskHandle_t h)
{
    for (int i = 0; i < s_prev_rt_cnt; i++) {
        if (s_prev_rt[i].handle == h) return s_prev_rt[i].runtime;
    }
    return 0;
}
#endif

static const char *reset_reason_to_zh(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:  return "正常上电";
        case ESP_RST_SW:       return "软件正常重启";
        case ESP_RST_PANIC:    return "异常保护复位";
        case ESP_RST_INT_WDT:  return "中断看门狗";
        case ESP_RST_TASK_WDT: return "任务看门狗";
        case ESP_RST_WDT:      return "硬件看门狗";
        case ESP_RST_BROWNOUT: return "供电欠压复位";
        case ESP_RST_USB:      return "USB烧录复位";
        default:               return "外部/系统复位";
    }
}

void sys_profiler_init(void)
{
    memset(&s_snap, 0, sizeof(s_snap));
    esp_reset_reason_t reason = esp_reset_reason();
    uint32_t prev_up = 0;
    if (s_rtc_bb.magic == RTC_MAGIC_TOKEN && reason != ESP_RST_POWERON) {
        prev_up = s_rtc_bb.uptime_sec;
    }
    s_rtc_bb.magic = RTC_MAGIC_TOKEN;
    s_rtc_bb.uptime_sec = 0;

    uint32_t boots = 0, panics = 0, wdts = 0, browns = 0;
    nvs_handle_t h;
    if (esp_ptr_internal(&h) && nvs_open(PROF_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u32(h, "boots", &boots);
        nvs_get_u32(h, "panics", &panics);
        nvs_get_u32(h, "wdts", &wdts);
        nvs_get_u32(h, "browns", &browns);

        boots++;
        if (reason == ESP_RST_PANIC) panics++;
        else if (reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT) wdts++;
        else if (reason == ESP_RST_BROWNOUT) browns++;

        nvs_set_u32(h, "boots", boots);
        nvs_set_u32(h, "panics", panics);
        nvs_set_u32(h, "wdts", wdts);
        nvs_set_u32(h, "browns", browns);
        nvs_commit(h);
        nvs_close(h);
    }

    portENTER_CRITICAL(&s_prof_mux);
    s_snap.blackbox.boot_count = boots;
    s_snap.blackbox.panic_count = panics;
    s_snap.blackbox.wdt_count = wdts;
    s_snap.blackbox.brownout_count = browns;
    s_snap.blackbox.prev_uptime_sec = prev_up;
    s_snap.blackbox.last_reset_reason = reason;
    snprintf(s_snap.blackbox.reset_reason_zh, sizeof(s_snap.blackbox.reset_reason_zh),
             "%s", reset_reason_to_zh(reason));
    portEXIT_CRITICAL(&s_prof_mux);

    ESP_LOGI(TAG, "Blackbox Ready: boot=#%lu reason=%s (prev_up=%lus, panic=%lu, wdt=%lu, brown=%lu)",
             (unsigned long)boots, s_snap.blackbox.reset_reason_zh,
             (unsigned long)prev_up, (unsigned long)panics,
             (unsigned long)wdts, (unsigned long)browns);
}

void sys_profiler_sample(void)
{
    uint32_t up_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    s_rtc_bb.uptime_sec = up_sec;

    uint32_t iram_free = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024U);
    uint32_t iram_max  = (uint32_t)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024U);
    uint32_t iram_min  = (uint32_t)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024U);
    uint8_t iram_frag  = (iram_free > 0 && iram_max <= iram_free)
                         ? (uint8_t)(100U - (iram_max * 100U) / iram_free)
                         : 0U;

    uint32_t ps_free   = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024U);
    uint32_t ps_max    = (uint32_t)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024U);
    uint32_t ps_tot    = (uint32_t)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024U);
    uint16_t ntasks    = (uint16_t)uxTaskGetNumberOfTasks();

    uint8_t c0_pct = 0;
    uint8_t c1_pct = 0;
    profiler_task_info_t top[PROFILER_MAX_TASKS];
    uint8_t top_cnt = 0;
    memset(top, 0, sizeof(top));

#if defined(CONFIG_FREERTOS_USE_TRACE_FACILITY) && defined(CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS)
    static TaskStatus_t s_ts_arr[MAX_TRACKED_TASKS];
    uint32_t total_rt = 0;
    UBaseType_t got = uxTaskGetSystemState(s_ts_arr, MAX_TRACKED_TASKS, &total_rt);

    uint32_t delta_total = total_rt - s_prev_total_rt;
    if (s_rt_primed && delta_total > 1000U && got > 0) {
        uint32_t idle0_delta = 0, idle1_delta = 0;
        bool has_idle0 = false, has_idle1 = false;

        /* Temporary per-task cpu% array */
        uint8_t pcts[MAX_TRACKED_TASKS];
        for (UBaseType_t i = 0; i < got; i++) {
            uint32_t prev = lookup_prev_rt(s_ts_arr[i].xHandle);
            uint32_t d = s_ts_arr[i].ulRunTimeCounter - prev;
            uint32_t p = (uint32_t)(((uint64_t)d * 100ULL) / (uint64_t)delta_total);
            if (p > 100U) p = 100U;
            pcts[i] = (uint8_t)p;

            if (strcmp(s_ts_arr[i].pcTaskName, "IDLE0") == 0) {
                idle0_delta = d;
                has_idle0 = true;
            } else if (strcmp(s_ts_arr[i].pcTaskName, "IDLE1") == 0) {
                idle1_delta = d;
                has_idle1 = true;
            }
        }

        if (has_idle0) {
            uint32_t id0 = (uint32_t)(((uint64_t)idle0_delta * 100ULL) / (uint64_t)delta_total);
            c0_pct = (id0 >= 100U) ? 0U : (uint8_t)(100U - id0);
        }
        if (has_idle1) {
            uint32_t id1 = (uint32_t)(((uint64_t)idle1_delta * 100ULL) / (uint64_t)delta_total);
            c1_pct = (id1 >= 100U) ? 0U : (uint8_t)(100U - id1);
        }

        /* Pick top non-IDLE tasks by CPU% (and tie-break by lowest stack watermark) */
        bool used[MAX_TRACKED_TASKS] = {0};
        for (int k = 0; k < PROFILER_MAX_TASKS; k++) {
            int best = -1;
            int best_score = -1;
            for (UBaseType_t i = 0; i < got; i++) {
                if (used[i]) continue;
                if (strncmp(s_ts_arr[i].pcTaskName, "IDLE", 4) == 0) continue;
                int score = (int)pcts[i] * 1000 + (int)s_ts_arr[i].uxCurrentPriority * 10;
                if (score > best_score) {
                    best_score = score;
                    best = (int)i;
                }
            }
            if (best < 0) break;
            used[best] = true;
            snprintf(top[top_cnt].name, sizeof(top[top_cnt].name), "%s", s_ts_arr[best].pcTaskName);
#if defined(CONFIG_FREERTOS_VTASKLIST_INCLUDE_COREID)
            top[top_cnt].core_id = (s_ts_arr[best].xCoreID == tskNO_AFFINITY) ? -1 : (int8_t)s_ts_arr[best].xCoreID;
#else
            top[top_cnt].core_id = -1;
#endif
            top[top_cnt].priority = (uint8_t)s_ts_arr[best].uxCurrentPriority;
            top[top_cnt].cpu_pct = pcts[best];
            top[top_cnt].stack_hwm_bytes = (uint32_t)s_ts_arr[best].usStackHighWaterMark * sizeof(StackType_t);
            top_cnt++;
        }
    }

    s_prev_rt_cnt = (got > MAX_TRACKED_TASKS) ? MAX_TRACKED_TASKS : (int)got;
    for (int i = 0; i < s_prev_rt_cnt; i++) {
        s_prev_rt[i].handle = s_ts_arr[i].xHandle;
        s_prev_rt[i].runtime = s_ts_arr[i].ulRunTimeCounter;
    }
    s_prev_total_rt = total_rt;
    s_rt_primed = true;
#endif

    portENTER_CRITICAL(&s_prof_mux);
    s_snap.uptime_sec = up_sec;
    if (top_cnt > 0) {
        s_snap.core0_cpu_pct = c0_pct;
        s_snap.core1_cpu_pct = c1_pct;
        s_snap.top_task_count = top_cnt;
        memcpy(s_snap.top_tasks, top, sizeof(top));
    }
    s_snap.task_count = ntasks;
    s_snap.iram_free_kb = iram_free;
    s_snap.iram_largest_kb = iram_max;
    s_snap.iram_min_kb = iram_min;
    s_snap.iram_frag_pct = iram_frag;
    s_snap.psram_free_kb = ps_free;
    s_snap.psram_largest_kb = ps_max;
    s_snap.psram_total_kb = ps_tot;
    portEXIT_CRITICAL(&s_prof_mux);
}

void sys_profiler_record_e2e(const e2e_latency_t *rec)
{
    if (!rec) return;
    portENTER_CRITICAL(&s_prof_mux);
    uint32_t next_seq = s_snap.last_e2e.seq + 1U;
    s_snap.last_e2e = *rec;
    s_snap.last_e2e.seq = next_seq;
    if (rec->streaming) s_snap.streaming_turns++;

    if (rec->ttfa_ms > 0) {
        uint32_t idx = s_ring_cnt % E2E_AVG_WIN;
        s_ttfa_ring[idx] = rec->ttfa_ms;
        s_stt_ring[idx] = rec->stt_ms;
        s_ring_cnt++;
        uint32_t n = (s_ring_cnt < E2E_AVG_WIN) ? s_ring_cnt : E2E_AVG_WIN;
        uint64_t sum_ttfa = 0, sum_stt = 0;
        for (uint32_t i = 0; i < n; i++) {
            sum_ttfa += s_ttfa_ring[i];
            sum_stt += s_stt_ring[i];
        }
        s_snap.e2e_samples = s_ring_cnt;
        s_snap.avg_ttfa_ms = (uint32_t)(sum_ttfa / n);
        s_snap.avg_stt_ms = (uint32_t)(sum_stt / n);
        s_rtc_bb.last_e2e_ttfa_ms = rec->ttfa_ms;
    }
    portEXIT_CRITICAL(&s_prof_mux);

    ESP_LOGI(TAG, "E2E #%lu [%s|%s]: STT=%lums TTFT=%lums LLM=%lums TTS1=%lums TTFA=%lums Total=%lums",
             (unsigned long)next_seq, rec->streaming ? "STREAM" : "CLASSIC",
             rec->model[0] ? rec->model : "ai",
             (unsigned long)rec->stt_ms, (unsigned long)rec->ttft_ms,
             (unsigned long)rec->llm_ms, (unsigned long)rec->tts_first_ms,
             (unsigned long)rec->ttfa_ms, (unsigned long)rec->total_ms);
}

void sys_profiler_get_snapshot(sys_profiler_snapshot_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_prof_mux);
    *out = s_snap;
    portEXIT_CRITICAL(&s_prof_mux);
}
