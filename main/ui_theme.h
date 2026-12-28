#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Mount /spiffs (storage partition) and load /spiffs/zh.ttf into 32MB PSRAM once,
 *        creating TinyTTF vector Chinese fonts at 16/20/24/28/36px with graceful fallback.
 *        Call once in app_main() before build_jarvis_ui() and face_who_start().
 */
bool ui_fonts_init(void);

/** Returns true if vector TinyTTF Chinese font loaded successfully from /spiffs/zh.ttf */
bool ui_fonts_is_vector(void);

/** Returns loaded TTF file size in bytes (0 if fallback) */
size_t ui_fonts_ttf_bytes(void);

/* Vector Chinese + Latin fonts (never NULL; auto-fallback to built-in LVGL font if SPIFFS missing) */
const lv_font_t *ui_font_16(void);
const lv_font_t *ui_font_20(void);
const lv_font_t *ui_font_24(void);
const lv_font_t *ui_font_28(void);
const lv_font_t *ui_font_36(void);

/* Smooth LVGL 9 lv_anim modal & drawer transitions */
void ui_anim_modal_open(lv_obj_t *modal);
void ui_anim_modal_close(lv_obj_t *modal);
void ui_anim_drawer_slide(lv_obj_t *drawer, int32_t from_y, int32_t to_y, bool hide_on_end);

/* Live Lottie Vector Voice Halo controller (220x220 ARGB8888 in PSRAM via ThorVG) */
lv_obj_t *ui_lottie_halo_create(lv_obj_t *parent);
void ui_lottie_halo_set_state(int jarvis_state);
void ui_lottie_halo_set_paused(bool paused);

#ifdef __cplusplus
}
#endif
