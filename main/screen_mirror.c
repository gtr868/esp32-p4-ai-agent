#include "screen_mirror.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_cache.h"
#include "esp_lcd_mipi_dsi.h"
#include "driver/jpeg_encode.h"
#include "bsp/esp-bsp.h"

#include "camera_engine.h"

static const char *TAG = "SCR_MIRROR";

#define PHY_W          800
#define PHY_H          1280
#define MIRROR_W       640
#define MIRROR_H       400
#define MIRROR_BUF_SZ  (MIRROR_W * MIRROR_H * 2U)

static uint16_t *s_mirror_rgb565 = NULL;
static size_t s_mirror_alloc = 0;
static SemaphoreHandle_t s_cap_lock = NULL;

/* Virtual pointer state (merged with USB mouse in main.c) */
static portMUX_TYPE s_inp_mux = portMUX_INITIALIZER_UNLOCKED;
static int32_t s_vt_x = 640;
static int32_t s_vt_y = 400;
static bool s_vt_pressed = false;
static int64_t s_vt_active_until_us = 0;
static int64_t s_vt_release_at_us = 0;

/* Virtual key ring buffer */
#define VKEY_RING_SZ 32
static char s_vkey_ring[VKEY_RING_SZ];
static int s_vkey_head = 0;
static int s_vkey_tail = 0;

void screen_mirror_inject_touch(int32_t x, int32_t y, int action)
{
    if (x < 0) x = 0;
    if (x > 1279) x = 1279;
    if (y < 0) y = 0;
    if (y > 799) y = 799;
    int64_t now = esp_timer_get_time();

    portENTER_CRITICAL(&s_inp_mux);
    s_vt_x = x;
    s_vt_y = y;
    s_vt_active_until_us = now + 1500000LL; /* Remote pointer active for 1.5s */
    if (action == 2) {
        /* Tap: press immediately, auto-release after 90ms */
        s_vt_pressed = true;
        s_vt_release_at_us = now + 90000LL;
    } else if (action == 1) {
        s_vt_pressed = true;
        s_vt_release_at_us = 0;
    } else {
        s_vt_pressed = false;
        s_vt_release_at_us = 0;
    }
    portEXIT_CRITICAL(&s_inp_mux);
}

bool screen_mirror_get_touch(int32_t *out_x, int32_t *out_y, bool *out_pressed)
{
    int64_t now = esp_timer_get_time();
    bool active = false;

    portENTER_CRITICAL(&s_inp_mux);
    if (s_vt_release_at_us > 0 && now >= s_vt_release_at_us) {
        s_vt_pressed = false;
        s_vt_release_at_us = 0;
    }
    if (now < s_vt_active_until_us || s_vt_pressed) {
        active = true;
        if (out_x) *out_x = s_vt_x;
        if (out_y) *out_y = s_vt_y;
        if (out_pressed) *out_pressed = s_vt_pressed;
    }
    portEXIT_CRITICAL(&s_inp_mux);
    return active;
}

void screen_mirror_inject_key(char ch)
{
    if (!ch) return;
    portENTER_CRITICAL(&s_inp_mux);
    int next = (s_vkey_head + 1) % VKEY_RING_SZ;
    if (next != s_vkey_tail) {
        s_vkey_ring[s_vkey_head] = ch;
        s_vkey_head = next;
    }
    portEXIT_CRITICAL(&s_inp_mux);
}

bool screen_mirror_pop_key(char *out_ch)
{
    if (!out_ch) return false;
    bool got = false;
    portENTER_CRITICAL(&s_inp_mux);
    if (s_vkey_head != s_vkey_tail) {
        *out_ch = s_vkey_ring[s_vkey_tail];
        s_vkey_tail = (s_vkey_tail + 1) % VKEY_RING_SZ;
        got = true;
    }
    portEXIT_CRITICAL(&s_inp_mux);
    return got;
}

static esp_lcd_panel_handle_t s_custom_panel = NULL;

void screen_mirror_set_panel(esp_lcd_panel_handle_t panel)
{
    s_custom_panel = panel;
}

esp_err_t screen_mirror_capture_jpeg(uint8_t **out_jpg, size_t *out_len)
{
    if (!out_jpg || !out_len || !s_mirror_rgb565 || !s_cap_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_lcd_panel_handle_t panel = s_custom_panel ? s_custom_panel : bsp_display_get_panel_handle();
    if (!panel) {
        return ESP_ERR_INVALID_STATE;
    }
    void *fb0 = NULL;
    esp_err_t err = esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &fb0);
    if (err != ESP_OK || !fb0) {
        return err != ESP_OK ? err : ESP_FAIL;
    }

    xSemaphoreTake(s_cap_lock, portMAX_DELAY);

    /* Un-rotate 90 deg CCW from physical 800x1280 portrait DPI FB into 640x400 landscape
     * (Matches ESP_LV_ADAPTER_ROTATE_90: phy_x = 799 - lv_y, phy_y = lv_x) */
    const uint16_t *src = (const uint16_t *)fb0;
    uint16_t *dst = s_mirror_rgb565;
    for (int y = 0; y < MIRROR_H; y++) {
        int phy_x = (PHY_W - 1) - (y * 2);
        uint16_t *row = dst + (y * MIRROR_W);
        for (int x = 0; x < MIRROR_W; x++) {
            int phy_y = x * 2;
            row[x] = src[phy_y * PHY_W + phy_x];
        }
    }

    esp_cache_msync(s_mirror_rgb565, s_mirror_alloc, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    err = camera_engine_encode_rgb565_to_jpeg((const uint8_t *)s_mirror_rgb565,
                                              MIRROR_W, MIRROR_H, 68, out_jpg, out_len);
    xSemaphoreGive(s_cap_lock);
    return err;
}

/* Optional Cable Mirror Protocol over Console Serial Cable (MUSE_MIRROR style):
 * Does NOT disturb normal ESP_LOG output until PC viewer sends `P4MIRROR:...` commands! */
static void cable_mirror_task(void *arg)
{
    (void)arg;
    char line[96];
    int pos = 0;
    while (1) {
        int c = fgetc(stdin);
        if (c == EOF) {
            vTaskDelay(pdMS_TO_TICKS(25));
            continue;
        }
        if (c == '\r') continue;
        if (c == '\n') {
            line[pos] = '\0';
            pos = 0;
            if (strcmp(line, "P4MIRROR:SNAP") == 0) {
                uint8_t *jpg = NULL;
                size_t len = 0;
                if (screen_mirror_capture_jpeg(&jpg, &len) == ESP_OK && jpg && len > 0) {
                    /* Binary frame: magic "P4MG" + uint32 LE length + JPEG bytes */
                    uint8_t hdr[8] = {
                        'P', '4', 'M', 'G',
                        (uint8_t)(len & 0xFF),
                        (uint8_t)((len >> 8) & 0xFF),
                        (uint8_t)((len >> 16) & 0xFF),
                        (uint8_t)((len >> 24) & 0xFF),
                    };
                    fwrite(hdr, 1, 8, stdout);
                    fwrite(jpg, 1, len, stdout);
                    fflush(stdout);
                    free(jpg);
                }
            } else if (strncmp(line, "P4MIRROR:TOUCH ", 15) == 0) {
                int x = 0, y = 0, a = 2;
                if (sscanf(line + 15, "%d %d %d", &x, &y, &a) >= 2) {
                    screen_mirror_inject_touch(x, y, a);
                }
            } else if (strncmp(line, "P4MIRROR:KEY ", 13) == 0) {
                int code = atoi(line + 13);
                if (code > 0 && code < 128) {
                    screen_mirror_inject_key((char)code);
                }
            }
        } else if (pos < (int)sizeof(line) - 1) {
            line[pos++] = (char)c;
        }
    }
}

esp_err_t screen_mirror_start(void)
{
    if (!s_cap_lock) {
        s_cap_lock = xSemaphoreCreateMutex();
    }
    if (!s_mirror_rgb565) {
        jpeg_encode_memory_alloc_cfg_t mem_cfg = { .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER };
        s_mirror_rgb565 = (uint16_t *)jpeg_alloc_encoder_mem(MIRROR_BUF_SZ, &mem_cfg, &s_mirror_alloc);
        if (!s_mirror_rgb565) {
            ESP_LOGE(TAG, "Failed to allocate 640x400 mirror buffer in PSRAM");
            return ESP_ERR_NO_MEM;
        }
    }
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(cable_mirror_task, "scr_mirror", 4096, NULL, 2, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        xTaskCreatePinnedToCore(cable_mirror_task, "scr_mirror", 3072, NULL, 2, NULL, 0);
    }
    ESP_LOGI(TAG, "ESP32-P4 Hardware-JPEG Screen Mirror Ready! (640x400 HTTP + COM8 Cable)");
    return ESP_OK;
}
