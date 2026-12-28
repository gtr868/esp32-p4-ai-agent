#include "ui_theme.h"
#include "lottie_assets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_spiffs.h"

static const char *TAG = "UI_THEME";

static uint8_t *s_ttf_buf = NULL;
static size_t s_ttf_len = 0;
static bool s_vector_ok = false;

static lv_font_t *s_f16 = NULL;
static lv_font_t *s_f20 = NULL;
static lv_font_t *s_f24 = NULL;
static lv_font_t *s_f28 = NULL;
static lv_font_t *s_f36 = NULL;

/* Fallback font when /spiffs/zh.ttf is not flashed yet */
static const lv_font_t *fallback_font(int px)
{
#if LV_FONT_SOURCE_HAN_SANS_SC_16_CJK
    (void)px;
    return &lv_font_source_han_sans_sc_16_cjk;
#elif LV_FONT_MONTSERRAT_20
    if (px >= 26) {
#if LV_FONT_MONTSERRAT_28
        return &lv_font_montserrat_28;
#endif
    }
    return &lv_font_montserrat_20;
#else
    (void)px;
    return LV_FONT_DEFAULT;
#endif
}

bool ui_fonts_init(void)
{
    if (s_vector_ok) return true;

    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 6,
        .format_if_mount_failed = false,
    };
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "SPIFFS mount failed (%s) — trying format_if_mount_failed=true", esp_err_to_name(ret));
        conf.format_if_mount_failed = true;
        ret = esp_vfs_spiffs_register(&conf);
    }
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "SPIFFS unavailable (%s); using built-in fallback font", esp_err_to_name(ret));
        return false;
    }

    const char *ttf_path = "/spiffs/zh.ttf";
    struct stat st;
    if (stat(ttf_path, &st) != 0 || st.st_size < 16384) {
        ESP_LOGW(TAG, "%s not found on SPIFFS (flash storage.bin @ 0x610000); using fallback font", ttf_path);
        return false;
    }

    size_t fsz = (size_t)st.st_size;
    uint8_t *buf = (uint8_t *)heap_caps_malloc(fsz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        ESP_LOGE(TAG, "PSRAM alloc failed for %u bytes zh.ttf", (unsigned)fsz);
        return false;
    }

    FILE *fp = fopen(ttf_path, "rb");
    if (!fp) {
        heap_caps_free(buf);
        ESP_LOGE(TAG, "Failed to open %s", ttf_path);
        return false;
    }
    size_t rd = fread(buf, 1, fsz, fp);
    fclose(fp);

    if (rd != fsz) {
        heap_caps_free(buf);
        ESP_LOGE(TAG, "Short read on %s (%u / %u)", ttf_path, (unsigned)rd, (unsigned)fsz);
        return false;
    }

    s_ttf_buf = buf;
    s_ttf_len = fsz;

#if LV_USE_TINY_TTF
    /* Create crisp multi-size vector Chinese fonts backed directly by PSRAM TTF data */
    s_f16 = lv_tiny_ttf_create_data_ex(s_ttf_buf, s_ttf_len, 16, LV_FONT_KERNING_NORMAL, 256);
    s_f20 = lv_tiny_ttf_create_data_ex(s_ttf_buf, s_ttf_len, 20, LV_FONT_KERNING_NORMAL, 512);
    s_f24 = lv_tiny_ttf_create_data_ex(s_ttf_buf, s_ttf_len, 24, LV_FONT_KERNING_NORMAL, 256);
    s_f28 = lv_tiny_ttf_create_data_ex(s_ttf_buf, s_ttf_len, 28, LV_FONT_KERNING_NORMAL, 256);
    s_f36 = lv_tiny_ttf_create_data_ex(s_ttf_buf, s_ttf_len, 36, LV_FONT_KERNING_NORMAL, 128);

    if (s_f20 && s_f28) {
        s_vector_ok = true;
        ESP_LOGI(TAG, "TinyTTF Vector Chinese Fonts Ready! (%.2f MB PSRAM, 16/20/24/28/36px)",
                 (double)s_ttf_len / (1024.0 * 1024.0));
        return true;
    }
    ESP_LOGE(TAG, "lv_tiny_ttf_create_data_ex returned NULL; falling back");
#else
    ESP_LOGW(TAG, "LV_USE_TINY_TTF disabled; using fallback font");
#endif
    return false;
}

bool ui_fonts_is_vector(void)   { return s_vector_ok; }
size_t ui_fonts_ttf_bytes(void) { return s_ttf_len; }

const lv_font_t *ui_font_16(void) { return s_f16 ? s_f16 : fallback_font(16); }
const lv_font_t *ui_font_20(void) { return s_f20 ? s_f20 : fallback_font(20); }
const lv_font_t *ui_font_24(void) { return s_f24 ? s_f24 : (s_f20 ? s_f20 : fallback_font(24)); }
const lv_font_t *ui_font_28(void) { return s_f28 ? s_f28 : fallback_font(28); }
const lv_font_t *ui_font_36(void) { return s_f36 ? s_f36 : (s_f28 ? s_f28 : fallback_font(36)); }

/* ==================== Smooth LVGL 9 lv_anim Transitions ==================== */

static void anim_set_opa_cb(void *var, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void anim_set_ty_cb(void *var, int32_t v)
{
    lv_obj_set_style_translate_y((lv_obj_t *)var, v, 0);
}

static void anim_hide_completed_cb(lv_anim_t *a)
{
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_opa(obj, LV_OPA_COVER, 0);
        lv_obj_set_style_translate_y(obj, 0, 0);
    }
}

void ui_anim_modal_open(lv_obj_t *modal)
{
    if (!modal) return;
    lv_anim_delete(modal, anim_set_opa_cb);
    lv_anim_delete(modal, anim_set_ty_cb);
    lv_obj_remove_flag(modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(modal);

    lv_obj_t *card = lv_obj_get_child(modal, 0);

    lv_obj_set_style_opa(modal, LV_OPA_TRANSP, 0);
    lv_anim_t a_opa;
    lv_anim_init(&a_opa);
    lv_anim_set_var(&a_opa, modal);
    lv_anim_set_values(&a_opa, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a_opa, 190);
    lv_anim_set_path_cb(&a_opa, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a_opa, anim_set_opa_cb);
    lv_anim_start(&a_opa);

    if (card) {
        lv_anim_delete(card, anim_set_ty_cb);
        lv_obj_set_style_translate_y(card, 38, 0);
        lv_anim_t a_ty;
        lv_anim_init(&a_ty);
        lv_anim_set_var(&a_ty, card);
        lv_anim_set_values(&a_ty, 38, 0);
        lv_anim_set_duration(&a_ty, 230);
        lv_anim_set_path_cb(&a_ty, lv_anim_path_overshoot);
        lv_anim_set_exec_cb(&a_ty, anim_set_ty_cb);
        lv_anim_start(&a_ty);
    }
}

void ui_anim_modal_close(lv_obj_t *modal)
{
    if (!modal || lv_obj_has_flag(modal, LV_OBJ_FLAG_HIDDEN)) return;
    lv_anim_delete(modal, anim_set_opa_cb);
    lv_anim_t a_opa;
    lv_anim_init(&a_opa);
    lv_anim_set_var(&a_opa, modal);
    lv_anim_set_values(&a_opa, lv_obj_get_style_opa(modal, 0), LV_OPA_TRANSP);
    lv_anim_set_duration(&a_opa, 145);
    lv_anim_set_path_cb(&a_opa, lv_anim_path_ease_in);
    lv_anim_set_exec_cb(&a_opa, anim_set_opa_cb);
    lv_anim_set_completed_cb(&a_opa, anim_hide_completed_cb);
    lv_anim_start(&a_opa);
}

static void drawer_y_cb(void *var, int32_t v)
{
    lv_obj_set_y((lv_obj_t *)var, v);
}

static void drawer_hide_done_cb(lv_anim_t *a)
{
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_anim_drawer_slide(lv_obj_t *drawer, int32_t from_y, int32_t to_y, bool hide_on_end)
{
    if (!drawer) return;
    lv_anim_delete(drawer, drawer_y_cb);
    if (!hide_on_end) {
        lv_obj_remove_flag(drawer, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(drawer);
    }
    lv_obj_set_y(drawer, from_y);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, drawer);
    lv_anim_set_values(&a, from_y, to_y);
    lv_anim_set_duration(&a, hide_on_end ? 190 : 240);
    lv_anim_set_path_cb(&a, hide_on_end ? lv_anim_path_ease_in : lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a, drawer_y_cb);
    if (hide_on_end) {
        lv_anim_set_completed_cb(&a, drawer_hide_done_cb);
    }
    lv_anim_start(&a);
}

/* ==================== Live ThorVG / Lottie Vector Voice Halo ==================== */

#define HALO_W 220
#define HALO_H 220

static lv_obj_t *s_halo_lottie = NULL;
static void *s_halo_buf = NULL;
static int s_halo_state = -1;
static bool s_halo_paused = false;

lv_obj_t *ui_lottie_halo_create(lv_obj_t *parent)
{
#if LV_USE_LOTTIE
    if (!s_halo_buf) {
        s_halo_buf = heap_caps_aligned_calloc(128, 1, HALO_W * HALO_H * 4,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_halo_buf) {
        ESP_LOGW(TAG, "Failed to alloc 193KB PSRAM buffer for Lottie halo");
        return NULL;
    }

    s_halo_lottie = lv_lottie_create(parent);
    if (!s_halo_lottie) return NULL;
    lv_lottie_set_buffer(s_halo_lottie, HALO_W, HALO_H, s_halo_buf);
    lv_obj_remove_flag(s_halo_lottie, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_halo_lottie, LV_OBJ_FLAG_SCROLLABLE);

    s_halo_state = -1;
    s_halo_paused = false;
    ui_lottie_halo_set_state(0);
    ESP_LOGI(TAG, "ThorVG Lottie Vector Voice Halo initialized (220x220 ARGB8888 in PSRAM)");
    return s_halo_lottie;
#else
    (void)parent;
    return NULL;
#endif
}

void ui_lottie_halo_set_state(int jarvis_state)
{
#if LV_USE_LOTTIE
    if (!s_halo_lottie || jarvis_state == s_halo_state) return;
    s_halo_state = jarvis_state;

    const char *json = g_lottie_idle_halo;
    size_t len = sizeof(g_lottie_idle_halo) - 1;
    switch (jarvis_state) {
        case 1:
            json = g_lottie_listen_wave;
            len  = sizeof(g_lottie_listen_wave) - 1;
            break;
        case 2:
            json = g_lottie_think_orbit;
            len  = sizeof(g_lottie_think_orbit) - 1;
            break;
        case 3:
            json = g_lottie_vision_scan;
            len  = sizeof(g_lottie_vision_scan) - 1;
            break;
        default:
            json = g_lottie_idle_halo;
            len  = sizeof(g_lottie_idle_halo) - 1;
            break;
    }
    lv_lottie_set_src_data(s_halo_lottie, json, len);
    if (s_halo_paused) {
        lv_anim_t *a = lv_lottie_get_anim(s_halo_lottie);
        if (a) lv_anim_pause(a);
    }
#else
    (void)jarvis_state;
#endif
}

void ui_lottie_halo_set_paused(bool paused)
{
#if LV_USE_LOTTIE
    if (!s_halo_lottie || paused == s_halo_paused) return;
    s_halo_paused = paused;
    lv_anim_t *a = lv_lottie_get_anim(s_halo_lottie);
    if (a) {
        if (paused) lv_anim_pause(a);
        else        lv_anim_resume(a);
    }
#else
    (void)paused;
#endif
}
