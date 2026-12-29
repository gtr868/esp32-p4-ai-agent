#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/temperature_sensor.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"

#include "net_manager.h"
#include "web_portal.h"
#include "usb_hid_input.h"
#include "usb_msc_storage.h"
#include "sd_storage.h"
#include "audio_engine.h"
#include "offline_sr.h"
#include "camera_engine.h"
#include "face_who.h"
#include "screen_mirror.h"
#include "ai_brain.h"
#include "muse_ble_relay.h"
#include "rf_radar.h"
#include "sys_profiler.h"
#include "mascot_assets.h"
#include "ui_theme.h"
#include "ui_tablet_os.h"
#include "ui_proactive_views.h"
#include "proactive_os.h"

static const char *TAG = "P4_JARVIS";

typedef enum {
    JARVIS_IDLE = 0,
    JARVIS_LISTEN,
    JARVIS_THINK,
    JARVIS_VISION,
} jarvis_state_t;

static lv_indev_t *g_touch_indev = NULL;

/* Core UI state */
static jarvis_state_t g_state = JARVIS_IDLE;
static int g_brightness = 60;
static bool g_custom_subtitle = false;
static char g_custom_msg[192] = {0};
static lv_display_t *g_main_disp = NULL;
static temperature_sensor_handle_t g_tsens = NULL;
static volatile float g_chip_temp_c = 0.0f;
static volatile uint32_t g_ui_fps = 0;

float p4_sys_get_temp_c(void) { return g_chip_temp_c; }
uint32_t p4_sys_get_ui_fps(void) { return g_ui_fps; }

/* Main screen widgets */
static lv_obj_t *g_clock_label = NULL;
static lv_obj_t *g_net_pill = NULL;
static lv_obj_t *g_net_pill_label = NULL;
static lv_obj_t *g_top_bar = NULL;
static lv_obj_t *g_brand_lbl = NULL;
static lv_obj_t *g_face_card = NULL;
static lv_obj_t *g_os_desk = NULL;
static lv_obj_t *g_desk_title_lbl = NULL;
static lv_obj_t *g_ctrl_bar = NULL;
static lv_obj_t *g_status_label = NULL;
static lv_obj_t *g_subtitle_label = NULL;
static lv_obj_t *g_psram_label = NULL;
static lv_obj_t *g_web_url_label = NULL;
static lv_obj_t *g_bright_label = NULL;
static lv_obj_t *g_bright_slider = NULL;

/* Network Center modal widgets */
static lv_obj_t *g_net_modal = NULL;
static lv_obj_t *g_wifi_info_label = NULL;
static lv_obj_t *g_eth_info_label = NULL;
static lv_obj_t *g_svc_info_label = NULL;
static lv_obj_t *g_scan_btn_label = NULL;
static lv_obj_t *g_ssid_ta = NULL;
static lv_obj_t *g_pass_ta = NULL;
static lv_obj_t *g_active_ta = NULL;
static lv_obj_t *g_pass_toggle_lbl = NULL;
static lv_obj_t *g_ap_list = NULL;
static lv_obj_t *g_keyboard = NULL;
static bool g_pass_masked = false;
static lv_obj_t *g_dpp_modal = NULL;
static lv_obj_t *g_dpp_qr = NULL;
static lv_obj_t *g_dpp_note_lbl = NULL;
static uint32_t g_dpp_last_seq = 0;
static volatile bool g_req_open_dpp = false;
static volatile int  g_req_standby = -1;
static volatile int  g_req_dark_mode = -1;
static volatile int  g_req_pc_dash = -1;

/* Audio Studio modal widgets (Stage 3: ES8311 Full-Duplex) */
static lv_obj_t *g_audio_modal = NULL;
static lv_obj_t *g_vis_bars[AUDIO_VIS_BARS] = {0};
static lv_obj_t *g_audio_status_lbl = NULL;
static lv_obj_t *g_audio_vad_pill = NULL;
static lv_obj_t *g_audio_vad_lbl = NULL;
static lv_obj_t *g_audio_lvl_lbl = NULL;
static lv_obj_t *g_audio_clip_lbl = NULL;
static lv_obj_t *g_rec_btn = NULL;
static lv_obj_t *g_rec_btn_lbl = NULL;
static lv_obj_t *g_play_btn_lbl = NULL;
static lv_obj_t *g_echo_btn = NULL;
static lv_obj_t *g_echo_btn_lbl = NULL;
static lv_obj_t *g_vol_label = NULL;
static lv_obj_t *g_vol_slider = NULL;
static lv_obj_t *g_gain_btns[3] = {0};
static const int g_gain_vals[3] = { 24, 30, 36 };

/* Vision Studio modal widgets (Stage 4: OV5647 MIPI-CSI + ISP + HW JPEG) */
static lv_obj_t *g_vision_modal = NULL;
static lv_obj_t *g_cam_frame_box = NULL;
static lv_obj_t *g_cam_img = NULL;
static lv_obj_t *g_cam_hud_lbl = NULL;
static lv_obj_t *g_cam_info_lbl = NULL;
static lv_obj_t *g_cam_note_lbl = NULL;
static lv_obj_t *g_cam_freeze_btn = NULL;
static lv_obj_t *g_cam_freeze_lbl = NULL;
static lv_obj_t *g_cam_awb_btn = NULL;
static lv_obj_t *g_cam_awb_lbl = NULL;
static lv_obj_t *g_cam_ccm_btn = NULL;
static lv_obj_t *g_cam_ccm_lbl = NULL;
static lv_obj_t *g_cam_flip_btn = NULL;
static lv_obj_t *g_cam_flip_lbl = NULL;
static lv_obj_t *g_cam_exp_lbl = NULL;
static lv_obj_t *g_cam_face_btn = NULL;
static lv_obj_t *g_cam_face_lbl = NULL;
static lv_obj_t *g_cam_isp_btn[4] = {0};
static lv_obj_t *g_face_box[FACE_WHO_MAX_FACES] = {0};
static lv_obj_t *g_face_tag[FACE_WHO_MAX_FACES] = {0};
static lv_obj_t *g_face_kpt[5] = {0};
static uint32_t g_face_last_seq = 0;
static lv_image_dsc_t g_cam_img_dsc;
static bool g_cam_src_bound = false;
static bool g_cam_frozen = false;
static uint32_t g_cam_last_seq = 0;
static uint32_t g_cam_flash_until_ms = 0;

/* AI Brain Studio modal widgets (Stage 5: Multimodal Vision + Voice AI) */
static lv_obj_t *g_ai_modal = NULL;
static lv_obj_t *g_ai_vsee_btn = NULL;
static lv_obj_t *g_ai_vsee_lbl = NULL;
static lv_obj_t *g_ai_vchat_btn = NULL;
static lv_obj_t *g_ai_vchat_lbl = NULL;
static lv_obj_t *g_ai_hf_btn = NULL;
static lv_obj_t *g_ai_hf_lbl = NULL;
static lv_obj_t *g_ai_target_btn = NULL;
static lv_obj_t *g_ai_target_lbl = NULL;
static lv_obj_t *g_ai_engine_btn = NULL;
static lv_obj_t *g_ai_engine_lbl = NULL;
static lv_obj_t *g_home_engine_btn = NULL;
static lv_obj_t *g_home_engine_lbl = NULL;
static lv_obj_t *g_home_target_btn = NULL;
static lv_obj_t *g_home_target_lbl = NULL;
static lv_obj_t *g_home_hf_btn = NULL;
static lv_obj_t *g_home_hf_fill = NULL;
static lv_obj_t *g_home_hf_knob = NULL;
static lv_obj_t *g_home_hf_lbl = NULL;
static bool      g_hf_dragging = false;
static int32_t   g_hf_drag_pct = 0;
static lv_obj_t *g_brand_mascot_img = NULL;
static lv_obj_t *g_hero_mascot_img = NULL;
static lv_obj_t *g_hero_mascot_pill = NULL;
static lv_obj_t *g_hero_mascot_lbl = NULL;
static lv_obj_t *g_hero_mem_lbl = NULL;
static lv_obj_t *g_hero_eng_meta = NULL;
static lv_obj_t *g_hero_health_bar = NULL;
static lv_obj_t *g_status_pill = NULL;
static lv_obj_t *g_home_chat_box = NULL;
static lv_obj_t *g_home_you_lbl = NULL;
static lv_obj_t *g_home_stage_pill = NULL;
static lv_obj_t *g_home_stage_lbl = NULL;
static lv_obj_t *g_home_ai_meta = NULL;
static lv_obj_t *g_home_reply_lbl = NULL;
static lv_obj_t *g_home_vchat_btn = NULL;
static lv_obj_t *g_home_vchat_lbl = NULL;
static lv_obj_t *g_home_vsee_btn = NULL;
static lv_obj_t *g_home_vsee_lbl = NULL;
static lv_obj_t *g_ai_prompt_ta = NULL;
static lv_obj_t *g_ai_reply_card = NULL;
static lv_obj_t *g_ai_stage_pill = NULL;
static lv_obj_t *g_ai_stage_lbl = NULL;
static lv_obj_t *g_ai_status_lbl = NULL;
static lv_obj_t *g_ai_you_lbl = NULL;
static lv_obj_t *g_ai_reply_lbl = NULL;
static lv_obj_t *g_ai_keyboard = NULL;

/* RF Radar Lab modal widgets (Wi-Fi 6 / BLE 5.0 Spectrum + NoModem 4G LTE USB-CDC Scanner) */
static lv_obj_t *g_rf_modal = NULL;
static lv_obj_t *g_rf_tab_btn[2] = {0};
static lv_obj_t *g_rf_tab_wifi = NULL;
static lv_obj_t *g_rf_tab_lte = NULL;
static int       g_rf_active_tab = 0;
static lv_obj_t *g_rf_ch_bars[13] = {0};
static lv_obj_t *g_rf_ch_cnt_lbl[13] = {0};
static lv_obj_t *g_rf_wifi_list_lbl = NULL;
static lv_obj_t *g_rf_ble_list_lbl = NULL;
static lv_obj_t *g_rf_wifi_scan_lbl = NULL;
static lv_obj_t *g_rf_ble_scan_lbl = NULL;
static lv_obj_t *g_rf_lte_status_lbl = NULL;
static lv_obj_t *g_rf_lte_cells_lbl = NULL;
static lv_obj_t *g_rf_lte_log_lbl = NULL;
static uint32_t  g_rf_last_wifi_seq = 0xFFFFFFFF;
static uint32_t  g_rf_last_lte_seq = 0xFFFFFFFF;

/* USB Mouse pointer cursor & LVGL indev */
#define CURSOR_W 18
#define CURSOR_H 24
static uint32_t g_cursor_pixels[CURSOR_W * CURSOR_H];
static lv_image_dsc_t g_cursor_dsc;
static lv_obj_t *g_mouse_cursor = NULL;
static lv_indev_t *g_mouse_indev = NULL;
static bool g_cursor_visible = false;
static bool g_prev_right_btn = false;

/* Cached AP scan results for click handlers (avoids dynamic allocations) */
static uint32_t g_last_scan_seq = 0;
static uint16_t g_cached_ap_count = 0;
static net_ap_info_t g_cached_aps[NET_MAX_SCAN_APS];

/* Thread-safe mailbox: Web Portal (Core 0) -> LVGL UI thread (Core 1) */
static portMUX_TYPE g_cmd_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool has_mode;
    int mode;
    bool has_brightness;
    int brightness;
    bool has_msg;
    char msg[192];
} g_web_cmd = {0};

/* ==================== Crisp ARGB8888 Arrow Cursor Builder ==================== */

static void init_cursor_bitmap(void)
{
    static const char *art[CURSOR_H] = {
        "##................",
        "#@#...............",
        "#@@#..............",
        "#@@@#.............",
        "#@@*@#............",
        "#@@**@#...........",
        "#@@***@#..........",
        "#@@****@#.........",
        "#@@*****@#........",
        "#@@******@#.......",
        "#@@*******@#......",
        "#@@********@#.....",
        "#@@*********@#....",
        "#@@**********@#...",
        "#@@***********@#..",
        "#@@******#######..",
        "#@@**#@@#.........",
        "#@@*#.#@@#........",
        "#@@#..#@@#........",
        "#@#....#@@#.......",
        "##.....#@@#.......",
        "........#@@#......",
        "........#@@#......",
        ".........##.......",
    };

    for (int y = 0; y < CURSOR_H; y++) {
        for (int x = 0; x < CURSOR_W; x++) {
            char c = art[y][x];
            uint32_t px = 0x00000000;
            if (c == '#')      px = 0xFF060B16; /* Crisp dark border */
            else if (c == '@') px = 0xFFFFFFFF; /* Pure white core */
            else if (c == '*') px = 0xFF00E5FF; /* Jarvis cyan accent */
            g_cursor_pixels[y * CURSOR_W + x] = px;
        }
    }

    memset(&g_cursor_dsc, 0, sizeof(g_cursor_dsc));
    g_cursor_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    g_cursor_dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
    g_cursor_dsc.header.w = CURSOR_W;
    g_cursor_dsc.header.h = CURSOR_H;
    g_cursor_dsc.header.stride = CURSOR_W * 4;
    g_cursor_dsc.data_size = sizeof(g_cursor_pixels);
    g_cursor_dsc.data = (const uint8_t *)g_cursor_pixels;
}

/* ==================== Web Portal Callbacks (Core 0) ==================== */

static int web_get_mode_cb(void)
{
    return (int)g_state;
}

static int web_get_brightness_cb(void)
{
    return g_brightness;
}

static void web_set_mode_cb(int mode)
{
    portENTER_CRITICAL(&g_cmd_mux);
    g_web_cmd.has_mode = true;
    g_web_cmd.mode = mode;
    portEXIT_CRITICAL(&g_cmd_mux);
}

static void web_set_brightness_cb(int brightness)
{
    portENTER_CRITICAL(&g_cmd_mux);
    g_web_cmd.has_brightness = true;
    g_web_cmd.brightness = brightness;
    portEXIT_CRITICAL(&g_cmd_mux);
}

static void web_set_message_cb(const char *msg)
{
    portENTER_CRITICAL(&g_cmd_mux);
    g_web_cmd.has_msg = true;
    snprintf(g_web_cmd.msg, sizeof(g_web_cmd.msg), "%s", msg);
    portEXIT_CRITICAL(&g_cmd_mux);
}

/* ==================== Jarvis Face & Mode Logic ==================== */

static void apply_jarvis_state(jarvis_state_t new_state, bool clear_custom_msg)
{
    g_state = new_state;
    if (clear_custom_msg) {
        g_custom_subtitle = false;
    }

    lv_color_t accent = lv_color_hex(0xEC3B83);
    uint32_t pill_bg = 0xFFF0F6;
    const char *title = "待机就绪";
    const char *sub = "触控 / 鼠标 / 语音已就绪，点击右侧对话或底部功能开始体验";

    switch (new_state) {
    case JARVIS_LISTEN:
        accent = lv_color_hex(0x16A34A);
        pill_bg = 0xEDFBF2;
        title = "正在聆听";
        sub = "ES8311 麦克风收音中，请直接说话...";
        break;
    case JARVIS_THINK:
        accent = lv_color_hex(0x7C3AED);
        pill_bg = 0xF4F0FF;
        title = "AI 思考中";
        sub = "多模态 AI 大脑正在推理与执行指令...";
        break;
    case JARVIS_VISION:
        accent = lv_color_hex(0xD97706);
        pill_bg = 0xFFF7ED;
        title = "视觉扫描";
        sub = "OV5647 摄像头与硬件 ISP 正在取景...";
        break;
    case JARVIS_IDLE:
    default:
        break;
    }

    if (g_status_pill) {
        lv_obj_set_style_bg_color(g_status_pill, lv_color_hex(pill_bg), 0);
        lv_obj_set_style_border_color(g_status_pill, accent, 0);
    }
    if (g_status_label) {
        lv_label_set_text(g_status_label, title);
        lv_obj_set_style_text_color(g_status_label, accent, 0);
    }

    /* Switch live ThorVG / Lottie Vector Voice Halo to match active AI state */
    ui_lottie_halo_set_state((int)new_state);

    if (g_custom_subtitle && g_custom_msg[0] != '\0') {
        char buf[220];
        snprintf(buf, sizeof(buf), "[网页同步] %.190s", g_custom_msg);
        if (g_home_reply_lbl) lv_label_set_text(g_home_reply_lbl, buf);
        if (g_subtitle_label) lv_label_set_text(g_subtitle_label, buf);
    } else if (g_subtitle_label) {
        lv_label_set_text(g_subtitle_label, sub);
    }

    ESP_LOGI(TAG, "Switched state -> %s", title);
}

static void apply_brightness(int val, bool sync_slider)
{
    if (val < 15) val = 15;
    if (val > 100) val = 100;
    g_brightness = val;
    bsp_display_brightness_set(val);

    char txt[40];
    snprintf(txt, sizeof(txt), "屏幕亮度: %d%%", val);
    if (g_bright_label) lv_label_set_text(g_bright_label, txt);
    if (sync_slider && g_bright_slider) {
        lv_slider_set_value(g_bright_slider, val, LV_ANIM_OFF);
    }
}

/* ==================== Keyboard & Network Modal Helpers ==================== */

static void show_keyboard_for(lv_obj_t *ta)
{
    if (!g_keyboard || !ta) return;
    g_active_ta = ta;
    lv_keyboard_set_textarea(g_keyboard, ta);
    lv_obj_remove_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN);
    if (g_ap_list) {
        lv_obj_set_height(g_ap_list, 170);
    }
}

static void hide_keyboard(void)
{
    if (!g_keyboard) return;
    lv_obj_add_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN);
    if (g_ap_list) {
        lv_obj_set_height(g_ap_list, 445);
    }
}

static void trigger_wifi_connect_from_ui(void)
{
    const char *ssid = lv_textarea_get_text(g_ssid_ta);
    const char *pass = lv_textarea_get_text(g_pass_ta);
    if (!ssid || ssid[0] == '\0') {
        ESP_LOGW(TAG, "SSID is empty");
        return;
    }
    hide_keyboard();
    ESP_LOGI(TAG, "UI connecting Wi-Fi -> SSID: %s", ssid);
    net_manager_connect_wifi(ssid, pass ? pass : "", true);
}

static void close_vision_modal_cb(lv_event_t *e);
static void close_ai_modal_cb(lv_event_t *e);
static void close_rf_modal_cb(lv_event_t *e);
static void hide_ai_keyboard(void);

static void close_all_main_modals_instant(void)
{
    hide_keyboard();
    if (g_net_modal && !lv_obj_has_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_audio_modal && !lv_obj_has_flag(g_audio_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(g_audio_modal, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_vision_modal && !lv_obj_has_flag(g_vision_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(g_vision_modal, LV_OBJ_FLAG_HIDDEN);
        g_cam_frozen = false;
        camera_engine_set_streaming(false);
    }
    if (g_ai_modal && !lv_obj_has_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN)) {
        hide_ai_keyboard();
        ai_brain_cancel_voice();
        lv_obj_add_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN);
    }
    if (g_rf_modal && !lv_obj_has_flag(g_rf_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(g_rf_modal, LV_OBJ_FLAG_HIDDEN);
    }
    ui_proactive_close_all();
}

static void open_net_modal_cb(lv_event_t *e)
{
    (void)e;
    if (!g_net_modal) return;
    ui_tablet_os_close_cc();
    ui_tablet_os_close_apps();
    close_all_main_modals_instant();
    g_active_ta = g_pass_ta;
    ui_anim_modal_open(g_net_modal);

    /* Pre-fill saved SSID if SSID box is currently blank */
    const char *cur = lv_textarea_get_text(g_ssid_ta);
    if (!cur || cur[0] == '\0') {
        char saved[33] = {0};
        if (net_manager_get_saved_ssid(saved, sizeof(saved))) {
            lv_textarea_set_text(g_ssid_ta, saved);
        }
    }

    if (g_cached_ap_count == 0) {
        net_manager_request_scan();
    }
}

static void close_net_modal_cb(lv_event_t *e)
{
    (void)e;
    hide_keyboard();
    ui_anim_modal_close(g_net_modal);
}

/* ==================== Audio Studio Modal Callbacks ==================== */

static void open_audio_modal_cb(lv_event_t *e)
{
    (void)e;
    if (!g_audio_modal) return;
    ui_tablet_os_close_cc();
    ui_tablet_os_close_apps();
    close_all_main_modals_instant();
    ui_anim_modal_open(g_audio_modal);
}

static void close_audio_modal_cb(lv_event_t *e)
{
    (void)e;
    ui_anim_modal_close(g_audio_modal);
}

static void audio_rec_btn_cb(lv_event_t *e)    { (void)e; audio_engine_toggle_record(); }
static void audio_play_btn_cb(lv_event_t *e)   { (void)e; audio_engine_play_recording(); }
static void audio_echo_btn_cb(lv_event_t *e)   { (void)e; audio_engine_toggle_echo(); }
static void audio_chime_btn_cb(lv_event_t *e)  { (void)e; audio_engine_play_chime(); }
static void audio_melody_btn_cb(lv_event_t *e) { (void)e; audio_engine_play_melody(); }
static void audio_stop_btn_cb(lv_event_t *e)   { (void)e; audio_engine_stop(); }
static void player_btn_cb(lv_event_t *e)
{
    audio_player_command((player_action_t)(uintptr_t)lv_event_get_user_data(e));
}

static void volume_slider_cb(lv_event_t *e)
{
    lv_obj_t *slider = (lv_obj_t *)lv_event_get_target(e);
    int v = (int)lv_slider_get_value(slider);
    audio_engine_set_volume(v);
    char txt[40];
    snprintf(txt, sizeof(txt), "喇叭音量: %d%%", v);
    if (g_vol_label) {
        lv_label_set_text(g_vol_label, txt);
    }
}

static void mic_gain_btn_cb(lv_event_t *e)
{
    int gain_db = (int)(intptr_t)lv_event_get_user_data(e);
    audio_engine_set_mic_gain(gain_db);
}

/* ==================== Vision Studio Modal Callbacks ==================== */

static void open_vision_modal_cb(lv_event_t *e)
{
    (void)e;
    if (!g_vision_modal) return;
    ui_tablet_os_close_cc();
    ui_tablet_os_close_apps();
    close_all_main_modals_instant();
    apply_jarvis_state(JARVIS_VISION, false);
    g_cam_frozen = false;
    ui_anim_modal_open(g_vision_modal);
    camera_engine_set_streaming(true);
}

static void close_vision_modal_cb(lv_event_t *e)
{
    (void)e;
    ui_anim_modal_close(g_vision_modal);
    g_cam_frozen = false;
    camera_engine_set_streaming(false);
}

static void cam_capture_btn_cb(lv_event_t *e)
{
    (void)e;
    camera_engine_request_capture(true);
    g_cam_flash_until_ms = (uint32_t)(esp_timer_get_time() / 1000ULL) + 220U;
    if (g_cam_frame_box) {
        lv_obj_set_style_border_color(g_cam_frame_box, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_border_width(g_cam_frame_box, 4, 0);
    }
}

static void cam_freeze_btn_cb(lv_event_t *e)
{
    (void)e;
    g_cam_frozen = !g_cam_frozen;
}

static void cam_awb_btn_cb(lv_event_t *e)
{
    (void)e;
    camera_status_t st;
    camera_engine_get_status(&st);
    camera_engine_set_awb(!st.awb_enabled);
}

static void cam_ccm_btn_cb(lv_event_t *e)
{
    (void)e;
    camera_status_t st;
    camera_engine_get_status(&st);
    camera_engine_set_ccm(!st.ccm_enabled);
}

static void cam_flip_btn_cb(lv_event_t *e)
{
    (void)e;
    camera_status_t st;
    camera_engine_get_status(&st);
    camera_engine_set_flip180(!st.flip_180);
}

static void cam_exp_btn_cb(lv_event_t *e)
{
    (void)e;
    camera_status_t st;
    camera_engine_get_status(&st);
    camera_engine_set_exposure((st.exposure_level + 1) % 4);
}

static void cam_isp_preset_cb(lv_event_t *e)
{
    int p = (int)(intptr_t)lv_event_get_user_data(e);
    camera_engine_set_isp_preset(p);
}

static void cam_face_toggle_cb(lv_event_t *e)
{
    (void)e;
    face_who_status_t fst;
    face_who_get_status(&fst);
    face_who_set_enabled(!fst.enabled, true);
}

static void cam_face_enroll_cb(lv_event_t *e)
{
    (void)e;
    face_who_request_enroll();
}

static void cam_face_clear_cb(lv_event_t *e)
{
    (void)e;
    face_who_clear_all();
}

/* ==================== AI Brain Studio Modal Callbacks ==================== */

static void show_ai_keyboard(void)
{
    if (!g_ai_keyboard || !g_ai_prompt_ta) return;
    lv_keyboard_set_textarea(g_ai_keyboard, g_ai_prompt_ta);
    lv_obj_remove_flag(g_ai_keyboard, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_reply_card) lv_obj_set_height(g_ai_reply_card, 162);
}

static void hide_ai_keyboard(void)
{
    if (!g_ai_keyboard) return;
    lv_obj_add_flag(g_ai_keyboard, LV_OBJ_FLAG_HIDDEN);
    if (g_ai_reply_card) lv_obj_set_height(g_ai_reply_card, 424);
}

static void open_ai_modal_cb(lv_event_t *e)
{
    (void)e;
    if (!g_ai_modal) return;
    ui_tablet_os_close_cc();
    ui_tablet_os_close_apps();
    close_all_main_modals_instant();
    hide_ai_keyboard();
    ui_anim_modal_open(g_ai_modal);
}

static void close_ai_modal_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_brain_cancel_voice();
    ui_anim_modal_close(g_ai_modal);
}

/* ==================== RF Radar Lab Modal Callbacks ==================== */

static void rf_switch_tab(int tab)
{
    g_rf_active_tab = (tab == 1) ? 1 : 0;
    if (g_rf_tab_wifi && g_rf_tab_lte) {
        if (g_rf_active_tab == 0) {
            lv_obj_remove_flag(g_rf_tab_wifi, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(g_rf_tab_lte, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_rf_tab_wifi, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(g_rf_tab_lte, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (g_rf_tab_btn[0] && g_rf_tab_btn[1]) {
        lv_obj_set_style_bg_color(g_rf_tab_btn[0],
                                  lv_color_hex(g_rf_active_tab == 0 ? 0xEC3B83 : 0xFFFFFF), 0);
        lv_obj_set_style_border_color(g_rf_tab_btn[0],
                                      lv_color_hex(g_rf_active_tab == 0 ? 0xEC3B83 : 0xDCE2EF), 0);
        lv_obj_t *l0 = lv_obj_get_child(g_rf_tab_btn[0], 0);
        if (l0) lv_obj_set_style_text_color(l0, lv_color_hex(g_rf_active_tab == 0 ? 0xFFFFFF : 0x5D6578), 0);

        lv_obj_set_style_bg_color(g_rf_tab_btn[1],
                                  lv_color_hex(g_rf_active_tab == 1 ? 0x8B5CF6 : 0xFFFFFF), 0);
        lv_obj_set_style_border_color(g_rf_tab_btn[1],
                                      lv_color_hex(g_rf_active_tab == 1 ? 0x8B5CF6 : 0xDCE2EF), 0);
        lv_obj_t *l1 = lv_obj_get_child(g_rf_tab_btn[1], 0);
        if (l1) lv_obj_set_style_text_color(l1, lv_color_hex(g_rf_active_tab == 1 ? 0xFFFFFF : 0x5D6578), 0);
    }
}

static void rf_tab_btn_cb(lv_event_t *e)
{
    int tab = (int)(intptr_t)lv_event_get_user_data(e);
    rf_switch_tab(tab);
}

static void open_rf_modal_cb(lv_event_t *e)
{
    (void)e;
    if (!g_rf_modal) return;
    ui_tablet_os_close_cc();
    ui_tablet_os_close_apps();
    close_all_main_modals_instant();
    g_rf_last_wifi_seq = 0xFFFFFFFF;
    g_rf_last_lte_seq = 0xFFFFFFFF;
    ui_anim_modal_open(g_rf_modal);
    net_manager_request_scan();
}

static void close_rf_modal_cb(lv_event_t *e)
{
    (void)e;
    ui_anim_modal_close(g_rf_modal);
}

static void rf_wifi_scan_cb(lv_event_t *e)
{
    (void)e;
    net_manager_request_scan();
}

static void rf_ble_scan_cb(lv_event_t *e)
{
    (void)e;
    muse_ble_scan_start(5000);
}

static void rf_lte_cmd_cb(lv_event_t *e)
{
    const char *cmd = (const char *)lv_event_get_user_data(e);
    if (cmd) {
        rf_radar_lte_send_cmd(cmd);
    }
}

static void rf_lte_demo_cb(lv_event_t *e)
{
    (void)e;
    rf_radar_lte_load_demo();
}

static void rf_lte_clear_cb(lv_event_t *e)
{
    (void)e;
    rf_radar_lte_clear();
}

static void rf_lte_stop_cb(lv_event_t *e)
{
    (void)e;
    rf_radar_lte_stop_scan();
}

static void ai_see_describe_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_brain_ask_text("请用2到3句简明中文描述你从摄像头前看到的画面。", true);
}

static void ai_voice_see_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_brain_toggle_voice_ask(true);
}

static void ai_voice_chat_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_brain_toggle_voice_ask(false);
}

static void ai_handsfree_btn_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_brain_set_handsfree(!ai_brain_get_handsfree());
}

/* Smooth visual layout helper for the iOS/Aima Slide-to-Enable / Tap-to-Disable Hands-Free Capsule */
#define HF_TRACK_W    414
#define HF_TRACK_H    54
#define HF_KNOB_SZ    44
#define HF_PAD        5
#define HF_MAX_TRAVEL (HF_TRACK_W - HF_KNOB_SZ - HF_PAD * 2)

static void hf_apply_visual(bool hf_on, int32_t pct, bool dragging)
{
    if (!g_home_hf_btn || !g_home_hf_knob || !g_home_hf_lbl) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int32_t kx = HF_PAD + (HF_MAX_TRAVEL * pct) / 100;
    lv_obj_set_pos(g_home_hf_knob, kx, (HF_TRACK_H - HF_KNOB_SZ) / 2);

    if (g_home_hf_fill) {
        int32_t fw = kx + HF_KNOB_SZ + 2;
        if (fw < HF_KNOB_SZ + HF_PAD) fw = HF_KNOB_SZ + HF_PAD;
        if (fw > HF_TRACK_W) fw = HF_TRACK_W;
        lv_obj_set_size(g_home_hf_fill, fw, HF_TRACK_H - 2);
        if (hf_on) {
            lv_obj_set_style_bg_color(g_home_hf_fill, lv_color_hex(0xFCE7F3), 0);
            lv_obj_set_style_bg_opa(g_home_hf_fill, LV_OPA_COVER, 0);
        } else if (dragging && pct > 4) {
            lv_obj_set_style_bg_color(g_home_hf_fill, lv_color_hex(pct >= 68 ? 0xFBCFE8 : 0xEDE9FE), 0);
            lv_obj_set_style_bg_opa(g_home_hf_fill, LV_OPA_COVER, 0);
        } else {
            lv_obj_set_style_bg_opa(g_home_hf_fill, LV_OPA_TRANSP, 0);
        }
    }

    if (hf_on) {
        lv_obj_set_style_bg_color(g_home_hf_btn, lv_color_hex(0xFFF0F6), 0);
        lv_obj_set_style_border_color(g_home_hf_btn, lv_color_hex(0xEC3B83), 0);
        lv_obj_set_style_bg_color(g_home_hf_knob, lv_color_hex(0xEC3B83), 0);
        lv_label_set_text(g_home_hf_lbl, "免按键声控已开启 · 点击关闭");
        lv_obj_set_style_text_color(g_home_hf_lbl, lv_color_hex(0xBE185D), 0);
        lv_obj_align(g_home_hf_lbl, LV_ALIGN_CENTER, -20, 0);
    } else {
        lv_obj_set_style_bg_color(g_home_hf_btn, lv_color_hex(0xF3F5FB), 0);
        lv_obj_set_style_border_color(g_home_hf_btn, lv_color_hex(dragging && pct >= 68 ? 0xEC3B83 : 0xDDD6FE), 0);
        lv_obj_set_style_bg_color(g_home_hf_knob, lv_color_hex(dragging && pct >= 68 ? 0xEC3B83 : 0x6D28D9), 0);
        lv_label_set_text(g_home_hf_lbl, (dragging && pct >= 68) ? "松手立即开启免按键声控" : "右滑开启免按键声控  >>>");
        lv_obj_set_style_text_color(g_home_hf_lbl, lv_color_hex(dragging && pct >= 68 ? 0xBE185D : 0x4C1D95), 0);
        lv_obj_align(g_home_hf_lbl, LV_ALIGN_CENTER, 20, 0);
    }
}

static void hf_spring_anim_cb(void *var, int32_t v)
{
    (void)var;
    hf_apply_visual(false, v, v > 4);
}

static void home_hf_slider_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    bool hf_on = ai_brain_get_handsfree();

    if (code == LV_EVENT_PRESSED) {
        hide_ai_keyboard();
        lv_anim_delete(g_home_hf_knob, hf_spring_anim_cb);
        if (!hf_on) {
            g_hf_dragging = true;
            g_hf_drag_pct = 0;
        }
    } else if (code == LV_EVENT_PRESSING) {
        if (!hf_on && g_hf_dragging) {
            lv_indev_t *indev = lv_indev_active();
            if (indev) {
                lv_point_t pt;
                lv_indev_get_point(indev, &pt);
                lv_area_t area;
                lv_obj_get_coords(g_home_hf_btn, &area);
                int32_t rel = pt.x - area.x1 - HF_PAD - (HF_KNOB_SZ / 2);
                int32_t pct = (rel * 100) / HF_MAX_TRAVEL;
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                if (pct != g_hf_drag_pct) {
                    g_hf_drag_pct = pct;
                    hf_apply_visual(false, pct, true);
                }
            }
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (hf_on) {
            /* Active state: single tap anywhere on the capsule turns Hands-Free OFF */
            g_hf_dragging = false;
            ai_brain_set_handsfree(false);
            hf_apply_visual(false, 0, false);
        } else if (g_hf_dragging) {
            g_hf_dragging = false;
            if (g_hf_drag_pct >= 68) {
                /* Reached unlock threshold -> snap right & enable Hands-Free! */
                g_hf_drag_pct = 100;
                ai_brain_set_handsfree(true);
                hf_apply_visual(true, 100, false);
            } else {
                /* Released early -> snappy spring-back to left */
                lv_anim_t a;
                lv_anim_init(&a);
                lv_anim_set_var(&a, g_home_hf_knob);
                lv_anim_set_values(&a, g_hf_drag_pct, 0);
                lv_anim_set_duration(&a, 140);
                lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
                lv_anim_set_exec_cb(&a, hf_spring_anim_cb);
                lv_anim_start(&a);
                g_hf_drag_pct = 0;
            }
        }
    }
}

static void ai_target_btn_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_control_target_t cur = ai_brain_get_control_target();
    ai_control_target_t next = (cur == AI_TARGET_PC) ? AI_TARGET_PHONE
                             : (cur == AI_TARGET_PHONE ? AI_TARGET_AUTO : AI_TARGET_PC);
    ai_brain_set_control_target(next);
}

static void ai_engine_btn_cb(lv_event_t *e)
{
    (void)e;
    hide_ai_keyboard();
    ai_engine_mode_t cur = ai_brain_get_engine_mode();
    ai_brain_set_engine_mode(cur == AI_ENGINE_MUSE ? AI_ENGINE_XIAOP : AI_ENGINE_MUSE);
}

static void home_quick_ask_cb(lv_event_t *e)
{
    const char *prompt = (const char *)lv_event_get_user_data(e);
    if (prompt && prompt[0]) {
        ai_brain_ask_text(prompt, false);
    }
}

static void ai_quick_chip_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    hide_ai_keyboard();
    if (idx == 0) {
        ai_brain_ask_text("请识别我正对着摄像头展示的物体，并用简短中文介绍一下。", true);
    } else if (idx == 1) {
        ai_brain_ask_text("请识别并提取画面中可见的所有文字、数字或标签内容。", true);
    } else if (idx == 2) {
        ai_brain_ask_text("看看我的桌面或眼前环境，用一句风趣温暖的中文点评一下。", true);
    } else if (idx == 3) {
        if (ai_brain_get_engine_mode() == AI_ENGINE_MUSE) {
            ai_brain_ask_text("你好 Muse！请用两句简短中文跟我打个招呼。", false);
        } else {
            ai_brain_ask_text("你好小P！请用两句简短中文介绍一下你自己。", false);
        }
    } else {
        ai_brain_test_connection();
    }
}

static void ai_send_prompt(bool with_vision)
{
    hide_ai_keyboard();
    const char *txt = g_ai_prompt_ta ? lv_textarea_get_text(g_ai_prompt_ta) : "";
    ai_brain_ask_text(txt, with_vision);
    if (g_ai_prompt_ta) lv_textarea_set_text(g_ai_prompt_ta, "");
}

static void ai_send_photo_btn_cb(lv_event_t *e) { (void)e; ai_send_prompt(true); }
static void ai_send_text_btn_cb(lv_event_t *e)  { (void)e; ai_send_prompt(false); }

static void ai_ta_click_cb(lv_event_t *e)
{
    (void)e;
    show_ai_keyboard();
}

static void ai_kbd_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        ai_send_prompt(true);
    } else if (code == LV_EVENT_CANCEL) {
        hide_ai_keyboard();
    }
}

static void scan_btn_cb(lv_event_t *e)
{
    (void)e;
    hide_keyboard();
    net_manager_request_scan();
}

static void connect_btn_cb(lv_event_t *e)
{
    (void)e;
    trigger_wifi_connect_from_ui();
}

static void disconnect_btn_cb(lv_event_t *e)
{
    (void)e;
    net_manager_disconnect_wifi(true);
}

static void pass_toggle_cb(lv_event_t *e)
{
    (void)e;
    g_pass_masked = !g_pass_masked;
    lv_textarea_set_password_mode(g_pass_ta, g_pass_masked);
    lv_label_set_text(g_pass_toggle_lbl, g_pass_masked ? "显示密码" : "隐藏密码");
}

static void ta_focus_cb(lv_event_t *e)
{
    lv_obj_t *ta = (lv_obj_t *)lv_event_get_target(e);
    show_keyboard_for(ta);
}

static void keyboard_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        lv_obj_t *ta = lv_keyboard_get_textarea(g_keyboard);
        if (ta == g_ssid_ta) {
            lv_obj_add_state(g_pass_ta, LV_STATE_FOCUSED);
            show_keyboard_for(g_pass_ta);
        } else {
            trigger_wifi_connect_from_ui();
        }
    } else if (code == LV_EVENT_CANCEL) {
        hide_keyboard();
    }
}

static void ap_item_click_cb(lv_event_t *e)
{
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= g_cached_ap_count) return;

    lv_textarea_set_text(g_ssid_ta, g_cached_aps[idx].ssid);
    lv_textarea_set_text(g_pass_ta, "");
    if (g_cached_aps[idx].authmode == 0) {
        trigger_wifi_connect_from_ui();
    } else {
        lv_obj_add_state(g_pass_ta, LV_STATE_FOCUSED);
        show_keyboard_for(g_pass_ta);
    }
}

static void rebuild_ap_list(const net_status_t *st)
{
    if (!g_ap_list) return;
    lv_obj_clean(g_ap_list);

    g_cached_ap_count = st->scan_count;
    memcpy(g_cached_aps, st->scan_aps, sizeof(g_cached_aps));

    if (g_cached_ap_count == 0) {
        lv_obj_t *empty = lv_label_create(g_ap_list);
        lv_label_set_text(empty, st->scan_in_progress
                          ? "正在扫描附近 2.4GHz Wi-Fi 网络..."
                          : "暂未发现热点，请点击上方【扫描Wi-Fi】");
        lv_obj_set_style_text_font(empty, ui_font_20(), 0);
        lv_obj_set_style_text_color(empty, lv_color_hex(0x90A4AE), 0);
        return;
    }

    for (uint16_t i = 0; i < g_cached_ap_count; i++) {
        lv_obj_t *row = lv_button_create(g_ap_list);
        lv_obj_set_size(row, lv_pct(100), 54);
        lv_obj_set_style_radius(row, 14, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0xF8F9FC), 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0xE4E8F2), 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_pad_hor(row, 16, 0);
        lv_obj_add_event_cb(row, ap_item_click_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *ssid_lbl = lv_label_create(row);
        lv_label_set_text(ssid_lbl, g_cached_aps[i].ssid);
        lv_obj_set_style_text_font(ssid_lbl, ui_font_20(), 0);
        lv_obj_set_style_text_color(ssid_lbl, lv_color_hex(0x1B1F2E), 0);
        lv_obj_align(ssid_lbl, LV_ALIGN_LEFT_MID, 0, 0);

        char sig[40];
        snprintf(sig, sizeof(sig), "%d dBm  |  %s",
                 (int)g_cached_aps[i].rssi,
                 g_cached_aps[i].authmode == 0 ? "开放" : "加密");
        lv_color_t sig_col = (g_cached_aps[i].rssi > -62) ? lv_color_hex(0x16A34A)
                           : (g_cached_aps[i].rssi > -76) ? lv_color_hex(0xD97706)
                                                          : lv_color_hex(0xE11D48);

        lv_obj_t *sig_lbl = lv_label_create(row);
        lv_label_set_text(sig_lbl, sig);
        lv_obj_set_style_text_font(sig_lbl, ui_font_20(), 0);
        lv_obj_set_style_text_color(sig_lbl, sig_col, 0);
        lv_obj_align(sig_lbl, LV_ALIGN_RIGHT_MID, 0, 0);
    }
}

/* ==================== USB Mouse LVGL Pointer Read Callback ==================== */

static void usb_mouse_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    int32_t vtx = 0, vty = 0;
    bool vtp = false;
    if (screen_mirror_get_touch(&vtx, &vty, &vtp)) {
        data->point.x = vtx;
        data->point.y = vty;
        data->state = vtp ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        return;
    }

    usb_hid_state_t ms;
    usb_hid_get_mouse_state(&ms);

    data->point.x = ms.x;
    data->point.y = ms.y;
    data->state = (ms.mouse_connected && ms.left_btn)
                  ? LV_INDEV_STATE_PRESSED
                  : LV_INDEV_STATE_RELEASED;

    /* Auto-show/hide crisp arrow cursor on hot-plug/unplug */
    if (g_mouse_cursor && ms.mouse_connected != g_cursor_visible) {
        g_cursor_visible = ms.mouse_connected;
        if (g_cursor_visible) {
            lv_obj_remove_flag(g_mouse_cursor, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_mouse_cursor, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Mouse wheel scrolls AP list or AI reply card smoothly */
    if (ms.mouse_connected && ms.wheel_delta != 0) {
        if (g_ai_reply_card && g_ai_modal && !lv_obj_has_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_scroll_by(g_ai_reply_card, 0, ms.wheel_delta * 45, LV_ANIM_ON);
        } else if (g_ap_list && g_net_modal && !lv_obj_has_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_scroll_by(g_ap_list, 0, ms.wheel_delta * 45, LV_ANIM_ON);
        }
    }

    /* Right-click shortcut: close active modal / drawer if open, otherwise cycle Jarvis mood */
    if (ms.mouse_connected && ms.right_btn && !g_prev_right_btn) {
        if (ui_tablet_os_is_cc_open()) {
            ui_tablet_os_close_cc();
        } else if (ui_proactive_any_open()) {
            ui_proactive_close_all();
        } else if (ui_tablet_os_any_app_open()) {
            ui_tablet_os_close_apps();
        } else if (g_ai_modal && !lv_obj_has_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN)) {
            close_ai_modal_cb(NULL);
        } else if (g_vision_modal && !lv_obj_has_flag(g_vision_modal, LV_OBJ_FLAG_HIDDEN)) {
            close_vision_modal_cb(NULL);
        } else if (g_audio_modal && !lv_obj_has_flag(g_audio_modal, LV_OBJ_FLAG_HIDDEN)) {
            close_audio_modal_cb(NULL);
        } else if (g_net_modal && !lv_obj_has_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN)) {
            close_net_modal_cb(NULL);
        } else if (g_rf_modal && !lv_obj_has_flag(g_rf_modal, LV_OBJ_FLAG_HIDDEN)) {
            close_rf_modal_cb(NULL);
        } else {
            apply_jarvis_state((jarvis_state_t)((g_state + 1) % 4), true);
        }
    }
    g_prev_right_btn = (ms.mouse_connected && ms.right_btn);
}

/* ==================== Main Screen Event Callbacks ==================== */

static void mode_btn_cb(lv_event_t *e)
{
    jarvis_state_t target = (jarvis_state_t)(uintptr_t)lv_event_get_user_data(e);
    apply_jarvis_state(target, true);
}

static void brightness_slider_cb(lv_event_t *e)
{
    lv_obj_t *slider = (lv_obj_t *)lv_event_get_target(e);
    apply_brightness((int)lv_slider_get_value(slider), false);
}

/* ==================== 50ms UI Timer (Animation + Network + Web + USB Kbd) ==================== */

static void ui_tick_timer_cb(lv_timer_t *t)
{
    (void)t;

    /* 1. Feed physical USB Keyboard + Remote Mirror Keyboard keystrokes into active modal */
    char key_ch = 0;
    while (usb_hid_pop_key(&key_ch) || screen_mirror_pop_key(&key_ch)) {
        if (g_ai_modal && !lv_obj_has_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN)) {
            if (key_ch == 0x1B) {
                close_ai_modal_cb(NULL);
            } else if (key_ch == '\n') {
                ai_send_prompt(true);
            } else if (g_ai_prompt_ta) {
                if (key_ch == '\b') {
                    lv_textarea_delete_char(g_ai_prompt_ta);
                } else if (key_ch >= 0x20 && key_ch <= 0x7E) {
                    lv_textarea_add_char(g_ai_prompt_ta, (uint32_t)key_ch);
                }
            }
        } else if (g_vision_modal && !lv_obj_has_flag(g_vision_modal, LV_OBJ_FLAG_HIDDEN)) {
            if (key_ch == 0x1B) {
                close_vision_modal_cb(NULL);
            } else if (key_ch == ' ') {
                cam_capture_btn_cb(NULL);
            }
        } else if (g_audio_modal && !lv_obj_has_flag(g_audio_modal, LV_OBJ_FLAG_HIDDEN)) {
            if (key_ch == 0x1B) {
                close_audio_modal_cb(NULL);
            }
        } else if (g_net_modal && !lv_obj_has_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN)) {
            if (key_ch == 0x1B) {
                close_net_modal_cb(NULL);
            } else if (key_ch == '\n') {
                if (g_active_ta == g_ssid_ta) {
                    g_active_ta = g_pass_ta;
                    lv_obj_add_state(g_pass_ta, LV_STATE_FOCUSED);
                } else {
                    trigger_wifi_connect_from_ui();
                }
            } else if (g_active_ta) {
                if (key_ch == '\b') {
                    lv_textarea_delete_char(g_active_ta);
                } else if (key_ch >= 0x20 && key_ch <= 0x7E) {
                    lv_textarea_add_char(g_active_ta, (uint32_t)key_ch);
                }
            }
        }
    }

    /* 2. Drain commands sent from Web Portal (Core 0) cleanly on LVGL thread */
    bool do_mode = false, do_br = false, do_msg = false;
    int req_mode = 0, req_br = 60;
    char req_msg[192] = {0};

    portENTER_CRITICAL(&g_cmd_mux);
    if (g_web_cmd.has_mode) {
        do_mode = true;
        req_mode = g_web_cmd.mode;
        g_web_cmd.has_mode = false;
    }
    if (g_web_cmd.has_brightness) {
        do_br = true;
        req_br = g_web_cmd.brightness;
        g_web_cmd.has_brightness = false;
    }
    if (g_web_cmd.has_msg) {
        do_msg = true;
        snprintf(req_msg, sizeof(req_msg), "%s", g_web_cmd.msg);
        g_web_cmd.has_msg = false;
    }
    portEXIT_CRITICAL(&g_cmd_mux);

    if (do_br) {
        apply_brightness(req_br, true);
    }
    if (do_msg) {
        snprintf(g_custom_msg, sizeof(g_custom_msg), "%s", req_msg);
        g_custom_subtitle = true;
        apply_jarvis_state(g_state, false);
    }
    if (do_mode) {
        apply_jarvis_state((jarvis_state_t)req_mode, false);
    }

    /* 3. Eye blink, voice reaction & scan animations (wall-clock + diff-only) */
    static int32_t s_prev_eye_offset = 0;
    static int32_t s_prev_eye_h = -1;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);

    bool audio_modal_open = (g_audio_modal && !lv_obj_has_flag(g_audio_modal, LV_OBJ_FLAG_HIDDEN));
    bool net_modal_open = (g_net_modal && !lv_obj_has_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN));
    bool vision_modal_open = (g_vision_modal && !lv_obj_has_flag(g_vision_modal, LV_OBJ_FLAG_HIDDEN));
    bool ai_modal_open = (g_ai_modal && !lv_obj_has_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN));
    bool rf_modal_open = (g_rf_modal && !lv_obj_has_flag(g_rf_modal, LV_OBJ_FLAG_HIDDEN));
    bool any_modal_open = audio_modal_open || net_modal_open || vision_modal_open ||
                          ai_modal_open || rf_modal_open || ui_tablet_os_any_app_open() ||
                          ui_proactive_any_open() || ui_tablet_os_is_standby();

    /* Drain cross-core StandBy, Night Dark Mode & AIDA64 PC Dashboard requests */
    if (g_req_standby >= 0) {
        bool en = (g_req_standby != 0);
        g_req_standby = -1;
        ui_tablet_os_set_standby(en);
    }
    if (g_req_dark_mode >= 0) {
        bool en = (g_req_dark_mode != 0);
        g_req_dark_mode = -1;
        ui_tablet_os_set_dark_mode(en);
    }
    if (g_req_pc_dash >= 0) {
        bool en = (g_req_pc_dash != 0);
        g_req_pc_dash = -1;
        if (en) ui_proactive_open_pc_dash();
        else    ui_proactive_close_pc_dash();
    }

    /* Pause Lottie ThorVG vector animation when full-screen apps or StandBy cover desktop -> 0% overhead */
    ui_lottie_halo_set_paused(any_modal_open);

    audio_status_t ast;
    bool have_ast = false;
    if (audio_modal_open || g_state == JARVIS_LISTEN) {
        audio_engine_get_status(&ast);
        have_ast = true;
    }

    if (!any_modal_open && g_state == JARVIS_LISTEN) {
        /* Gentle bounce ONLY while actively listening (keeps IDLE desktop 0% CPU -> ultra snappy!) */
        if (g_hero_mascot_img) {
            static int32_t s_prev_float_y = -999;
            static const int32_t bob[4] = { 0, -4, -2, 2 };
            uint32_t ph = (now_ms / 240U) % 4U;
            int32_t fy = bob[ph];
            if (have_ast && ast.ready && ast.mic_level > 12) {
                fy -= 3;
            }
            if (fy != s_prev_float_y) {
                s_prev_float_y = fy;
                lv_obj_align(g_hero_mascot_img, LV_ALIGN_CENTER, 0, -10 + fy);
            }
        }
    }

    /* 3b. Audio Studio live 10Hz visualizer & controls (strictly diff-only, runs ONLY when open) */
    static uint32_t s_last_aud_ms = 0;
    static int32_t s_prev_bar_h[AUDIO_VIS_BARS] = {0};
    static uint8_t s_prev_bar_bkt[AUDIO_VIS_BARS] = {0};
    static char s_prev_ast_txt[180] = {0};
    static char s_prev_clip_txt[160] = {0};
    static char s_prev_lvl_txt[40] = {0};
    static int s_prev_vad = -1;
    static int s_prev_vol = -1;
    static int s_prev_gain = -1;
    static char s_prev_rec_lbl[40] = {0};
    static char s_prev_play_lbl[40] = {0};
    static int s_prev_rec_act = -1;
    static int s_prev_echo_act = -1;

    if (audio_modal_open && have_ast && (now_ms - s_last_aud_ms) >= 100U) {
        s_last_aud_ms = now_ms;

        for (int i = 0; i < AUDIO_VIS_BARS; i++) {
            uint8_t v = ast.bars[i];
            int32_t raw_h = 8 + ((int32_t)v * 86) / 100;
            int32_t q_h = (raw_h / 6) * 6;
            if (q_h < 8) q_h = 8;
            if (q_h != s_prev_bar_h[i]) {
                s_prev_bar_h[i] = q_h;
                lv_obj_set_height(g_vis_bars[i], q_h);
            }
            uint8_t bkt = (v >= 72) ? 2 : (v >= 35 ? 1 : 0);
            if (bkt != s_prev_bar_bkt[i]) {
                s_prev_bar_bkt[i] = bkt;
                uint32_t col = (bkt == 2) ? 0xEC3B83 : (bkt == 1 ? 0xA855F7 : 0x38BDF8);
                lv_obj_set_style_bg_color(g_vis_bars[i], lv_color_hex(col), 0);
            }
        }

        char st_txt[180];
        offline_sr_status_t osr;
        offline_sr_get_status(&osr);
        if (osr.wn_ready) {
            snprintf(st_txt, sizeof(st_txt), "状态: %.52s | 0ms唤醒:【%s】%s",
                     ast.note, osr.wake_label, osr.mn_ready ? "+12条离线指令" : "");
        } else {
            snprintf(st_txt, sizeof(st_txt), "状态: %.80s  |  16kHz 单声道", ast.note);
        }
        if (strcmp(st_txt, s_prev_ast_txt) != 0) {
            strcpy(s_prev_ast_txt, st_txt);
            lv_label_set_text(g_audio_status_lbl, st_txt);
        }

        char lvl_txt[40];
        snprintf(lvl_txt, sizeof(lvl_txt), "麦克风: %3u%%", (unsigned)ast.mic_level);
        if (strcmp(lvl_txt, s_prev_lvl_txt) != 0) {
            strcpy(s_prev_lvl_txt, lvl_txt);
            lv_label_set_text(g_audio_lvl_lbl, lvl_txt);
        }

        int vad_i = ast.voice_active ? 1 : 0;
        if (vad_i != s_prev_vad) {
            s_prev_vad = vad_i;
            lv_label_set_text(g_audio_vad_lbl, vad_i ? "检测到人声" : "环境安静");
            lv_color_t vc = vad_i ? lv_color_hex(0x16A34A) : lv_color_hex(0x666E80);
            lv_obj_set_style_bg_color(g_audio_vad_pill, lv_color_hex(vad_i ? 0xEDFBF2 : 0xF3F5FA), 0);
            lv_obj_set_style_text_color(g_audio_vad_lbl, vc, 0);
            lv_obj_set_style_border_color(g_audio_vad_pill, vc, 0);
        }

        char clip_txt[160];
        if (ast.mode == AUDIO_MODE_RECORDING) {
            snprintf(clip_txt, sizeof(clip_txt), "正在录制到 PSRAM: %.1f秒 / 最长 %d.0秒（说完请点停止）",
                     (float)ast.rec_ms / 1000.0f, AUDIO_MAX_RECORD_SEC);
        } else if (ast.mode == AUDIO_MODE_PLAYING_REC) {
            snprintf(clip_txt, sizeof(clip_txt), "正在回放录音: %.1f秒 / %.1f秒",
                     (float)ast.play_ms / 1000.0f, (float)ast.rec_ms / 1000.0f);
        } else if (ast.rec_ms > 0) {
            snprintf(clip_txt, sizeof(clip_txt), "PSRAM 录音缓存: 已存 %.1f秒语音（点击【回放录音】收听）",
                     (float)ast.rec_ms / 1000.0f);
        } else {
            snprintf(clip_txt, sizeof(clip_txt), "PSRAM 录音缓存: 空（点击【开始录音】最长可录 %d 秒）",
                     AUDIO_MAX_RECORD_SEC);
        }
        if (strcmp(clip_txt, s_prev_clip_txt) != 0) {
            strcpy(s_prev_clip_txt, clip_txt);
            lv_label_set_text(g_audio_clip_lbl, clip_txt);
        }

        int rec_act = (ast.mode == AUDIO_MODE_RECORDING) ? 1 : 0;
        char rec_lbl[40];
        if (rec_act) {
            snprintf(rec_lbl, sizeof(rec_lbl), "停止 %.1fs", (float)ast.rec_ms / 1000.0f);
        } else {
            snprintf(rec_lbl, sizeof(rec_lbl), "开始录音");
        }
        if (strcmp(rec_lbl, s_prev_rec_lbl) != 0) {
            strcpy(s_prev_rec_lbl, rec_lbl);
            lv_label_set_text(g_rec_btn_lbl, rec_lbl);
        }
        if (rec_act != s_prev_rec_act) {
            s_prev_rec_act = rec_act;
            lv_obj_set_style_bg_color(g_rec_btn, lv_color_hex(rec_act ? 0xE11D48 : 0xFFF1F3), 0);
            lv_obj_set_style_text_color(g_rec_btn_lbl, lv_color_hex(rec_act ? 0xFFFFFF : 0xE11D48), 0);
        }

        char play_lbl[40];
        if (ast.mode == AUDIO_MODE_PLAYING_REC) {
            snprintf(play_lbl, sizeof(play_lbl), "播放 %.1fs", (float)ast.play_ms / 1000.0f);
        } else {
            snprintf(play_lbl, sizeof(play_lbl), "回放录音");
        }
        if (strcmp(play_lbl, s_prev_play_lbl) != 0) {
            strcpy(s_prev_play_lbl, play_lbl);
            lv_label_set_text(g_play_btn_lbl, play_lbl);
        }

        int echo_act = (ast.mode == AUDIO_MODE_ECHO) ? 1 : 0;
        if (echo_act != s_prev_echo_act) {
            s_prev_echo_act = echo_act;
            lv_label_set_text(g_echo_btn_lbl, echo_act ? "回声: 开" : "0.35s回声");
            lv_obj_set_style_bg_color(g_echo_btn, lv_color_hex(echo_act ? 0xF59E0B : 0xFFF7ED), 0);
            lv_obj_set_style_text_color(g_echo_btn_lbl, lv_color_hex(echo_act ? 0xFFFFFF : 0xB45309), 0);
        }

        if (ast.volume != s_prev_vol) {
            s_prev_vol = ast.volume;
            char vtxt[40];
            snprintf(vtxt, sizeof(vtxt), "喇叭音量: %d%%", ast.volume);
            lv_label_set_text(g_vol_label, vtxt);
            if (g_vol_slider && !lv_obj_has_state(g_vol_slider, LV_STATE_PRESSED)) {
                lv_slider_set_value(g_vol_slider, ast.volume, LV_ANIM_OFF);
            }
        }

        if (ast.mic_gain_db != s_prev_gain) {
            s_prev_gain = ast.mic_gain_db;
            for (int i = 0; i < 3; i++) {
                bool on = (g_gain_vals[i] == ast.mic_gain_db);
                lv_obj_set_style_bg_color(g_gain_btns[i], lv_color_hex(on ? 0x16A34A : 0xF7F8FC), 0);
                lv_obj_set_style_border_color(g_gain_btns[i], lv_color_hex(on ? 0x16A34A : 0xDCE2EF), 0);
                lv_obj_t *gl = lv_obj_get_child(g_gain_btns[i], 0);
                if (gl) lv_obj_set_style_text_color(gl, lv_color_hex(on ? 0xFFFFFF : 0x5D6578), 0);
            }
        }
    }

    /* 3c. Vision Studio live viewfinder (~12.5 FPS -> zero DSI underrun!) + diff-only telemetry */
    static uint32_t s_last_cam_draw_ms = 0;
    static uint32_t s_last_cam_ui_ms = 0;
    static char s_prev_cam_hud[96] = {0};
    static char s_prev_cam_note[120] = {0};
    static char s_prev_cam_info[340] = {0};
    static int s_prev_cam_frozen = -1;
    static int s_prev_cam_awb = -1;
    static int s_prev_cam_ccm = -1;
    static int s_prev_cam_flip = -1;
    static int s_prev_cam_exp = -1;

    if (vision_modal_open) {
        /* Clear shutter white border flash smoothly after 220ms */
        if (g_cam_flash_until_ms != 0 && now_ms >= g_cam_flash_until_ms) {
            g_cam_flash_until_ms = 0;
            if (g_cam_frame_box) {
                lv_obj_set_style_border_color(g_cam_frame_box, lv_color_hex(0xEC3B83), 0);
                lv_obj_set_style_border_width(g_cam_frame_box, 2, 0);
            }
        }

        if (!g_cam_frozen && (now_ms - s_last_cam_draw_ms) >= 80U) {
            const uint8_t *px = camera_engine_acquire_display_frame(&g_cam_last_seq);
            if (px && g_cam_img) {
                s_last_cam_draw_ms = now_ms;
                g_cam_img_dsc.data = px;
                if (!g_cam_src_bound) {
                    g_cam_src_bound = true;
                    lv_image_set_src(g_cam_img, &g_cam_img_dsc);
                    lv_obj_remove_flag(g_cam_img, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_invalidate(g_cam_img);
                }
            }
        }

        if ((now_ms - s_last_cam_ui_ms) >= 300U) {
            s_last_cam_ui_ms = now_ms;
            camera_status_t cst;
            camera_engine_get_status(&cst);
            face_who_status_t fst;
            face_who_get_status(&fst);

            /* Update live ESP-WHO face bounding boxes + 5 facial landmarks overlay */
            if (fst.update_seq != g_face_last_seq) {
                g_face_last_seq = fst.update_seq;
                for (int i = 0; i < FACE_WHO_MAX_FACES; i++) {
                    if (!g_face_box[i]) continue;
                    if (fst.enabled && i < fst.face_count) {
                        const face_who_box_t *fb = &fst.faces[i];
                        int bw = fb->x2 - fb->x1;
                        int bh = fb->y2 - fb->y1;
                        if (bw < 24) bw = 24;
                        if (bh < 24) bh = 24;
                        bool known = (fb->recognized_id > 0);
                        uint32_t col = known ? 0x22C55E : 0xEC3B83;
                        lv_obj_set_pos(g_face_box[i], fb->x1 + 4, fb->y1 + 4);
                        lv_obj_set_size(g_face_box[i], bw, bh);
                        lv_obj_set_style_border_color(g_face_box[i], lv_color_hex(col), 0);
                        lv_obj_remove_flag(g_face_box[i], LV_OBJ_FLAG_HIDDEN);
                        if (g_face_tag[i]) {
                            char tag_txt[48];
                            if (known) {
                                snprintf(tag_txt, sizeof(tag_txt), "主人 ID#%d %.0f%%",
                                         fb->recognized_id, fb->similarity * 100.0f);
                            } else {
                                snprintf(tag_txt, sizeof(tag_txt), "%s %.0f%%",
                                         fst.enrolled_count > 0 ? "陌生人" : "人脸", fb->score * 100.0f);
                            }
                            lv_label_set_text(g_face_tag[i], tag_txt);
                            lv_obj_set_style_bg_color(g_face_tag[i], lv_color_hex(col), 0);
                            int ty = (fb->y1 >= 30) ? (fb->y1 - 26) : (fb->y1 + 8);
                            lv_obj_set_pos(g_face_tag[i], fb->x1 + 4, ty);
                            lv_obj_remove_flag(g_face_tag[i], LV_OBJ_FLAG_HIDDEN);
                        }
                    } else {
                        lv_obj_add_flag(g_face_box[i], LV_OBJ_FLAG_HIDDEN);
                        if (g_face_tag[i]) lv_obj_add_flag(g_face_tag[i], LV_OBJ_FLAG_HIDDEN);
                    }
                }
                /* Draw 5 facial landmarks (eyes, nose, mouth corners) for primary detected face */
                for (int k = 0; k < 5; k++) {
                    if (!g_face_kpt[k]) continue;
                    if (fst.enabled && fst.face_count > 0) {
                        int kx = fst.faces[0].kpt[k * 2];
                        int ky = fst.faces[0].kpt[k * 2 + 1];
                        if (kx > 0 && ky > 0) {
                            lv_obj_set_pos(g_face_kpt[k], kx + 1, ky + 1);
                            lv_obj_remove_flag(g_face_kpt[k], LV_OBJ_FLAG_HIDDEN);
                        } else {
                            lv_obj_add_flag(g_face_kpt[k], LV_OBJ_FLAG_HIDDEN);
                        }
                    } else {
                        lv_obj_add_flag(g_face_kpt[k], LV_OBJ_FLAG_HIDDEN);
                    }
                }
                if (g_cam_face_btn && g_cam_face_lbl) {
                    lv_label_set_text(g_cam_face_lbl, fst.enabled ? "人脸AI: 开" : "人脸AI: 关");
                    lv_obj_set_style_bg_color(g_cam_face_btn, lv_color_hex(fst.enabled ? 0xEC3B83 : 0xF5F0FF), 0);
                    lv_obj_set_style_border_color(g_cam_face_btn, lv_color_hex(fst.enabled ? 0xEC3B83 : 0xC4B5FD), 0);
                    lv_obj_set_style_text_color(g_cam_face_lbl, lv_color_hex(fst.enabled ? 0xFFFFFF : 0x6D28D9), 0);
                }
            }

            net_status_t nst;
            net_manager_get_status(&nst);
            const char *ip = (nst.eth_state == NET_ETH_GOT_IP) ? nst.eth_ip
                           : (nst.wifi_state == NET_WIFI_CONNECTED ? nst.wifi_ip : "");

            char hud[96];
            if (g_cam_frozen) {
                snprintf(hud, sizeof(hud), "画面已定格  |  800x640 RGB565");
            } else if (cst.streaming) {
                if (fst.enabled) {
                    snprintf(hud, sizeof(hud), "实时 %.1ffps | ESP-WHO %d人脸 %lums",
                             (float)cst.fps_x10 / 10.0f, fst.face_count, (unsigned long)fst.infer_ms);
                } else {
                    snprintf(hud, sizeof(hud), "实时 %.1f fps  |  800x640 硬件ISP",
                             (float)cst.fps_x10 / 10.0f);
                }
            } else {
                snprintf(hud, sizeof(hud), "正在启动 OV5647 摄像头...");
            }
            if (strcmp(hud, s_prev_cam_hud) != 0) {
                strcpy(s_prev_cam_hud, hud);
                lv_label_set_text(g_cam_hud_lbl, hud);
            }

            char note_buf[120];
            snprintf(note_buf, sizeof(note_buf), "%.90s", fst.enabled ? fst.note : cst.note);
            if (strcmp(note_buf, s_prev_cam_note) != 0) {
                strcpy(s_prev_cam_note, note_buf);
                lv_label_set_text(g_cam_note_lbl, note_buf);
            }

            char info[360];
            snprintf(info, sizeof(info),
                     "滤镜:%s | 已拍%lu张 | ESP-DL 均%lums\n"
                     "ESP-WHO: %s (库%d人) | WB %.2f/%.2f\n"
                     "MJPEG实时流: http://%s:81/stream",
                     camera_engine_get_isp_preset_name(cst.isp_preset),
                     (unsigned long)cst.photo_count,
                     (unsigned long)(fst.avg_infer_ms ? fst.avg_infer_ms : fst.infer_ms),
                     fst.enabled ? (fst.last_recognized_id > 0 ? "认出主人" : "检测中") : "待机",
                     fst.enrolled_count,
                     (float)cst.wb_r / 256.0f, (float)cst.wb_b / 256.0f,
                     ip[0] ? ip : "<IP>");
            if (strcmp(info, s_prev_cam_info) != 0) {
                strcpy(s_prev_cam_info, info);
                lv_label_set_text(g_cam_info_lbl, info);
            }

            static int s_prev_isp_p = -1;
            if (cst.isp_preset != s_prev_isp_p) {
                s_prev_isp_p = cst.isp_preset;
                for (int i = 0; i < 4; i++) {
                    if (!g_cam_isp_btn[i]) continue;
                    bool on = (i == cst.isp_preset);
                    lv_obj_set_style_bg_color(g_cam_isp_btn[i], lv_color_hex(on ? 0xEC3B83 : 0xF7F8FC), 0);
                    lv_obj_set_style_border_color(g_cam_isp_btn[i], lv_color_hex(on ? 0xEC3B83 : 0xDCE2EF), 0);
                    lv_obj_t *l = lv_obj_get_child(g_cam_isp_btn[i], 0);
                    if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xFFFFFF : 0x5D6578), 0);
                }
            }

            int frz = g_cam_frozen ? 1 : 0;
            if (frz != s_prev_cam_frozen) {
                s_prev_cam_frozen = frz;
                lv_label_set_text(g_cam_freeze_lbl, frz ? "恢复实时预览" : "定格当前画面");
                lv_obj_set_style_bg_color(g_cam_freeze_btn, lv_color_hex(frz ? 0x16A34A : 0xEDFBF2), 0);
                lv_obj_set_style_text_color(g_cam_freeze_lbl, lv_color_hex(frz ? 0xFFFFFF : 0x14804A), 0);
            }

            int awb_i = cst.awb_enabled ? 1 : 0;
            if (awb_i != s_prev_cam_awb) {
                s_prev_cam_awb = awb_i;
                lv_label_set_text(g_cam_awb_lbl, awb_i ? "自动白平衡: 开" : "自动白平衡: 关");
                lv_obj_set_style_bg_color(g_cam_awb_btn, lv_color_hex(awb_i ? 0xEEF8FF : 0xF7F8FC), 0);
                lv_obj_set_style_border_color(g_cam_awb_btn, lv_color_hex(awb_i ? 0x38BDF8 : 0xDCE2EF), 0);
                lv_obj_set_style_text_color(g_cam_awb_lbl, lv_color_hex(awb_i ? 0x0369A1 : 0x666E80), 0);
            }

            int ccm_i = cst.ccm_enabled ? 1 : 0;
            if (ccm_i != s_prev_cam_ccm) {
                s_prev_cam_ccm = ccm_i;
                lv_label_set_text(g_cam_ccm_lbl, ccm_i ? "鲜艳色彩: 开" : "鲜艳色彩: 关");
                lv_obj_set_style_bg_color(g_cam_ccm_btn, lv_color_hex(ccm_i ? 0xF4F0FF : 0xF7F8FC), 0);
                lv_obj_set_style_border_color(g_cam_ccm_btn, lv_color_hex(ccm_i ? 0xA855F7 : 0xDCE2EF), 0);
                lv_obj_set_style_text_color(g_cam_ccm_lbl, lv_color_hex(ccm_i ? 0x6D28D9 : 0x666E80), 0);
            }

            int flp_i = cst.flip_180 ? 1 : 0;
            if (flp_i != s_prev_cam_flip) {
                s_prev_cam_flip = flp_i;
                lv_label_set_text(g_cam_flip_lbl, flp_i ? "画面翻转: 开" : "画面翻转: 关");
                lv_obj_set_style_bg_color(g_cam_flip_btn, lv_color_hex(flp_i ? 0xFFF7ED : 0xF7F8FC), 0);
                lv_obj_set_style_border_color(g_cam_flip_btn, lv_color_hex(flp_i ? 0xF59E0B : 0xDCE2EF), 0);
                lv_obj_set_style_text_color(g_cam_flip_lbl, lv_color_hex(flp_i ? 0xB45309 : 0x666E80), 0);
            }

            if (cst.exposure_level != s_prev_cam_exp) {
                s_prev_cam_exp = cst.exposure_level;
                static const char *exp_names[4] = { "曝光: 偏暗", "曝光: 自动", "曝光: 明亮", "曝光: 最亮" };
                int eidx = (cst.exposure_level >= 0 && cst.exposure_level < 4) ? cst.exposure_level : 1;
                lv_label_set_text(g_cam_exp_lbl, exp_names[eidx]);
            }
        }
    }

    /* 3d. AI Brain Studio diff-only updates + Main-Face expression auto-sync */
    static uint32_t s_last_ai_ui_ms = 0;
    static ai_state_t s_prev_ai_state = AI_STATE_IDLE;
    static uint32_t s_prev_ai_seq = 0;
    static char s_prev_ai_status[240] = {0};
    static char s_prev_ai_you[320] = {0};
    static int s_prev_vsee = -1;
    static int s_prev_vchat = -1;
    static int s_prev_hf = -1;

    if ((now_ms - s_last_ai_ui_ms) >= 250U) {
        s_last_ai_ui_ms = now_ms;
        ai_status_t aist;
        ai_brain_get_status(&aist);

        /* Auto-wake StandBy screensaver on any voice wakeup or active AI request */
        if (ui_tablet_os_is_standby() && (aist.busy || aist.state != AI_STATE_IDLE)) {
            ui_tablet_os_set_standby(false);
        }

        /* Auto-sync Jarvis face eyes when AI pipeline transitions */
        if (aist.state != s_prev_ai_state) {
            s_prev_ai_state = aist.state;
            if (aist.state == AI_STATE_CAPTURING_PHOTO) {
                apply_jarvis_state(JARVIS_VISION, false);
            } else if (aist.state == AI_STATE_RECORDING_VOICE) {
                apply_jarvis_state(JARVIS_LISTEN, false);
            } else if (aist.state == AI_STATE_TRANSCRIBING || aist.state == AI_STATE_THINKING) {
                apply_jarvis_state(JARVIS_THINK, false);
            } else if (aist.state == AI_STATE_IDLE) {
                apply_jarvis_state(JARVIS_IDLE, false);
            }
        }

        /* Always sync live AI status, prompt, reply, voice & handsfree controls to BOTH Home AIMA Cockpit and AI Modal */
        {
            net_status_t nst;
            net_manager_get_status(&nst);
            const char *ip = (nst.eth_state == NET_ETH_GOT_IP) ? nst.eth_ip
                           : (nst.wifi_state == NET_WIFI_CONNECTED ? nst.wifi_ip : "");

            char st_line[240];
            snprintf(st_line, sizeof(st_line), "%.120s  |  网页配置: %s%s",
                     aist.status_note,
                     ip[0] ? "http://" : "未联网",
                     ip[0] ? ip : "");
            if (strcmp(st_line, s_prev_ai_status) != 0) {
                strcpy(s_prev_ai_status, st_line);
                if (g_ai_status_lbl) lv_label_set_text(g_ai_status_lbl, st_line);
                if (g_home_ai_meta) {
                    char hm[160];
                    snprintf(hm, sizeof(hm), "%s  |  %.96s",
                             ai_brain_get_engine_mode() == AI_ENGINE_MUSE ? "Meta Muse" : "小P 智行管家",
                             aist.status_note);
                    lv_label_set_text(g_home_ai_meta, hm);
                }
            }

            char you_line[320];
            if (aist.last_prompt[0] != '\0') {
                snprintf(you_line, sizeof(you_line), "你: %.250s", aist.last_prompt);
            } else {
                snprintf(you_line, sizeof(you_line), "提示: 点下方【语音对话】或快捷卡片，与小P / Meta Muse 实时互动！");
            }
            if (strcmp(you_line, s_prev_ai_you) != 0) {
                strcpy(s_prev_ai_you, you_line);
                if (g_ai_you_lbl) lv_label_set_text(g_ai_you_lbl, you_line);
                if (g_home_you_lbl) lv_label_set_text(g_home_you_lbl, you_line);
            }

            if (aist.reply_seq != s_prev_ai_seq || s_prev_ai_seq == 0) {
                s_prev_ai_seq = aist.reply_seq ? aist.reply_seq : 1;
                const char *rtxt = aist.last_reply[0]
                    ? aist.last_reply
                    : "你好！10.1 寸小P OS 智控台已上线。支持语音对话、拍图识物、控电脑、控华为平板、点歌与射频雷达！";
                if (g_ai_reply_lbl) lv_label_set_text(g_ai_reply_lbl, rtxt);
                if (g_ai_reply_card) lv_obj_scroll_to_y(g_ai_reply_card, 0, LV_ANIM_OFF);
                if (g_home_reply_lbl) lv_label_set_text(g_home_reply_lbl, rtxt);
                if (g_home_chat_box) lv_obj_scroll_to_y(g_home_chat_box, 0, LV_ANIM_OFF);

                /* Xiaozhi-inspired Auto Emotion Tagging from latest AI reply */
                if (g_home_ai_meta && aist.last_reply[0]) {
                    const char *mood = "智能响应";
                    if (strstr(rtxt, "晚安") || strstr(rtxt, "早点休息")) mood = "晚安好梦";
                    else if (strstr(rtxt, "歌") || strstr(rtxt, "音乐") || strstr(rtxt, "播放")) mood = "音乐律动";
                    else if (strstr(rtxt, "提醒") || strstr(rtxt, "加衣") || strstr(rtxt, "注意")) mood = "贴心提醒";
                    else if (strstr(rtxt, "失败") || strstr(rtxt, "错误") || strstr(rtxt, "抱歉")) mood = "异常提示";
                    else if (strstr(rtxt, "完成") || strstr(rtxt, "成功") || strstr(rtxt, "哈哈") || strstr(rtxt, "开心")) mood = "愉悦开心";
                    char em[128];
                    snprintf(em, sizeof(em), "%s · [%s] | %.56s",
                             ai_brain_get_engine_mode() == AI_ENGINE_MUSE ? "Meta Muse" : "小P OS",
                             mood, aist.status_note);
                    lv_label_set_text(g_home_ai_meta, em);
                }
            }

            int vsee_on = (aist.voice_recording && aist.voice_with_vision) ? 1 : 0;
            if (vsee_on != s_prev_vsee) {
                s_prev_vsee = vsee_on;
                if (g_ai_vsee_lbl) {
                    lv_label_set_text(g_ai_vsee_lbl, vsee_on ? "停止并发送(含图)" : "语音 + 识图");
                    lv_obj_set_style_text_color(g_ai_vsee_lbl, lv_color_hex(vsee_on ? 0xFFFFFF : 0x14804A), 0);
                }
                if (g_ai_vsee_btn) lv_obj_set_style_bg_color(g_ai_vsee_btn, lv_color_hex(vsee_on ? 0xE11D48 : 0xEDFBF2), 0);
                if (g_home_vsee_lbl) {
                    lv_label_set_text(g_home_vsee_lbl, vsee_on ? "停止发送(含图)" : "语音 + 识图");
                    lv_obj_set_style_text_color(g_home_vsee_lbl, lv_color_hex(vsee_on ? 0xFFFFFF : 0x6D28D9), 0);
                }
                if (g_home_vsee_btn) {
                    lv_obj_set_style_bg_color(g_home_vsee_btn, lv_color_hex(vsee_on ? 0xE11D48 : 0xF4F0FF), 0);
                }
            }

            int vchat_on = (aist.voice_recording && !aist.voice_with_vision) ? 1 : 0;
            if (vchat_on != s_prev_vchat) {
                s_prev_vchat = vchat_on;
                if (g_ai_vchat_lbl) lv_label_set_text(g_ai_vchat_lbl, vchat_on ? "停止并发送语音" : "语音对话");
                if (g_ai_vchat_btn) lv_obj_set_style_bg_color(g_ai_vchat_btn, lv_color_hex(vchat_on ? 0xE11D48 : 0xEC3B83), 0);
                if (g_home_vchat_lbl) lv_label_set_text(g_home_vchat_lbl, vchat_on ? "停止并发送" : "语音对话");
                if (g_home_vchat_btn) lv_obj_set_style_bg_color(g_home_vchat_btn, lv_color_hex(vchat_on ? 0xE11D48 : 0xEC3B83), 0);
            }

            /* Live real-time Agent Activity Banner (e.g. "正在打开淘宝中..." / "正在加入购物车中...") */
            static char s_prev_stage[140] = {0};
            char stage_line[140] = {0};
            if (aist.live_stage[0] != '\0') {
                snprintf(stage_line, sizeof(stage_line), "智能体工作中 · %.110s", aist.live_stage);
            } else if (aist.state == AI_STATE_RECORDING_VOICE) {
                snprintf(stage_line, sizeof(stage_line), "智能体工作中 · 正在聆听语音中...");
            } else if (aist.state == AI_STATE_TRANSCRIBING) {
                snprintf(stage_line, sizeof(stage_line), "智能体工作中 · 正在极速识别语音中...");
            } else if (aist.state == AI_STATE_CAPTURING_PHOTO) {
                snprintf(stage_line, sizeof(stage_line), "智能体工作中 · 正在摄像头拍照识图中...");
            } else if (aist.busy) {
                snprintf(stage_line, sizeof(stage_line), "智能体工作中 · %.96s",
                         aist.status_note[0] ? aist.status_note : "正在思考并执行任务中...");
            }
            if (strcmp(stage_line, s_prev_stage) != 0) {
                strcpy(s_prev_stage, stage_line);
                bool show_stage = (stage_line[0] != '\0');
                if (g_home_stage_pill && g_home_stage_lbl) {
                    if (show_stage) {
                        lv_label_set_text(g_home_stage_lbl, stage_line);
                        lv_obj_remove_flag(g_home_stage_pill, LV_OBJ_FLAG_HIDDEN);
                    } else {
                        lv_obj_add_flag(g_home_stage_pill, LV_OBJ_FLAG_HIDDEN);
                    }
                }
                if (g_ai_stage_pill && g_ai_stage_lbl) {
                    if (show_stage) {
                        lv_label_set_text(g_ai_stage_lbl, stage_line);
                        lv_obj_remove_flag(g_ai_stage_pill, LV_OBJ_FLAG_HIDDEN);
                    } else {
                        lv_obj_add_flag(g_ai_stage_pill, LV_OBJ_FLAG_HIDDEN);
                    }
                }
            }

            int hf_on = aist.handsfree_enabled ? 1 : 0;
            if (hf_on != s_prev_hf) {
                s_prev_hf = hf_on;
                if (g_ai_hf_btn && g_ai_hf_lbl) {
                    lv_label_set_text(g_ai_hf_lbl, hf_on ? "声控唤醒: 开" : "声控唤醒: 关");
                    /* AIMA Rose-Pink active pill (no harsh dark black!) */
                    lv_obj_set_style_bg_color(g_ai_hf_btn, lv_color_hex(hf_on ? 0xEC3B83 : 0xF1F3F8), 0);
                    lv_obj_set_style_border_color(g_ai_hf_btn, lv_color_hex(hf_on ? 0xEC3B83 : 0xDCE2EF), 0);
                    lv_obj_set_style_text_color(g_ai_hf_lbl, lv_color_hex(hf_on ? 0xFFFFFF : 0x5D6578), 0);
                }
                if (!g_hf_dragging) {
                    hf_apply_visual(hf_on, hf_on ? 100 : 0, false);
                }
            }

            static int s_prev_tgt = -1;
            int tgt = (int)ai_brain_get_control_target();
            if (tgt != s_prev_tgt) {
                s_prev_tgt = tgt;
                const char *ttxt = (tgt == AI_TARGET_PC) ? "控制: 电脑"
                                 : (tgt == AI_TARGET_PHONE ? "控制: 平板" : "控制: 任意");
                uint32_t hbg = (tgt == AI_TARGET_PC) ? 0xEEF8FF : (tgt == AI_TARGET_PHONE ? 0xEDFBF2 : 0xF5F0FF);
                uint32_t hbd = (tgt == AI_TARGET_PC) ? 0x93C5FD : (tgt == AI_TARGET_PHONE ? 0x86EFAC : 0xDDD6FE);
                uint32_t hfg = (tgt == AI_TARGET_PC) ? 0x0369A1 : (tgt == AI_TARGET_PHONE ? 0x14804A : 0x6D28D9);
                if (g_ai_target_btn && g_ai_target_lbl) {
                    lv_label_set_text(g_ai_target_lbl, ttxt);
                    lv_obj_set_style_bg_color(g_ai_target_btn, lv_color_hex(hbg), 0);
                    lv_obj_set_style_border_color(g_ai_target_btn, lv_color_hex(hbd), 0);
                    lv_obj_set_style_text_color(g_ai_target_lbl, lv_color_hex(hfg), 0);
                }
                if (g_home_target_btn && g_home_target_lbl) {
                    lv_label_set_text(g_home_target_lbl, ttxt);
                    lv_obj_set_style_bg_color(g_home_target_btn, lv_color_hex(hbg), 0);
                    lv_obj_set_style_border_color(g_home_target_btn, lv_color_hex(hbd), 0);
                    lv_obj_set_style_text_color(g_home_target_lbl, lv_color_hex(hfg), 0);
                }
            }
        }
    }

    /* Sync 小P (史迪仔) / Meta Muse (官方玩偶) across Home Hero Mascot, Brand Avatar & Engine Buttons */
    {
        static int s_prev_eng = -1;
        int eng = (int)ai_brain_get_engine_mode();
        if (eng != s_prev_eng) {
            s_prev_eng = eng;
            bool is_muse = (eng == AI_ENGINE_MUSE);
            const char *txt = is_muse ? "引擎: Muse" : "引擎: 小P";
            if (g_ai_engine_btn && g_ai_engine_lbl) {
                lv_label_set_text(g_ai_engine_lbl, txt);
                lv_obj_set_style_bg_color(g_ai_engine_btn, lv_color_hex(is_muse ? 0xFFF0F6 : 0xEEF6FF), 0);
                lv_obj_set_style_border_color(g_ai_engine_btn, lv_color_hex(is_muse ? 0xEC3B83 : 0x93C5FD), 0);
                lv_obj_set_style_text_color(g_ai_engine_lbl, lv_color_hex(is_muse ? 0xBE185D : 0x1D4ED8), 0);
            }
            if (g_home_engine_btn && g_home_engine_lbl) {
                lv_label_set_text(g_home_engine_lbl, is_muse ? "引擎: Muse" : "引擎: 小P");
                lv_obj_set_style_bg_color(g_home_engine_btn, lv_color_hex(is_muse ? 0xFFF0F6 : 0xEEF6FF), 0);
                lv_obj_set_style_border_color(g_home_engine_btn, lv_color_hex(is_muse ? 0xEC3B83 : 0x93C5FD), 0);
                lv_obj_set_style_text_color(g_home_engine_lbl, lv_color_hex(is_muse ? 0xBE185D : 0x1D4ED8), 0);
            }
            if (g_hero_mascot_img) {
                lv_image_set_src(g_hero_mascot_img, is_muse ? &g_img_mascot_muse_200 : &g_img_mascot_stitch_200);
            }
            if (g_brand_mascot_img) {
                lv_image_set_src(g_brand_mascot_img, is_muse ? &g_img_mascot_muse_44 : &g_img_mascot_stitch_44);
            }
            if (g_hero_mascot_pill && g_hero_mascot_lbl) {
                lv_label_set_text(g_hero_mascot_lbl, is_muse ? "Meta Muse 官方玩偶在线" : "小P · 史迪仔模式在线");
                lv_obj_set_style_bg_color(g_hero_mascot_pill, lv_color_hex(is_muse ? 0xFFF0F6 : 0xEEF6FF), 0);
                lv_obj_set_style_border_color(g_hero_mascot_pill, lv_color_hex(is_muse ? 0xF9A8D4 : 0x93C5FD), 0);
                lv_obj_set_style_text_color(g_hero_mascot_lbl, lv_color_hex(is_muse ? 0xBE185D : 0x1D4ED8), 0);
            }
            if (g_hero_eng_meta) {
                lv_label_set_text(g_hero_eng_meta, is_muse ? "当前引擎 · Meta Muse" : "当前引擎 · 小P 7B");
            }
        }
    }

    /* 4. Exact 1-second clock & diff-only status updates (zero wasted PSRAM bandwidth) */
    static uint32_t s_last_ui_ms = 0;
    static uint32_t s_last_sec = UINT32_MAX;
    static bool s_prev_synced = false;
    static char s_prev_clk[80] = {0};
    static char s_prev_ps[120] = {0};
    static char s_prev_pill[96] = {0};
    static uint32_t s_prev_pill_rgb = 0;
    static char s_prev_web[112] = {0};
    static char s_prev_wbuf[280] = {0};
    static char s_prev_ebuf[280] = {0};
    static char s_prev_sbuf[220] = {0};
    static bool s_prev_scanning = false;

    uint32_t sec = now_ms / 1000U;
    if (sec != s_last_sec || (now_ms - s_last_ui_ms) >= 350U) {
        s_last_sec = sec;
        s_last_ui_ms = now_ms;

        net_status_t st;
        net_manager_get_status(&st);

        usb_hid_state_t hid_st;
        usb_hid_get_mouse_state(&hid_st);

        char clk[80];
        if (st.time_synced) {
            time_t now = 0;
            struct tm ti = {0};
            time(&now);
            localtime_r(&now, &ti);
            strftime(clk, sizeof(clk), "%Y-%m-%d   %H:%M:%S", &ti);
        } else {
            snprintf(clk, sizeof(clk), "已运行 %02lu:%02lu:%02lu (等待校时)",
                     (unsigned long)(sec / 3600),
                     (unsigned long)((sec % 3600) / 60),
                     (unsigned long)(sec % 60));
        }
        if (strcmp(clk, s_prev_clk) != 0) {
            strcpy(s_prev_clk, clk);
            lv_label_set_text(g_clock_label, clk);
        }
        if (st.time_synced != s_prev_synced) {
            s_prev_synced = st.time_synced;
            lv_obj_set_style_text_color(g_clock_label,
                                        st.time_synced ? lv_color_hex(0x1B1F2E) : lv_color_hex(0x666E80),
                                        0);
        }

        float free_psram_mb = (float)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / (1024.0f * 1024.0f);
        if (g_hero_mem_lbl) {
            static int s_prev_mem10 = -1;
            int mem10 = (int)(free_psram_mb * 10.0f);
            if (mem10 != s_prev_mem10) {
                s_prev_mem10 = mem10;
                char mbuf[16];
                snprintf(mbuf, sizeof(mbuf), "%.1f", free_psram_mb);
                lv_label_set_text(g_hero_mem_lbl, mbuf);
                if (g_hero_health_bar) {
                    int pct = (int)((free_psram_mb / 32.0f) * 230.0f);
                    if (pct < 40) pct = 40;
                    if (pct > 230) pct = 230;
                    lv_obj_set_width(g_hero_health_bar, pct);
                }
            }
        }
        usb_msc_status_t msc_st;
        usb_msc_storage_get_status(&msc_st);
        sd_storage_status_t sd_st;
        sd_storage_get_status(&sd_st);

        char usb_txt[64];
        const char *store_tag = sd_st.mounted ? "TF卡" : (msc_st.mounted ? "USB盘" : (msc_st.connected ? "HDD" : NULL));
        if (hid_st.mouse_connected && store_tag) {
            snprintf(usb_txt, sizeof(usb_txt), "鼠标+%s", store_tag);
        } else if (hid_st.mouse_connected && hid_st.kbd_connected) {
            snprintf(usb_txt, sizeof(usb_txt), "鼠键已连接");
        } else if (hid_st.mouse_connected) {
            snprintf(usb_txt, sizeof(usb_txt), "鼠标已连接");
        } else if (store_tag) {
            snprintf(usb_txt, sizeof(usb_txt), "%s已挂载", store_tag);
        } else if (hid_st.kbd_connected) {
            snprintf(usb_txt, sizeof(usb_txt), "键盘已连接");
        } else if (hid_st.usb_dev_count > 0) {
            snprintf(usb_txt, sizeof(usb_txt), "%d个设备", hid_st.usb_dev_count);
        } else {
            snprintf(usb_txt, sizeof(usb_txt), "未插设备");
        }

        char ps_buf[140];
        if (g_tsens) {
            float tc = 0.0f;
            if (temperature_sensor_get_celsius(g_tsens, &tc) == ESP_OK) {
                g_chip_temp_c = tc;
            }
        }
#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
        if (g_main_disp) {
            uint32_t fps_val = 0;
            if (esp_lv_adapter_get_fps(g_main_disp, &fps_val) == ESP_OK) {
                g_ui_fps = fps_val;
            }
        }
#endif
        if (g_chip_temp_c > 5.0f && g_ui_fps > 0) {
            snprintf(ps_buf, sizeof(ps_buf), "PSRAM %.1fMB | %.0f°C | %lufps | USB: %s",
                     free_psram_mb, (double)g_chip_temp_c, (unsigned long)g_ui_fps, usb_txt);
        } else if (g_chip_temp_c > 5.0f) {
            snprintf(ps_buf, sizeof(ps_buf), "PSRAM %.1fMB | %.0f°C | USB: %s",
                     free_psram_mb, (double)g_chip_temp_c, usb_txt);
        } else {
            snprintf(ps_buf, sizeof(ps_buf), "PSRAM %.1fMB | USB: %s",
                     free_psram_mb, usb_txt);
        }
        if (strcmp(ps_buf, s_prev_ps) != 0) {
            strcpy(s_prev_ps, ps_buf);
            lv_label_set_text(g_psram_label, ps_buf);
            lv_obj_set_style_text_color(g_psram_label,
                                        (hid_st.mouse_connected || hid_st.kbd_connected || msc_st.connected || sd_st.mounted)
                                            ? lv_color_hex(0x14804A)
                                            : lv_color_hex(0x5D6578),
                                        0);
        }

        char pill_txt[96];
        uint32_t pill_rgb = 0xD97706;
        uint32_t pill_bg = 0xFFF7ED;
        char active_ip[16] = {0};

        if (st.eth_state == NET_ETH_GOT_IP) {
            snprintf(pill_txt, sizeof(pill_txt), "有线 %uM | %s", st.eth_speed_mbps, st.eth_ip);
            pill_rgb = 0x14804A; pill_bg = 0xEDFBF2;
            snprintf(active_ip, sizeof(active_ip), "%s", st.eth_ip);
        } else if (st.wifi_state == NET_WIFI_CONNECTED) {
            snprintf(pill_txt, sizeof(pill_txt), "Wi-Fi 6 | %s", st.wifi_ip);
            pill_rgb = 0x14804A; pill_bg = 0xEDFBF2;
            snprintf(active_ip, sizeof(active_ip), "%s", st.wifi_ip);
        } else if (st.wifi_state == NET_WIFI_CONNECTING) {
            snprintf(pill_txt, sizeof(pill_txt), "Wi-Fi 连接中...");
            pill_rgb = 0xB45309; pill_bg = 0xFFF7ED;
        } else if (st.wifi_state == NET_WIFI_SCANNING || st.scan_in_progress) {
            snprintf(pill_txt, sizeof(pill_txt), "Wi-Fi 扫描中...");
            pill_rgb = 0xB45309; pill_bg = 0xFFF7ED;
        } else if (st.wifi_state == NET_WIFI_INITING) {
            snprintf(pill_txt, sizeof(pill_txt), "正在启动 Wi-Fi 6...");
            pill_rgb = 0x5D6578; pill_bg = 0xF3F5FA;
        } else {
            snprintf(pill_txt, sizeof(pill_txt), "未联网 - 点击配网");
            pill_rgb = 0xD97706; pill_bg = 0xFFF7ED;
        }

        if (strcmp(pill_txt, s_prev_pill) != 0) {
            strcpy(s_prev_pill, pill_txt);
            lv_label_set_text(g_net_pill_label, pill_txt);
        }
        if (pill_rgb != s_prev_pill_rgb) {
            s_prev_pill_rgb = pill_rgb;
            lv_color_t pill_col = lv_color_hex(pill_rgb);
            lv_obj_set_style_bg_color(g_net_pill, lv_color_hex(pill_bg), 0);
            lv_obj_set_style_text_color(g_net_pill_label, pill_col, 0);
            lv_obj_set_style_border_color(g_net_pill, pill_col, 0);
        }

        char web_hint[112];
        if (active_ip[0] != '\0') {
            snprintf(web_hint, sizeof(web_hint), "设备主页: http://%s", active_ip);
        } else {
            snprintf(web_hint, sizeof(web_hint), "点击【网络】连接 Wi-Fi 6 或直插网线");
        }
        if (strcmp(web_hint, s_prev_web) != 0) {
            strcpy(s_prev_web, web_hint);
            lv_label_set_text(g_web_url_label, web_hint);
            lv_obj_set_style_text_color(g_web_url_label,
                                        active_ip[0] ? lv_color_hex(0xE83A82) : lv_color_hex(0x666E80),
                                        0);
        }

        if (g_net_modal && !lv_obj_has_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN)) {
            char wbuf[280];
            snprintf(wbuf, sizeof(wbuf),
                     "状态: %.70s\n名称: %.32s\nIP: %s | C6: %s\nMAC: %s",
                     st.wifi_note,
                     st.wifi_ssid[0] ? st.wifi_ssid : "--",
                     st.wifi_ip[0] ? st.wifi_ip : "--",
                     st.c6_fw_ver[0] ? st.c6_fw_ver : "--",
                     st.wifi_mac[0] ? st.wifi_mac : "--");
            if (strcmp(wbuf, s_prev_wbuf) != 0) {
                strcpy(s_prev_wbuf, wbuf);
                lv_label_set_text(g_wifi_info_label, wbuf);
            }

            char ebuf[280];
            snprintf(ebuf, sizeof(ebuf),
                     "状态: %.70s\nIP: %s\nMAC: %s\n模式: 插上网线自动 DHCP 联网",
                     st.eth_note,
                     st.eth_ip[0] ? st.eth_ip : "--",
                     st.eth_mac[0] ? st.eth_mac : "--");
            if (strcmp(ebuf, s_prev_ebuf) != 0) {
                strcpy(s_prev_ebuf, ebuf);
                lv_label_set_text(g_eth_info_label, ebuf);
            }

            char sbuf[220];
            snprintf(sbuf, sizeof(sbuf),
                     "时间: %s\n网页: %s%s",
                     st.time_synced ? "已同步北京时间 (NTP)" : "等待联网自动校时",
                     active_ip[0] ? "http://" : "未联网（请先连接网络）",
                     active_ip[0] ? active_ip : "");
            if (strcmp(sbuf, s_prev_sbuf) != 0) {
                strcpy(s_prev_sbuf, sbuf);
                lv_label_set_text(g_svc_info_label, sbuf);
            }

            if (st.scan_in_progress != s_prev_scanning) {
                s_prev_scanning = st.scan_in_progress;
                lv_label_set_text(g_scan_btn_label, st.scan_in_progress ? "扫描中..." : "扫描Wi-Fi");
            }

            if (st.scan_seq != g_last_scan_seq) {
                g_last_scan_seq = st.scan_seq;
                rebuild_ap_list(&st);
            }
        }

        /* Wi-Fi Easy Connect (DPP QR Code Modal) live sync */
        if (g_req_open_dpp) {
            g_req_open_dpp = false;
            ui_anim_modal_open(g_dpp_modal);
        }
        if (g_dpp_modal && (st.dpp_seq != g_dpp_last_seq)) {
            g_dpp_last_seq = st.dpp_seq;
            if (st.dpp_active) {
                ui_anim_modal_open(g_dpp_modal);
            }
            if (g_dpp_note_lbl && st.dpp_note[0]) {
                lv_label_set_text(g_dpp_note_lbl, st.dpp_note);
            }
#if CONFIG_LV_USE_QRCODE
            if (g_dpp_qr && st.dpp_uri[0]) {
                lv_qrcode_update(g_dpp_qr, st.dpp_uri, (uint32_t)strlen(st.dpp_uri));
                lv_obj_remove_flag(g_dpp_qr, LV_OBJ_FLAG_HIDDEN);
            }
#endif
        }

        /* Sync Pull-Down Control Center, 3 Tablet OS Apps & Proactive OS Views (AIDA64 + Scenes + Alerts) */
        ui_tablet_os_tick(g_chip_temp_c, g_ui_fps);
        ui_proactive_tick(g_chip_temp_c, g_ui_fps);

        /* Refresh RF Radar Lab modal (Tab 1: Wi-Fi 6 13-CH Spectrum + BLE 5.0; Tab 2: NoModem 4G LTE) */
        if (g_rf_modal && !lv_obj_has_flag(g_rf_modal, LV_OBJ_FLAG_HIDDEN)) {
            if (g_rf_wifi_scan_lbl) {
                lv_label_set_text(g_rf_wifi_scan_lbl, st.scan_in_progress ? "Wi-Fi扫描中..." : "扫描 Wi-Fi 6");
            }
            if (st.scan_seq != g_rf_last_wifi_seq) {
                g_rf_last_wifi_seq = st.scan_seq;
                int ch_cnt[13] = {0};
                int ch_max[13];
                for (int c = 0; c < 13; c++) ch_max[c] = -100;
                for (uint16_t i = 0; i < st.scan_count && i < NET_MAX_SCAN_APS; i++) {
                    int ch = (int)st.scan_aps[i].channel;
                    if (ch >= 1 && ch <= 13) {
                        ch_cnt[ch - 1]++;
                        if (st.scan_aps[i].rssi > ch_max[ch - 1]) {
                            ch_max[ch - 1] = st.scan_aps[i].rssi;
                        }
                    }
                }
                for (int c = 0; c < 13; c++) {
                    int bar_h = 8;
                    uint32_t col = 0xE2E8F0;
                    if (ch_cnt[c] > 0) {
                        int strength = ch_max[c] + 100; /* 0..70 */
                        if (strength < 8) strength = 8;
                        if (strength > 70) strength = 70;
                        bar_h = 16 + (strength * 98) / 70;
                        col = (ch_cnt[c] >= 4) ? 0xEC3B83 : (ch_cnt[c] >= 2 ? 0xF59E0B : 0x0EA5E9);
                    }
                    if (g_rf_ch_bars[c]) {
                        lv_obj_set_height(g_rf_ch_bars[c], bar_h);
                        lv_obj_set_style_bg_color(g_rf_ch_bars[c], lv_color_hex(col), 0);
                    }
                    if (g_rf_ch_cnt_lbl[c]) {
                        char ctxt[16];
                        if (ch_cnt[c] > 0) {
                            snprintf(ctxt, sizeof(ctxt), "%d台", ch_cnt[c]);
                        } else {
                            strcpy(ctxt, "-");
                        }
                        lv_label_set_text(g_rf_ch_cnt_lbl[c], ctxt);
                    }
                }
                if (g_rf_wifi_list_lbl) {
                    static EXT_RAM_BSS_ATTR char wlist[1024];
                    size_t pos = 0;
                    if (st.scan_count == 0) {
                        snprintf(wlist, sizeof(wlist), "暂无扫描数据，点击上方【扫描 Wi-Fi 6】开始实时频谱采样...");
                    } else {
                        int show = (st.scan_count > 12) ? 12 : st.scan_count;
                        for (int i = 0; i < show && pos + 80 < sizeof(wlist); i++) {
                            const net_ap_info_t *ap = &st.scan_aps[i];
                            pos += (size_t)snprintf(wlist + pos, sizeof(wlist) - pos,
                                                    "CH%-2u | %3ddBm | %s%s\n",
                                                    (unsigned)ap->channel,
                                                    (int)ap->rssi,
                                                    ap->ssid[0] ? ap->ssid : "<隐藏网络>",
                                                    ap->authmode == 0 ? " [开放]" : "");
                        }
                    }
                    lv_label_set_text(g_rf_wifi_list_lbl, wlist);
                }
            }

            /* Update BLE 5.0 nearby radar list */
            static EXT_RAM_BSS_ATTR muse_ble_scan_dev_t ble_devs[MUSE_BLE_SCAN_MAX];
            int ble_cnt = 0;
            bool ble_scanning = false;
            muse_ble_scan_get_results(ble_devs, MUSE_BLE_SCAN_MAX, &ble_cnt, &ble_scanning);
            if (g_rf_ble_scan_lbl) {
                lv_label_set_text(g_rf_ble_scan_lbl, ble_scanning ? "BLE扫描中..." : "扫描 BLE 蓝牙");
            }
            if (g_rf_ble_list_lbl) {
                static EXT_RAM_BSS_ATTR char blist[1024];
                static EXT_RAM_BSS_ATTR char s_prev_blist[1024];
                if (ble_cnt == 0) {
                    snprintf(blist, sizeof(blist),
                             "%s",
                             ble_scanning
                                 ? "正在通过板载 ESP32-C6 BLE 5.0 雷达搜索附近蓝牙设备..."
                                 : "点击上方【扫描 BLE 蓝牙】搜索手机/耳机/手表/信标信号强度与距离估算");
                } else {
                    size_t pos = 0;
                    int show = (ble_cnt > 12) ? 12 : ble_cnt;
                    for (int i = 0; i < show && pos + 88 < sizeof(blist); i++) {
                        const char *dist = (ble_devs[i].rssi >= -55) ? "极近(<1m)"
                                         : (ble_devs[i].rssi >= -72) ? "较近(1-4m)"
                                         : (ble_devs[i].rssi >= -85) ? "中等(4-10m)" : "较远(>10m)";
                        pos += (size_t)snprintf(blist + pos, sizeof(blist) - pos,
                                                "%3ddBm | %-9s | %.16s (%s)\n",
                                                (int)ble_devs[i].rssi, dist,
                                                ble_devs[i].name, ble_devs[i].addr);
                    }
                }
                if (strcmp(blist, s_prev_blist) != 0) {
                    strcpy(s_prev_blist, blist);
                    lv_label_set_text(g_rf_ble_list_lbl, blist);
                }
            }

            /* Update NoModem 4G LTE Scanner Tab */
            static EXT_RAM_BSS_ATTR rf_lte_status_t lte;
            rf_radar_lte_get_status(&lte);
            if (lte.update_seq != g_rf_last_lte_seq) {
                g_rf_last_lte_seq = lte.update_seq;
                if (g_rf_lte_status_lbl) {
                    char sline[240];
                    if (lte.usb_connected && lte.wrong_port_warn) {
                        snprintf(sline, sizeof(sline), "[插错口!] %s", lte.status_note);
                    } else if (lte.usb_connected) {
                        snprintf(sline, sizeof(sline), "[S3已连 收%luB/发%luB] %s",
                                 (unsigned long)lte.rx_bytes, (unsigned long)lte.tx_bytes, lte.status_note);
                    } else {
                        snprintf(sline, sizeof(sline), "[%s] %s",
                                 lte.demo_mode ? "演示预览模式" : "等待接入 ESP32-S3", lte.status_note);
                    }
                    lv_label_set_text(g_rf_lte_status_lbl, sline);
                    lv_obj_set_style_text_color(g_rf_lte_status_lbl,
                                                lv_color_hex(lte.wrong_port_warn ? 0xE11D48
                                                                                 : (lte.usb_connected ? 0x14804A
                                                                                                      : (lte.demo_mode ? 0xB45309 : 0x6D28D9))),
                                                0);
                }
                if (g_rf_lte_cells_lbl) {
                    static EXT_RAM_BSS_ATTR char clist[1280];
                    if (lte.cell_count == 0) {
                        snprintf(clist, sizeof(clist),
                                 "什么是 NoModem 4G 雷达？无 SIM 卡/无 4G 模组，直接把 ESP32-S3 当软件无线电(SDR)被动解码周围真实 4G 基站！\n"
                                 "1) 立刻看效果: 先点【射频自检】或【实测底噪】，1~2 秒在下方黑窗看到实时 RF 功率(dBFS)和硬件自检结果。\n"
                                 "2) 扫真实 4G 基站: 点【B3 1800M】或【B1 2100M】(约 20~35 秒)，靠窗边信号最强；也可点【演示预览】看解析样式。");
                    } else {
                        size_t pos = 0;
                        pos += (size_t)snprintf(clist + pos, sizeof(clist) - pos,
                                                "频段   频率(MHz)  双工  PCI   带宽   信号/信噪比        运营商(PLMN)    TAC/小区ID\n");
                        for (int i = 0; i < lte.cell_count && pos + 110 < sizeof(clist); i++) {
                            const rf_lte_cell_t *c = &lte.cells[i];
                            pos += (size_t)snprintf(clist + pos, sizeof(clist) - pos,
                                                    "B%-2u    %7.1f   %-3s  %-3u  %2uMHz  %5.1fdB / %4.1fdB   %-8s(%s)  %lu/%lu\n",
                                                    (unsigned)c->band, c->freq_mhz, c->duplex,
                                                    (unsigned)c->pci, (unsigned)c->bw_mhz,
                                                    c->rssi_db, c->snr_db,
                                                    c->carrier, c->plmn,
                                                    (unsigned long)c->tac, (unsigned long)c->cell_id);
                        }
                    }
                    lv_label_set_text(g_rf_lte_cells_lbl, clist);
                }
                if (g_rf_lte_log_lbl) {
                    lv_label_set_text(g_rf_lte_log_lbl,
                                      lte.raw_log[0] ? lte.raw_log
                                                     : "lte> 等待 ESP32-S3 USB CDC-ACM 串口接入 (VID 0x303A / 115200 8N1)...");
                }
            }
        }
    }
}

/* ==================== UI Builders ==================== */

static lv_obj_t *create_ctrl_btn(lv_obj_t *parent, const char *text, uint32_t hex_color,
                                 lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 114, 62);
    lv_obj_set_style_radius(btn, 18, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xF7F8FC), 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(hex_color), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(hex_color), 0);
    lv_obj_center(lbl);
    return btn;
}

static lv_obj_t *create_audio_btn(lv_obj_t *parent, const char *text, uint32_t hex_color,
                                  uint32_t bg_hex, lv_event_cb_t cb, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 176, 78);
    lv_obj_set_style_radius(btn, 18, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(hex_color), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(hex_color), 0);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

static lv_obj_t *create_status_block(lv_obj_t *parent, const char *title, uint32_t accent_hex,
                                     int32_t h, lv_obj_t **out_body_label)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_size(box, lv_pct(100), h);
    lv_obj_set_style_bg_color(box, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(box, 20, 0);
    lv_obj_set_style_pad_all(box, 14, 0);
    lv_obj_set_style_shadow_width(box, 0, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(box);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, ui_font_20(), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(accent_hex), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *body = lv_label_create(box);
    lv_label_set_text(body, "正在加载...");
    lv_obj_set_style_text_font(body, ui_font_20(), 0);
    lv_obj_set_style_text_color(body, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_text_line_space(body, 4, 0);
    lv_obj_align(body, LV_ALIGN_TOP_LEFT, 0, 32);

    if (out_body_label) {
        *out_body_label = body;
    }
    return box;
}

static void osr_open_dpp_cb(void)
{
    g_req_open_dpp = true;
}

static void dpp_open_btn_cb(lv_event_t *e)
{
    (void)e;
    char ip[24] = {0};
    if (net_manager_get_active_ip(ip, sizeof(ip))) {
        char url[64];
        snprintf(url, sizeof(url), "http://%s/", ip);
#if CONFIG_LV_USE_QRCODE
        if (g_dpp_qr) {
            lv_qrcode_update(g_dpp_qr, url, (uint32_t)strlen(url));
            lv_obj_remove_flag(g_dpp_qr, LV_OBJ_FLAG_HIDDEN);
        }
#endif
        if (g_dpp_note_lbl) {
            char note[180];
            snprintf(note, sizeof(note), "手机扫码直达小P网页配网与全能中控台\nhttp://%s（连同一Wi-Fi即可手机换网/控屏）", ip);
            lv_label_set_text(g_dpp_note_lbl, note);
        }
    } else if (g_dpp_note_lbl) {
        lv_label_set_text(g_dpp_note_lbl, "正在生成扫码配网二维码...");
    }
    net_manager_dpp_start();
    ui_anim_modal_open(g_dpp_modal);
}

static void dpp_close_btn_cb(lv_event_t *e)
{
    (void)e;
    net_manager_dpp_stop();
    ui_anim_modal_close(g_dpp_modal);
}

static void dpp_goto_wifi_cb(lv_event_t *e)
{
    (void)e;
    net_manager_dpp_stop();
    ui_anim_modal_close(g_dpp_modal);
    open_net_modal_cb(NULL);
    net_manager_request_scan();
}

static void build_dpp_modal(lv_obj_t *scr)
{
    g_dpp_modal = lv_obj_create(scr);
    lv_obj_set_size(g_dpp_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(g_dpp_modal);
    lv_obj_set_style_bg_color(g_dpp_modal, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(g_dpp_modal, LV_OPA_50, 0);
    lv_obj_set_style_border_width(g_dpp_modal, 0, 0);
    lv_obj_set_style_radius(g_dpp_modal, 0, 0);
    lv_obj_set_style_pad_all(g_dpp_modal, 0, 0);
    lv_obj_remove_flag(g_dpp_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_dpp_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *card = lv_obj_create(g_dpp_modal);
    lv_obj_set_size(card, 580, 520);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(card, 28, 0);
    lv_obj_set_style_pad_all(card, 24, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ttl = lv_label_create(card);
    lv_label_set_text(ttl, "手机扫码配网 & 快捷智控");
    lv_obj_set_style_text_font(ttl, ui_font_24(), 0);
    lv_obj_set_style_text_color(ttl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(ttl, LV_ALIGN_TOP_MID, 0, 0);

    /* Crisp white quiet-zone frame around the QR code for instant phone scanning */
    lv_obj_t *qr_frame = lv_obj_create(card);
    lv_obj_set_size(qr_frame, 260, 260);
    lv_obj_align(qr_frame, LV_ALIGN_CENTER, 0, -24);
    lv_obj_set_style_radius(qr_frame, 22, 0);
    lv_obj_set_style_bg_color(qr_frame, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(qr_frame, 2, 0);
    lv_obj_set_style_border_color(qr_frame, lv_color_hex(0xE0F2FE), 0);
    lv_obj_set_style_pad_all(qr_frame, 12, 0);
    lv_obj_set_style_shadow_width(qr_frame, 0, 0);
    lv_obj_remove_flag(qr_frame, LV_OBJ_FLAG_SCROLLABLE);

#if CONFIG_LV_USE_QRCODE
    g_dpp_qr = lv_qrcode_create(qr_frame);
    lv_qrcode_set_size(g_dpp_qr, 230);
    lv_qrcode_set_dark_color(g_dpp_qr, lv_color_hex(0x1B1F2E));
    lv_qrcode_set_light_color(g_dpp_qr, lv_color_hex(0xFFFFFF));
    lv_obj_center(g_dpp_qr);
    lv_obj_add_flag(g_dpp_qr, LV_OBJ_FLAG_HIDDEN);
#endif

    g_dpp_note_lbl = lv_label_create(card);
    lv_obj_set_width(g_dpp_note_lbl, 520);
    lv_label_set_long_mode(g_dpp_note_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(g_dpp_note_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(g_dpp_note_lbl, "正在生成扫码配网二维码...");
    lv_obj_set_style_text_font(g_dpp_note_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_dpp_note_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_align(g_dpp_note_lbl, LV_ALIGN_BOTTOM_MID, 0, -64);

    lv_obj_t *wbtn = lv_button_create(card);
    lv_obj_set_size(wbtn, 186, 46);
    lv_obj_align(wbtn, LV_ALIGN_BOTTOM_MID, -104, 0);
    lv_obj_set_style_radius(wbtn, 23, 0);
    lv_obj_set_style_bg_color(wbtn, lv_color_hex(0xE0F2FE), 0);
    lv_obj_set_style_border_width(wbtn, 1, 0);
    lv_obj_set_style_border_color(wbtn, lv_color_hex(0x7DD3FC), 0);
    lv_obj_set_style_shadow_width(wbtn, 0, 0);
    lv_obj_add_event_cb(wbtn, dpp_goto_wifi_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *wl = lv_label_create(wbtn);
    lv_label_set_text(wl, "扫描周围 Wi-Fi");
    lv_obj_set_style_text_font(wl, ui_font_20(), 0);
    lv_obj_set_style_text_color(wl, lv_color_hex(0x0284C7), 0);
    lv_obj_center(wl);

    lv_obj_t *cbtn = lv_button_create(card);
    lv_obj_set_size(cbtn, 186, 46);
    lv_obj_align(cbtn, LV_ALIGN_BOTTOM_MID, 104, 0);
    lv_obj_set_style_radius(cbtn, 23, 0);
    lv_obj_set_style_bg_color(cbtn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(cbtn, 1, 0);
    lv_obj_set_style_border_color(cbtn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(cbtn, 0, 0);
    lv_obj_add_event_cb(cbtn, dpp_close_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(cbtn);
    lv_label_set_text(cl, "关闭窗口");
    lv_obj_set_style_text_font(cl, ui_font_20(), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(cl);
}

static void build_net_modal(lv_obj_t *scr)
{
    g_net_modal = lv_obj_create(scr);
    lv_obj_set_size(g_net_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(g_net_modal);
    lv_obj_set_style_bg_color(g_net_modal, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(g_net_modal, LV_OPA_40, 0);
    lv_obj_set_style_border_width(g_net_modal, 0, 0);
    lv_obj_set_style_radius(g_net_modal, 0, 0);
    lv_obj_set_style_pad_all(g_net_modal, 0, 0);
    lv_obj_remove_flag(g_net_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_net_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(g_net_modal);
    lv_obj_set_size(panel, 1220, 748);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0xF6F7FB), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(panel, 26, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_set_style_shadow_width(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hdr_title = lv_label_create(panel);
    lv_label_set_text(hdr_title, "双链路网络中心（Wi-Fi 6 + RJ45 有线网口）");
    lv_obj_set_style_text_font(hdr_title, ui_font_28(), 0);
    lv_obj_set_style_text_color(hdr_title, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(hdr_title, LV_ALIGN_TOP_LEFT, 4, 4);

    lv_obj_t *close_btn = lv_button_create(panel);
    lv_obj_set_size(close_btn, 110, 44);
    lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(close_btn, 22, 0);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(close_btn, 1, 0);
    lv_obj_set_style_border_color(close_btn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    lv_obj_add_event_cb(close_btn, close_net_modal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close_btn);
    lv_label_set_text(cl, "关闭");
    lv_obj_set_style_text_font(cl, ui_font_20(), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(cl);

    lv_obj_t *scan_btn = lv_button_create(panel);
    lv_obj_set_size(scan_btn, 160, 44);
    lv_obj_align(scan_btn, LV_ALIGN_TOP_RIGHT, -124, 0);
    lv_obj_set_style_radius(scan_btn, 22, 0);
    lv_obj_set_style_bg_color(scan_btn, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(scan_btn, 0, 0);
    lv_obj_set_style_shadow_width(scan_btn, 0, 0);
    lv_obj_add_event_cb(scan_btn, scan_btn_cb, LV_EVENT_CLICKED, NULL);
    g_scan_btn_label = lv_label_create(scan_btn);
    lv_label_set_text(g_scan_btn_label, "扫描Wi-Fi");
    lv_obj_set_style_text_font(g_scan_btn_label, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_scan_btn_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(g_scan_btn_label);

    /* Wi-Fi Easy Connect (DPP) QR Code Onboarding Button */
    lv_obj_t *dpp_btn = lv_button_create(panel);
    lv_obj_set_size(dpp_btn, 150, 44);
    lv_obj_align(dpp_btn, LV_ALIGN_TOP_RIGHT, -296, 0);
    lv_obj_set_style_radius(dpp_btn, 22, 0);
    lv_obj_set_style_bg_color(dpp_btn, lv_color_hex(0xEEF8FF), 0);
    lv_obj_set_style_border_width(dpp_btn, 1, 0);
    lv_obj_set_style_border_color(dpp_btn, lv_color_hex(0x7DD3FC), 0);
    lv_obj_set_style_shadow_width(dpp_btn, 0, 0);
    lv_obj_add_event_cb(dpp_btn, dpp_open_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dpp_lbl = lv_label_create(dpp_btn);
    lv_label_set_text(dpp_lbl, "扫码配网");
    lv_obj_set_style_text_font(dpp_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(dpp_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_center(dpp_lbl);

    lv_obj_t *left_col = lv_obj_create(panel);
    lv_obj_set_size(left_col, 468, 640);
    lv_obj_align(left_col, LV_ALIGN_TOP_LEFT, 0, 58);
    lv_obj_set_style_bg_opa(left_col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(left_col, 0, 0);
    lv_obj_set_style_pad_all(left_col, 0, 0);
    lv_obj_set_style_pad_row(left_col, 14, 0);
    lv_obj_set_flex_flow(left_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(left_col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *wifi_box = create_status_block(left_col, "Wi-Fi 6 无线网络（ESP32-C6）", 0x0369A1, 240, &g_wifi_info_label);
    lv_obj_t *disc_btn = lv_button_create(wifi_box);
    lv_obj_set_size(disc_btn, 150, 40);
    lv_obj_align(disc_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(disc_btn, 20, 0);
    lv_obj_set_style_bg_color(disc_btn, lv_color_hex(0xFFF7ED), 0);
    lv_obj_set_style_border_width(disc_btn, 1, 0);
    lv_obj_set_style_border_color(disc_btn, lv_color_hex(0xF59E0B), 0);
    lv_obj_set_style_shadow_width(disc_btn, 0, 0);
    lv_obj_add_event_cb(disc_btn, disconnect_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dl = lv_label_create(disc_btn);
    lv_label_set_text(dl, "断开并忘记");
    lv_obj_set_style_text_font(dl, ui_font_20(), 0);
    lv_obj_set_style_text_color(dl, lv_color_hex(0xB45309), 0);
    lv_obj_center(dl);

    create_status_block(left_col, "有线以太网（RJ45 网口）", 0x14804A, 198, &g_eth_info_label);
    create_status_block(left_col, "网络服务（校时 + 网页控制台）", 0x6D28D9, 138, &g_svc_info_label);

    lv_obj_t *right_col = lv_obj_create(panel);
    lv_obj_set_size(right_col, 694, 640);
    lv_obj_align(right_col, LV_ALIGN_TOP_RIGHT, 0, 58);
    lv_obj_set_style_bg_opa(right_col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(right_col, 0, 0);
    lv_obj_set_style_pad_all(right_col, 0, 0);
    lv_obj_remove_flag(right_col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *form = lv_obj_create(right_col);
    lv_obj_set_size(form, 694, 146);
    lv_obj_align(form, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(form, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(form, 1, 0);
    lv_obj_set_style_border_color(form, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(form, 20, 0);
    lv_obj_set_style_pad_all(form, 12, 0);
    lv_obj_set_style_shadow_width(form, 0, 0);
    lv_obj_remove_flag(form, LV_OBJ_FLAG_SCROLLABLE);

    g_ssid_ta = lv_textarea_create(form);
    lv_obj_set_size(g_ssid_ta, 464, 52);
    lv_obj_align(g_ssid_ta, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_textarea_set_one_line(g_ssid_ta, true);
    lv_textarea_set_max_length(g_ssid_ta, 32);
    lv_textarea_set_placeholder_text(g_ssid_ta, "点击下方 2.4GHz 热点或输入 Wi-Fi 名称...");
    lv_obj_set_style_text_font(g_ssid_ta, ui_font_20(), 0);
    lv_obj_set_style_bg_color(g_ssid_ta, lv_color_hex(0xF7F8FC), 0);
    lv_obj_set_style_text_color(g_ssid_ta, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_border_color(g_ssid_ta, lv_color_hex(0xDCE2EF), 0);
    lv_obj_set_style_radius(g_ssid_ta, 14, 0);
    lv_obj_add_event_cb(g_ssid_ta, ta_focus_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *conn_btn = lv_button_create(form);
    lv_obj_set_size(conn_btn, 190, 52);
    lv_obj_align(conn_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(conn_btn, 26, 0);
    lv_obj_set_style_bg_color(conn_btn, lv_color_hex(0x16A34A), 0);
    lv_obj_set_style_border_width(conn_btn, 0, 0);
    lv_obj_set_style_shadow_width(conn_btn, 0, 0);
    lv_obj_add_event_cb(conn_btn, connect_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *con_lbl = lv_label_create(conn_btn);
    lv_label_set_text(con_lbl, "连接 Wi-Fi");
    lv_obj_set_style_text_font(con_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(con_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(con_lbl);

    g_pass_ta = lv_textarea_create(form);
    lv_obj_set_size(g_pass_ta, 464, 52);
    lv_obj_align(g_pass_ta, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_textarea_set_one_line(g_pass_ta, true);
    lv_textarea_set_max_length(g_pass_ta, 64);
    lv_textarea_set_password_mode(g_pass_ta, false);
    lv_textarea_set_placeholder_text(g_pass_ta, "输入 Wi-Fi 密码（开放网络可留空）");
    lv_obj_set_style_text_font(g_pass_ta, ui_font_20(), 0);
    lv_obj_set_style_bg_color(g_pass_ta, lv_color_hex(0xF7F8FC), 0);
    lv_obj_set_style_text_color(g_pass_ta, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_border_color(g_pass_ta, lv_color_hex(0xDCE2EF), 0);
    lv_obj_set_style_radius(g_pass_ta, 14, 0);
    lv_obj_add_event_cb(g_pass_ta, ta_focus_cb, LV_EVENT_CLICKED, NULL);
    g_active_ta = g_pass_ta;

    lv_obj_t *toggle_btn = lv_button_create(form);
    lv_obj_set_size(toggle_btn, 190, 52);
    lv_obj_align(toggle_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_radius(toggle_btn, 26, 0);
    lv_obj_set_style_bg_color(toggle_btn, lv_color_hex(0xEEF8FF), 0);
    lv_obj_set_style_border_width(toggle_btn, 1, 0);
    lv_obj_set_style_border_color(toggle_btn, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_shadow_width(toggle_btn, 0, 0);
    lv_obj_add_event_cb(toggle_btn, pass_toggle_cb, LV_EVENT_CLICKED, NULL);
    g_pass_toggle_lbl = lv_label_create(toggle_btn);
    lv_label_set_text(g_pass_toggle_lbl, "隐藏密码");
    lv_obj_set_style_text_font(g_pass_toggle_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_pass_toggle_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_center(g_pass_toggle_lbl);

    g_ap_list = lv_obj_create(right_col);
    lv_obj_set_size(g_ap_list, 694, 445);
    lv_obj_align(g_ap_list, LV_ALIGN_TOP_MID, 0, 160);
    lv_obj_set_style_bg_color(g_ap_list, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(g_ap_list, 1, 0);
    lv_obj_set_style_border_color(g_ap_list, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(g_ap_list, 20, 0);
    lv_obj_set_style_pad_all(g_ap_list, 10, 0);
    lv_obj_set_style_pad_row(g_ap_list, 8, 0);
    lv_obj_set_flex_flow(g_ap_list, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *hint = lv_label_create(g_ap_list);
    lv_label_set_text(hint, "正在扫描附近 2.4GHz Wi-Fi 网络...");
    lv_obj_set_style_text_font(hint, ui_font_20(), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x666E80), 0);

    g_keyboard = lv_keyboard_create(panel);
    lv_obj_set_size(g_keyboard, 1170, 270);
    lv_obj_align(g_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(g_keyboard, lv_color_hex(0xEEF1F7), 0);
    lv_obj_set_style_text_font(g_keyboard, &lv_font_montserrat_20, 0);
    lv_obj_add_event_cb(g_keyboard, keyboard_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_keyboard, keyboard_event_cb, LV_EVENT_CANCEL, NULL);
    lv_obj_add_flag(g_keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void build_audio_modal(lv_obj_t *scr)
{
    g_audio_modal = lv_obj_create(scr);
    lv_obj_set_size(g_audio_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(g_audio_modal);
    lv_obj_set_style_bg_color(g_audio_modal, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(g_audio_modal, LV_OPA_40, 0);
    lv_obj_set_style_border_width(g_audio_modal, 0, 0);
    lv_obj_set_style_radius(g_audio_modal, 0, 0);
    lv_obj_set_style_pad_all(g_audio_modal, 0, 0);
    lv_obj_remove_flag(g_audio_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_audio_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(g_audio_modal);
    lv_obj_set_size(panel, 1220, 748);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0xF6F7FB), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(panel, 26, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_set_style_shadow_width(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    /* Header */
    lv_obj_t *hdr = lv_label_create(panel);
    lv_label_set_text(hdr, "音乐与音频工作台（ES8311 + 8欧 2W 喇叭）");
    lv_obj_set_style_text_font(hdr, ui_font_28(), 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 4, 4);

    lv_obj_t *player_hint = lv_label_create(panel);
    lv_label_set_text(player_hint, "电脑选歌或直接语音【我想听歌】");
    lv_obj_set_style_text_font(player_hint, ui_font_20(), 0);
    lv_obj_set_style_text_color(player_hint, lv_color_hex(0x666E80), 0);
    lv_obj_align(player_hint, LV_ALIGN_TOP_RIGHT, -134, 10);

    lv_obj_t *close_btn = lv_button_create(panel);
    lv_obj_set_size(close_btn, 110, 44);
    lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(close_btn, 22, 0);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(close_btn, 1, 0);
    lv_obj_set_style_border_color(close_btn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    lv_obj_add_event_cb(close_btn, close_audio_modal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close_btn);
    lv_label_set_text(cl, "关闭");
    lv_obj_set_style_text_font(cl, ui_font_20(), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(cl);

    /* Row 1: Live 20-Bar Waveform Visualizer Card */
    lv_obj_t *vis_card = lv_obj_create(panel);
    lv_obj_set_size(vis_card, 1180, 174);
    lv_obj_align(vis_card, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_style_bg_color(vis_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(vis_card, 1, 0);
    lv_obj_set_style_border_color(vis_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(vis_card, 20, 0);
    lv_obj_set_style_pad_all(vis_card, 14, 0);
    lv_obj_set_style_shadow_width(vis_card, 0, 0);
    lv_obj_remove_flag(vis_card, LV_OBJ_FLAG_SCROLLABLE);

    g_audio_status_lbl = lv_label_create(vis_card);
    lv_label_set_text(g_audio_status_lbl, "状态: 正在初始化 ES8311...  |  16kHz 单声道");
    lv_obj_set_style_text_font(g_audio_status_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_audio_status_lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(g_audio_status_lbl, LV_ALIGN_TOP_LEFT, 4, 4);

    g_audio_vad_pill = lv_obj_create(vis_card);
    lv_obj_set_size(g_audio_vad_pill, 168, 36);
    lv_obj_align(g_audio_vad_pill, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(g_audio_vad_pill, 18, 0);
    lv_obj_set_style_bg_color(g_audio_vad_pill, lv_color_hex(0xF3F5FA), 0);
    lv_obj_set_style_border_width(g_audio_vad_pill, 1, 0);
    lv_obj_set_style_border_color(g_audio_vad_pill, lv_color_hex(0xD5DCEB), 0);
    lv_obj_set_style_pad_all(g_audio_vad_pill, 0, 0);
    lv_obj_remove_flag(g_audio_vad_pill, LV_OBJ_FLAG_SCROLLABLE);

    g_audio_vad_lbl = lv_label_create(g_audio_vad_pill);
    lv_label_set_text(g_audio_vad_lbl, "环境安静");
    lv_obj_set_style_text_font(g_audio_vad_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_audio_vad_lbl, lv_color_hex(0x666E80), 0);
    lv_obj_center(g_audio_vad_lbl);

    g_audio_lvl_lbl = lv_label_create(vis_card);
    lv_label_set_text(g_audio_lvl_lbl, "麦克风:   0%");
    lv_obj_set_style_text_font(g_audio_lvl_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_audio_lvl_lbl, lv_color_hex(0xEC3B83), 0);
    lv_obj_align(g_audio_lvl_lbl, LV_ALIGN_TOP_RIGHT, -184, 4);

    /* 20 crisp bottom-aligned equalizer bars */
    int32_t start_x = 18;
    for (int i = 0; i < AUDIO_VIS_BARS; i++) {
        lv_obj_t *bar = lv_obj_create(vis_card);
        lv_obj_set_size(bar, 42, 8);
        lv_obj_align(bar, LV_ALIGN_BOTTOM_LEFT, start_x + i * 56, -4);
        lv_obj_set_style_radius(bar, 6, 0);
        lv_obj_set_style_border_width(bar, 0, 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
        g_vis_bars[i] = bar;
    }

    /* Row 2: Music Player Output & Transport Card */
    lv_obj_t *player_row = lv_obj_create(panel);
    lv_obj_set_size(player_row, 1180, 92);
    lv_obj_align(player_row, LV_ALIGN_TOP_MID, 0, 240);
    lv_obj_set_style_bg_color(player_row, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(player_row, 1, 0);
    lv_obj_set_style_border_color(player_row, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(player_row, 20, 0);
    lv_obj_set_style_pad_all(player_row, 10, 0);
    lv_obj_set_style_shadow_width(player_row, 0, 0);
    lv_obj_set_flex_flow(player_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(player_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(player_row, LV_OBJ_FLAG_SCROLLABLE);
    static const char *const titles[] = {"电脑播放", "小P喇叭", "随机输出", "上一首", "播放/暂停", "下一首"};
    for (int i = 0; i < 6; i++) {
        lv_obj_t *btn = create_ctrl_btn(player_row, titles[i], i < 3 ? 0x0369A1 : 0xEC3B83,
                                        player_btn_cb, (void *)(uintptr_t)(PLAYER_PC + i));
        lv_obj_set_style_bg_color(btn, lv_color_hex(i < 3 ? 0xEEF8FF : 0xFFF0F6), 0);
        lv_obj_set_width(btn, 174);
    }

    lv_obj_t *act_card = lv_obj_create(panel);
    lv_obj_set_size(act_card, 1180, 156);
    lv_obj_align(act_card, LV_ALIGN_TOP_MID, 0, 342);
    lv_obj_set_style_bg_color(act_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(act_card, 1, 0);
    lv_obj_set_style_border_color(act_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(act_card, 20, 0);
    lv_obj_set_style_pad_all(act_card, 14, 0);
    lv_obj_set_style_shadow_width(act_card, 0, 0);
    lv_obj_remove_flag(act_card, LV_OBJ_FLAG_SCROLLABLE);

    g_audio_clip_lbl = lv_label_create(act_card);
    lv_label_set_text(g_audio_clip_lbl, "PSRAM 录音缓存: 空（点击【开始录音】最长可录 10 秒）");
    lv_obj_set_style_text_font(g_audio_clip_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_audio_clip_lbl, lv_color_hex(0x5D6578), 0);
    lv_obj_align(g_audio_clip_lbl, LV_ALIGN_TOP_LEFT, 4, 0);

    lv_obj_t *act_row = lv_obj_create(act_card);
    lv_obj_set_size(act_row, 1146, 88);
    lv_obj_align(act_row, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(act_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(act_row, 0, 0);
    lv_obj_set_style_pad_all(act_row, 0, 0);
    lv_obj_set_flex_flow(act_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(act_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(act_row, LV_OBJ_FLAG_SCROLLABLE);

    g_rec_btn  = create_audio_btn(act_row, "开始录音",   0xE11D48, 0xFFF1F3, audio_rec_btn_cb,    &g_rec_btn_lbl);
                 create_audio_btn(act_row, "回放录音",   0x14804A, 0xEDFBF2, audio_play_btn_cb,   &g_play_btn_lbl);
    g_echo_btn = create_audio_btn(act_row, "0.35s回声",  0xB45309, 0xFFF7ED, audio_echo_btn_cb,   &g_echo_btn_lbl);
                 create_audio_btn(act_row, "科幻提示音", 0x0369A1, 0xEEF8FF, audio_chime_btn_cb,  NULL);
                 create_audio_btn(act_row, "8音阶测试",  0x6D28D9, 0xF4F0FF, audio_melody_btn_cb, NULL);
                 create_audio_btn(act_row, "全部停止",   0x5D6578, 0xF3F5FA, audio_stop_btn_cb,   NULL);

    /* Row 3 Left: Hardware Speaker Volume Card */
    lv_obj_t *vol_card = lv_obj_create(panel);
    lv_obj_set_size(vol_card, 580, 184);
    lv_obj_align(vol_card, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(vol_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(vol_card, 1, 0);
    lv_obj_set_style_border_color(vol_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(vol_card, 20, 0);
    lv_obj_set_style_pad_all(vol_card, 18, 0);
    lv_obj_set_style_shadow_width(vol_card, 0, 0);
    lv_obj_remove_flag(vol_card, LV_OBJ_FLAG_SCROLLABLE);

    g_vol_label = lv_label_create(vol_card);
    lv_label_set_text(g_vol_label, "喇叭音量: 72%");
    lv_obj_set_style_text_font(g_vol_label, ui_font_28(), 0);
    lv_obj_set_style_text_color(g_vol_label, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(g_vol_label, LV_ALIGN_TOP_LEFT, 0, 0);

    g_vol_slider = lv_slider_create(vol_card);
    lv_obj_set_size(g_vol_slider, 520, 22);
    lv_slider_set_range(g_vol_slider, 0, 100);
    lv_slider_set_value(g_vol_slider, 72, LV_ANIM_OFF);
    lv_obj_align(g_vol_slider, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_color(g_vol_slider, lv_color_hex(0xE6EAF3), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_vol_slider, lv_color_hex(0xEC3B83), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(g_vol_slider, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
    lv_obj_set_style_border_width(g_vol_slider, 2, LV_PART_KNOB);
    lv_obj_set_style_border_color(g_vol_slider, lv_color_hex(0xEC3B83), LV_PART_KNOB);
    lv_obj_add_event_cb(g_vol_slider, volume_slider_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *vhint = lv_label_create(vol_card);
    lv_label_set_text(vhint, "ES8311 硬件音量 + GPIO53 功放（与网页双向同步）");
    lv_obj_set_style_text_font(vhint, ui_font_20(), 0);
    lv_obj_set_style_text_color(vhint, lv_color_hex(0x666E80), 0);
    lv_obj_align(vhint, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    /* Row 3 Right: Hardware Microphone Gain Card */
    lv_obj_t *gain_card = lv_obj_create(panel);
    lv_obj_set_size(gain_card, 580, 184);
    lv_obj_align(gain_card, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(gain_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(gain_card, 1, 0);
    lv_obj_set_style_border_color(gain_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(gain_card, 20, 0);
    lv_obj_set_style_pad_all(gain_card, 18, 0);
    lv_obj_set_style_shadow_width(gain_card, 0, 0);
    lv_obj_remove_flag(gain_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *gtitle = lv_label_create(gain_card);
    lv_label_set_text(gtitle, "麦克风灵敏度（硬件增益）");
    lv_obj_set_style_text_font(gtitle, ui_font_28(), 0);
    lv_obj_set_style_text_color(gtitle, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(gtitle, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *grow = lv_obj_create(gain_card);
    lv_obj_set_size(grow, 536, 68);
    lv_obj_align(grow, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_bg_opa(grow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grow, 0, 0);
    lv_obj_set_style_pad_all(grow, 0, 0);
    lv_obj_set_flex_flow(grow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(grow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(grow, LV_OBJ_FLAG_SCROLLABLE);

    static const char *gain_labels[3] = { "24dB 近距", "30dB 桌面", "36dB 远距" };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *gb = lv_button_create(grow);
        lv_obj_set_size(gb, 168, 56);
        lv_obj_set_style_radius(gb, 28, 0);
        lv_obj_set_style_bg_color(gb, lv_color_hex(i == 1 ? 0x16A34A : 0xF7F8FC), 0);
        lv_obj_set_style_border_width(gb, 2, 0);
        lv_obj_set_style_border_color(gb, lv_color_hex(i == 1 ? 0x16A34A : 0xDCE2EF), 0);
        lv_obj_set_style_shadow_width(gb, 0, 0);
        lv_obj_add_event_cb(gb, mic_gain_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)g_gain_vals[i]);

        lv_obj_t *gl = lv_label_create(gb);
        lv_label_set_text(gl, gain_labels[i]);
        lv_obj_set_style_text_font(gl, ui_font_20(), 0);
        lv_obj_set_style_text_color(gl, lv_color_hex(i == 1 ? 0xFFFFFF : 0x5D6578), 0);
        lv_obj_center(gl);
        g_gain_btns[i] = gb;
    }

    lv_obj_t *ghint = lv_label_create(gain_card);
    lv_label_set_text(ghint, "常规桌面说话推荐 30dB，远距离拾音可切 36dB");
    lv_obj_set_style_text_font(ghint, ui_font_20(), 0);
    lv_obj_set_style_text_color(ghint, lv_color_hex(0x666E80), 0);
    lv_obj_align(ghint, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

static lv_obj_t *create_cam_opt_btn(lv_obj_t *parent, const char *text, uint32_t border_hex,
                                    lv_event_cb_t cb, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 170, 54);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

static void build_vision_modal(lv_obj_t *scr)
{
    memset(&g_cam_img_dsc, 0, sizeof(g_cam_img_dsc));
    g_cam_img_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    g_cam_img_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    g_cam_img_dsc.header.w = CAM_IMG_WIDTH;
    g_cam_img_dsc.header.h = CAM_IMG_HEIGHT;
    g_cam_img_dsc.header.stride = CAM_IMG_WIDTH * 2;
    g_cam_img_dsc.data_size = CAM_FRAME_SIZE;
    g_cam_img_dsc.data = NULL;

    g_vision_modal = lv_obj_create(scr);
    lv_obj_set_size(g_vision_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(g_vision_modal);
    lv_obj_set_style_bg_color(g_vision_modal, lv_color_hex(0xEAEFF8), 0);
    lv_obj_set_style_bg_opa(g_vision_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_vision_modal, 0, 0);
    lv_obj_set_style_radius(g_vision_modal, 0, 0);
    lv_obj_set_style_pad_all(g_vision_modal, 0, 0);
    lv_obj_remove_flag(g_vision_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_vision_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(g_vision_modal);
    lv_obj_set_size(panel, 1220, 748);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0xF6F7FB), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(panel, 26, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_set_style_shadow_width(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    /* Header */
    lv_obj_t *hdr = lv_label_create(panel);
    lv_label_set_text(hdr, "视觉取景 · ESP-WHO 视觉 AI（OV5647）");
    lv_obj_set_style_text_font(hdr, ui_font_28(), 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 4, 4);

    lv_obj_t *close_btn = lv_button_create(panel);
    lv_obj_set_size(close_btn, 110, 44);
    lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(close_btn, 22, 0);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(close_btn, 1, 0);
    lv_obj_set_style_border_color(close_btn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    lv_obj_add_event_cb(close_btn, close_vision_modal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close_btn);
    lv_label_set_text(cl, "关闭");
    lv_obj_set_style_text_font(cl, ui_font_20(), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(cl);

    /* Left: Pixel-exact 800x640 Live Viewfinder Frame */
    g_cam_frame_box = lv_obj_create(panel);
    lv_obj_set_size(g_cam_frame_box, 808, 648);
    lv_obj_align(g_cam_frame_box, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(g_cam_frame_box, lv_color_hex(0x0E1320), 0);
    lv_obj_set_style_border_width(g_cam_frame_box, 2, 0);
    lv_obj_set_style_border_color(g_cam_frame_box, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_radius(g_cam_frame_box, 20, 0);
    lv_obj_set_style_pad_all(g_cam_frame_box, 0, 0);
    lv_obj_remove_flag(g_cam_frame_box, LV_OBJ_FLAG_SCROLLABLE);

    g_cam_img = lv_image_create(g_cam_frame_box);
    lv_obj_set_size(g_cam_img, CAM_IMG_WIDTH, CAM_IMG_HEIGHT);
    lv_obj_center(g_cam_img);
    lv_obj_add_flag(g_cam_img, LV_OBJ_FLAG_HIDDEN);

    /* ESP-WHO Real-Time Face Bounding Boxes + Identity Badges + 5 Facial Landmarks Overlay */
    for (int i = 0; i < FACE_WHO_MAX_FACES; i++) {
        g_face_box[i] = lv_obj_create(g_cam_frame_box);
        lv_obj_set_size(g_face_box[i], 100, 100);
        lv_obj_set_style_bg_opa(g_face_box[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(g_face_box[i], 3, 0);
        lv_obj_set_style_border_color(g_face_box[i], lv_color_hex(0xEC3B83), 0);
        lv_obj_set_style_radius(g_face_box[i], 12, 0);
        lv_obj_set_style_pad_all(g_face_box[i], 0, 0);
        lv_obj_remove_flag(g_face_box[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(g_face_box[i], LV_OBJ_FLAG_HIDDEN);

        g_face_tag[i] = lv_label_create(g_cam_frame_box);
        lv_label_set_text(g_face_tag[i], "人脸");
        lv_obj_set_style_text_font(g_face_tag[i], ui_font_20(), 0);
        lv_obj_set_style_text_color(g_face_tag[i], lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_bg_color(g_face_tag[i], lv_color_hex(0xEC3B83), 0);
        lv_obj_set_style_bg_opa(g_face_tag[i], LV_OPA_90, 0);
        lv_obj_set_style_radius(g_face_tag[i], 10, 0);
        lv_obj_set_style_pad_hor(g_face_tag[i], 10, 0);
        lv_obj_set_style_pad_ver(g_face_tag[i], 2, 0);
        lv_obj_add_flag(g_face_tag[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (int k = 0; k < 5; k++) {
        g_face_kpt[k] = lv_obj_create(g_cam_frame_box);
        lv_obj_set_size(g_face_kpt[k], 8, 8);
        lv_obj_set_style_radius(g_face_kpt[k], 4, 0);
        lv_obj_set_style_bg_color(g_face_kpt[k], lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_border_width(g_face_kpt[k], 0, 0);
        lv_obj_remove_flag(g_face_kpt[k], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(g_face_kpt[k], LV_OBJ_FLAG_HIDDEN);
    }

    /* Translucent HUD pill over top-left of viewfinder */
    lv_obj_t *hud_pill = lv_obj_create(g_cam_frame_box);
    lv_obj_set_size(hud_pill, 400, 38);
    lv_obj_align(hud_pill, LV_ALIGN_TOP_LEFT, 12, 12);
    lv_obj_set_style_bg_color(hud_pill, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(hud_pill, LV_OPA_80, 0);
    lv_obj_set_style_border_width(hud_pill, 1, 0);
    lv_obj_set_style_border_color(hud_pill, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_radius(hud_pill, 19, 0);
    lv_obj_set_style_pad_all(hud_pill, 0, 0);
    lv_obj_remove_flag(hud_pill, LV_OBJ_FLAG_SCROLLABLE);

    g_cam_hud_lbl = lv_label_create(hud_pill);
    lv_label_set_text(g_cam_hud_lbl, "正在启动 OV5647 摄像头...");
    lv_obj_set_style_text_font(g_cam_hud_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_cam_hud_lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_center(g_cam_hud_lbl);

    /* Right Control Sidebar (356 x 648) */
    lv_obj_t *side = lv_obj_create(panel);
    lv_obj_set_size(side, 356, 648);
    lv_obj_align(side, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_opa(side, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(side, 0, 0);
    lv_obj_set_style_pad_all(side, 0, 0);
    lv_obj_set_style_pad_row(side, 14, 0);
    lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(side, LV_OBJ_FLAG_SCROLLABLE);

    /* Hero Capture Photo Button */
    lv_obj_t *cap_btn = lv_button_create(side);
    lv_obj_set_size(cap_btn, 356, 80);
    lv_obj_set_style_radius(cap_btn, 40, 0);
    lv_obj_set_style_bg_color(cap_btn, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(cap_btn, 0, 0);
    lv_obj_set_style_shadow_width(cap_btn, 0, 0);
    lv_obj_add_event_cb(cap_btn, cam_capture_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cap_lbl = lv_label_create(cap_btn);
    lv_label_set_text(cap_lbl, "咔嚓拍照");
    lv_obj_set_style_text_font(cap_lbl, ui_font_28(), 0);
    lv_obj_set_style_text_color(cap_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(cap_lbl);

    /* Freeze / Resume Live Preview */
    g_cam_freeze_btn = lv_button_create(side);
    lv_obj_set_size(g_cam_freeze_btn, 356, 54);
    lv_obj_set_style_radius(g_cam_freeze_btn, 27, 0);
    lv_obj_set_style_bg_color(g_cam_freeze_btn, lv_color_hex(0xEDFBF2), 0);
    lv_obj_set_style_border_width(g_cam_freeze_btn, 2, 0);
    lv_obj_set_style_border_color(g_cam_freeze_btn, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_shadow_width(g_cam_freeze_btn, 0, 0);
    lv_obj_add_event_cb(g_cam_freeze_btn, cam_freeze_btn_cb, LV_EVENT_CLICKED, NULL);
    g_cam_freeze_lbl = lv_label_create(g_cam_freeze_btn);
    lv_label_set_text(g_cam_freeze_lbl, "定格当前画面");
    lv_obj_set_style_text_font(g_cam_freeze_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_cam_freeze_lbl, lv_color_hex(0x14804A), 0);
    lv_obj_center(g_cam_freeze_lbl);

    /* ISP Toggle Grid Row 1 */
    lv_obj_t *row1 = lv_obj_create(side);
    lv_obj_set_size(row1, 356, 56);
    lv_obj_set_style_bg_opa(row1, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row1, 0, 0);
    lv_obj_set_style_pad_all(row1, 0, 0);
    lv_obj_set_flex_flow(row1, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row1, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row1, LV_OBJ_FLAG_SCROLLABLE);

    g_cam_awb_btn = create_cam_opt_btn(row1, "自动白平衡: 开", 0x38BDF8, cam_awb_btn_cb, &g_cam_awb_lbl);
    g_cam_ccm_btn = create_cam_opt_btn(row1, "鲜艳色彩: 开",   0xA855F7, cam_ccm_btn_cb, &g_cam_ccm_lbl);

    /* ISP Toggle Grid Row 2 */
    lv_obj_t *row2 = lv_obj_create(side);
    lv_obj_set_size(row2, 356, 56);
    lv_obj_set_style_bg_opa(row2, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row2, 0, 0);
    lv_obj_set_style_pad_all(row2, 0, 0);
    lv_obj_set_flex_flow(row2, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row2, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row2, LV_OBJ_FLAG_SCROLLABLE);

    g_cam_flip_btn = create_cam_opt_btn(row2, "画面翻转: 关", 0xDCE2EF, cam_flip_btn_cb, &g_cam_flip_lbl);
                     create_cam_opt_btn(row2, "曝光: 自动",   0x38BDF8, cam_exp_btn_cb,  &g_cam_exp_lbl);

    /* Hardware ISP Pro Preset Bar (BF Denoise + Hardware Sharpen + Color Tone, 0% CPU!) */
    lv_obj_t *row_isp = lv_obj_create(side);
    lv_obj_set_size(row_isp, 356, 44);
    lv_obj_set_style_bg_opa(row_isp, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row_isp, 0, 0);
    lv_obj_set_style_pad_all(row_isp, 0, 0);
    lv_obj_set_flex_flow(row_isp, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row_isp, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row_isp, LV_OBJ_FLAG_SCROLLABLE);

    static const char *isp_lbls[4] = { "标准", "通透", "夜景", "锐化" };
    for (int i = 0; i < 4; i++) {
        g_cam_isp_btn[i] = lv_button_create(row_isp);
        lv_obj_set_size(g_cam_isp_btn[i], 84, 40);
        lv_obj_set_style_radius(g_cam_isp_btn[i], 20, 0);
        lv_obj_set_style_bg_color(g_cam_isp_btn[i], lv_color_hex(i == 0 ? 0xEC3B83 : 0xF7F8FC), 0);
        lv_obj_set_style_border_width(g_cam_isp_btn[i], 1, 0);
        lv_obj_set_style_border_color(g_cam_isp_btn[i], lv_color_hex(i == 0 ? 0xEC3B83 : 0xDCE2EF), 0);
        lv_obj_set_style_shadow_width(g_cam_isp_btn[i], 0, 0);
        lv_obj_add_event_cb(g_cam_isp_btn[i], cam_isp_preset_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *il = lv_label_create(g_cam_isp_btn[i]);
        lv_label_set_text(il, isp_lbls[i]);
        lv_obj_set_style_text_font(il, ui_font_16(), 0);
        lv_obj_set_style_text_color(il, lv_color_hex(i == 0 ? 0xFFFFFF : 0x5D6578), 0);
        lv_obj_center(il);
    }

    /* ESP-WHO Face Detection & Recognition Control Row */
    lv_obj_t *row_face = lv_obj_create(side);
    lv_obj_set_size(row_face, 356, 52);
    lv_obj_set_style_bg_opa(row_face, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row_face, 0, 0);
    lv_obj_set_style_pad_all(row_face, 0, 0);
    lv_obj_set_flex_flow(row_face, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row_face, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row_face, LV_OBJ_FLAG_SCROLLABLE);

    g_cam_face_btn = lv_button_create(row_face);
    lv_obj_set_size(g_cam_face_btn, 128, 48);
    lv_obj_set_style_radius(g_cam_face_btn, 24, 0);
    lv_obj_set_style_bg_color(g_cam_face_btn, lv_color_hex(0xF5F0FF), 0);
    lv_obj_set_style_border_width(g_cam_face_btn, 2, 0);
    lv_obj_set_style_border_color(g_cam_face_btn, lv_color_hex(0xC4B5FD), 0);
    lv_obj_set_style_shadow_width(g_cam_face_btn, 0, 0);
    lv_obj_add_event_cb(g_cam_face_btn, cam_face_toggle_cb, LV_EVENT_CLICKED, NULL);
    g_cam_face_lbl = lv_label_create(g_cam_face_btn);
    lv_label_set_text(g_cam_face_lbl, "人脸AI: 关");
    lv_obj_set_style_text_font(g_cam_face_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_cam_face_lbl, lv_color_hex(0x6D28D9), 0);
    lv_obj_center(g_cam_face_lbl);

    lv_obj_t *enroll_btn = lv_button_create(row_face);
    lv_obj_set_size(enroll_btn, 118, 48);
    lv_obj_set_style_radius(enroll_btn, 24, 0);
    lv_obj_set_style_bg_color(enroll_btn, lv_color_hex(0xEDFBF2), 0);
    lv_obj_set_style_border_width(enroll_btn, 2, 0);
    lv_obj_set_style_border_color(enroll_btn, lv_color_hex(0x86EFAC), 0);
    lv_obj_set_style_shadow_width(enroll_btn, 0, 0);
    lv_obj_add_event_cb(enroll_btn, cam_face_enroll_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *elbl = lv_label_create(enroll_btn);
    lv_label_set_text(elbl, "录入人脸");
    lv_obj_set_style_text_font(elbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(elbl, lv_color_hex(0x14804A), 0);
    lv_obj_center(elbl);

    lv_obj_t *clr_face_btn = lv_button_create(row_face);
    lv_obj_set_size(clr_face_btn, 96, 48);
    lv_obj_set_style_radius(clr_face_btn, 24, 0);
    lv_obj_set_style_bg_color(clr_face_btn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(clr_face_btn, 2, 0);
    lv_obj_set_style_border_color(clr_face_btn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(clr_face_btn, 0, 0);
    lv_obj_add_event_cb(clr_face_btn, cam_face_clear_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *clbl = lv_label_create(clr_face_btn);
    lv_label_set_text(clbl, "清空库");
    lv_obj_set_style_text_font(clbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(clbl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(clbl);

    /* Live Status Banner */
    lv_obj_t *note_box = lv_obj_create(side);
    lv_obj_set_size(note_box, 356, 46);
    lv_obj_set_style_bg_color(note_box, lv_color_hex(0xEDFBF2), 0);
    lv_obj_set_style_border_width(note_box, 1, 0);
    lv_obj_set_style_border_color(note_box, lv_color_hex(0x86EFAC), 0);
    lv_obj_set_style_radius(note_box, 14, 0);
    lv_obj_set_style_pad_all(note_box, 6, 0);
    lv_obj_remove_flag(note_box, LV_OBJ_FLAG_SCROLLABLE);

    g_cam_note_lbl = lv_label_create(note_box);
    lv_label_set_text(g_cam_note_lbl, "硬件 ISP + ESP-WHO 已就绪");
    lv_obj_set_style_text_font(g_cam_note_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_cam_note_lbl, lv_color_hex(0x14804A), 0);
    lv_label_set_long_mode(g_cam_note_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_cam_note_lbl, 336);
    lv_obj_center(g_cam_note_lbl);

    /* Hardware Telemetry Block */
    create_status_block(side, "ISP 滤镜 / ESP-WHO / MJPEG 流", 0xEC3B83, 148, &g_cam_info_lbl);
    if (g_cam_info_lbl) lv_obj_set_style_text_font(g_cam_info_lbl, ui_font_16(), 0);
}

static lv_obj_t *create_ai_hero_btn(lv_obj_t *parent, const char *text, uint32_t border_hex,
                                    uint32_t bg_hex, uint32_t txt_hex, lv_event_cb_t cb, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, 376, 74);
    lv_obj_set_style_radius(btn, 37, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_border_width(btn, border_hex ? 2 : 0, 0);
    if (border_hex) lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font_28(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(txt_hex), 0);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

static void build_ai_modal(lv_obj_t *scr)
{
    g_ai_modal = lv_obj_create(scr);
    lv_obj_set_size(g_ai_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(g_ai_modal);
    lv_obj_set_style_bg_color(g_ai_modal, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(g_ai_modal, LV_OPA_40, 0);
    lv_obj_set_style_border_width(g_ai_modal, 0, 0);
    lv_obj_set_style_radius(g_ai_modal, 0, 0);
    lv_obj_set_style_pad_all(g_ai_modal, 0, 0);
    lv_obj_remove_flag(g_ai_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_ai_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(g_ai_modal);
    lv_obj_set_size(panel, 1220, 748);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0xF6F7FB), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(panel, 26, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_set_style_shadow_width(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    /* Header */
    lv_obj_t *hdr = lv_label_create(panel);
    lv_label_set_text(hdr, "AI 多模态大脑工作台");
    lv_obj_set_style_text_font(hdr, ui_font_28(), 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 4, 4);

    g_ai_engine_btn = lv_button_create(panel);
    lv_obj_set_size(g_ai_engine_btn, 154, 44);
    lv_obj_align(g_ai_engine_btn, LV_ALIGN_TOP_RIGHT, -468, 0);
    lv_obj_set_style_radius(g_ai_engine_btn, 22, 0);
    lv_obj_set_style_bg_color(g_ai_engine_btn, lv_color_hex(0xEEF6FF), 0);
    lv_obj_set_style_border_width(g_ai_engine_btn, 2, 0);
    lv_obj_set_style_border_color(g_ai_engine_btn, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_shadow_width(g_ai_engine_btn, 0, 0);
    lv_obj_add_event_cb(g_ai_engine_btn, ai_engine_btn_cb, LV_EVENT_CLICKED, NULL);
    g_ai_engine_lbl = lv_label_create(g_ai_engine_btn);
    lv_label_set_text(g_ai_engine_lbl, "引擎: 小P");
    lv_obj_set_style_text_font(g_ai_engine_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_engine_lbl, lv_color_hex(0x1D4ED8), 0);
    lv_obj_center(g_ai_engine_lbl);

    g_ai_target_btn = lv_button_create(panel);
    lv_obj_set_size(g_ai_target_btn, 154, 44);
    lv_obj_align(g_ai_target_btn, LV_ALIGN_TOP_RIGHT, -302, 0);
    lv_obj_set_style_radius(g_ai_target_btn, 22, 0);
    lv_obj_set_style_bg_color(g_ai_target_btn, lv_color_hex(0xF5F0FF), 0);
    lv_obj_set_style_border_width(g_ai_target_btn, 2, 0);
    lv_obj_set_style_border_color(g_ai_target_btn, lv_color_hex(0xDDD6FE), 0);
    lv_obj_set_style_shadow_width(g_ai_target_btn, 0, 0);
    lv_obj_add_event_cb(g_ai_target_btn, ai_target_btn_cb, LV_EVENT_CLICKED, NULL);
    g_ai_target_lbl = lv_label_create(g_ai_target_btn);
    lv_label_set_text(g_ai_target_lbl, "控制: 任意");
    lv_obj_set_style_text_font(g_ai_target_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_target_lbl, lv_color_hex(0x6D28D9), 0);
    lv_obj_center(g_ai_target_lbl);

    g_ai_hf_btn = lv_button_create(panel);
    lv_obj_set_size(g_ai_hf_btn, 178, 44);
    lv_obj_align(g_ai_hf_btn, LV_ALIGN_TOP_RIGHT, -112, 0);
    lv_obj_set_style_radius(g_ai_hf_btn, 22, 0);
    lv_obj_set_style_bg_color(g_ai_hf_btn, lv_color_hex(0xF1F3F8), 0);
    lv_obj_set_style_border_width(g_ai_hf_btn, 2, 0);
    lv_obj_set_style_border_color(g_ai_hf_btn, lv_color_hex(0xDCE2EF), 0);
    lv_obj_set_style_shadow_width(g_ai_hf_btn, 0, 0);
    lv_obj_add_event_cb(g_ai_hf_btn, ai_handsfree_btn_cb, LV_EVENT_CLICKED, NULL);
    g_ai_hf_lbl = lv_label_create(g_ai_hf_btn);
    lv_label_set_text(g_ai_hf_lbl, "声控唤醒: 关");
    lv_obj_set_style_text_font(g_ai_hf_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_hf_lbl, lv_color_hex(0x5D6578), 0);
    lv_obj_center(g_ai_hf_lbl);

    lv_obj_t *close_btn = lv_button_create(panel);
    lv_obj_set_size(close_btn, 100, 44);
    lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(close_btn, 22, 0);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(close_btn, 1, 0);
    lv_obj_set_style_border_color(close_btn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    lv_obj_add_event_cb(close_btn, close_ai_modal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close_btn);
    lv_label_set_text(cl, "关闭");
    lv_obj_set_style_text_font(cl, ui_font_20(), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(cl);

    /* Row 1: 3 Hero Multimodal Trigger Buttons */
    lv_obj_t *hero_row = lv_obj_create(panel);
    lv_obj_set_size(hero_row, 1180, 78);
    lv_obj_align(hero_row, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_style_bg_opa(hero_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hero_row, 0, 0);
    lv_obj_set_style_pad_all(hero_row, 0, 0);
    lv_obj_set_flex_flow(hero_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hero_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(hero_row, LV_OBJ_FLAG_SCROLLABLE);

                    create_ai_hero_btn(hero_row, "拍图识物",    0xF59E0B, 0xFFF7ED, 0xB45309, ai_see_describe_cb, NULL);
    g_ai_vsee_btn  = create_ai_hero_btn(hero_row, "语音 + 识图", 0x22C55E, 0xEDFBF2, 0x14804A, ai_voice_see_cb,    &g_ai_vsee_lbl);
    g_ai_vchat_btn = create_ai_hero_btn(hero_row, "语音对话",    0x000000, 0xEC3B83, 0xFFFFFF, ai_voice_chat_cb,   &g_ai_vchat_lbl);

    /* Row 2: 5 Quick-Prompt Chips */
    lv_obj_t *chip_row = lv_obj_create(panel);
    lv_obj_set_size(chip_row, 1180, 50);
    lv_obj_align(chip_row, LV_ALIGN_TOP_MID, 0, 144);
    lv_obj_set_style_bg_opa(chip_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chip_row, 0, 0);
    lv_obj_set_style_pad_all(chip_row, 0, 0);
    lv_obj_set_flex_flow(chip_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chip_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(chip_row, LV_OBJ_FLAG_SCROLLABLE);

    static const char *chip_names[5] = { "识别眼前物体", "识别文字 OCR", "点评我的桌面", "打个招呼", "测试 AI 连接" };
    static const uint32_t chip_cols[5] = { 0xB45309, 0x0369A1, 0x6D28D9, 0x14804A, 0xBE185D };
    static const uint32_t chip_bgs[5]  = { 0xFFF7ED, 0xEEF8FF, 0xF4F0FF, 0xEDFBF2, 0xFFF0F6 };
    for (int i = 0; i < 5; i++) {
        lv_obj_t *cb = lv_button_create(chip_row);
        lv_obj_set_size(cb, 224, 46);
        lv_obj_set_style_radius(cb, 23, 0);
        lv_obj_set_style_bg_color(cb, lv_color_hex(chip_bgs[i]), 0);
        lv_obj_set_style_border_width(cb, 1, 0);
        lv_obj_set_style_border_color(cb, lv_color_hex(0xE4E8F2), 0);
        lv_obj_set_style_shadow_width(cb, 0, 0);
        lv_obj_add_event_cb(cb, ai_quick_chip_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *clbl = lv_label_create(cb);
        lv_label_set_text(clbl, chip_names[i]);
        lv_obj_set_style_text_font(clbl, ui_font_20(), 0);
        lv_obj_set_style_text_color(clbl, lv_color_hex(chip_cols[i]), 0);
        lv_obj_center(clbl);
    }

    /* Row 3: Custom Prompt Input + Send Buttons */
    lv_obj_t *ask_row = lv_obj_create(panel);
    lv_obj_set_size(ask_row, 1180, 56);
    lv_obj_align(ask_row, LV_ALIGN_TOP_MID, 0, 204);
    lv_obj_set_style_bg_opa(ask_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ask_row, 0, 0);
    lv_obj_set_style_pad_all(ask_row, 0, 0);
    lv_obj_remove_flag(ask_row, LV_OBJ_FLAG_SCROLLABLE);

    g_ai_prompt_ta = lv_textarea_create(ask_row);
    lv_obj_set_size(g_ai_prompt_ta, 826, 52);
    lv_obj_align(g_ai_prompt_ta, LV_ALIGN_LEFT_MID, 0, 0);
    lv_textarea_set_one_line(g_ai_prompt_ta, true);
    lv_textarea_set_max_length(g_ai_prompt_ta, 200);
    lv_textarea_set_placeholder_text(g_ai_prompt_ta, "输入问题（点击呼出键盘 / 插 USB 键盘），或打开网页端配 Key 与中文提问...");
    lv_obj_set_style_text_font(g_ai_prompt_ta, ui_font_20(), 0);
    lv_obj_set_style_bg_color(g_ai_prompt_ta, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_color(g_ai_prompt_ta, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_border_color(g_ai_prompt_ta, lv_color_hex(0xDCE2EF), 0);
    lv_obj_set_style_radius(g_ai_prompt_ta, 26, 0);
    lv_obj_add_event_cb(g_ai_prompt_ta, ai_ta_click_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *sp_btn = lv_button_create(ask_row);
    lv_obj_set_size(sp_btn, 168, 52);
    lv_obj_align(sp_btn, LV_ALIGN_RIGHT_MID, -168, 0);
    lv_obj_set_style_radius(sp_btn, 26, 0);
    lv_obj_set_style_bg_color(sp_btn, lv_color_hex(0xFFF7ED), 0);
    lv_obj_set_style_border_width(sp_btn, 2, 0);
    lv_obj_set_style_border_color(sp_btn, lv_color_hex(0xF59E0B), 0);
    lv_obj_set_style_shadow_width(sp_btn, 0, 0);
    lv_obj_add_event_cb(sp_btn, ai_send_photo_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *spl = lv_label_create(sp_btn);
    lv_label_set_text(spl, "拍照提问");
    lv_obj_set_style_text_font(spl, ui_font_20(), 0);
    lv_obj_set_style_text_color(spl, lv_color_hex(0xB45309), 0);
    lv_obj_center(spl);

    lv_obj_t *st_btn = lv_button_create(ask_row);
    lv_obj_set_size(st_btn, 156, 52);
    lv_obj_align(st_btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(st_btn, 26, 0);
    lv_obj_set_style_bg_color(st_btn, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(st_btn, 0, 0);
    lv_obj_set_style_shadow_width(st_btn, 0, 0);
    lv_obj_add_event_cb(st_btn, ai_send_text_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *stl = lv_label_create(st_btn);
    lv_label_set_text(stl, "文字提问");
    lv_obj_set_style_text_font(stl, ui_font_20(), 0);
    lv_obj_set_style_text_color(stl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(stl);

    /* Row 4: Large Scrollable Pure-White AI Response Card */
    g_ai_reply_card = lv_obj_create(panel);
    lv_obj_set_size(g_ai_reply_card, 1180, 424);
    lv_obj_align(g_ai_reply_card, LV_ALIGN_TOP_MID, 0, 270);
    lv_obj_set_style_bg_color(g_ai_reply_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(g_ai_reply_card, 1, 0);
    lv_obj_set_style_border_color(g_ai_reply_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(g_ai_reply_card, 20, 0);
    lv_obj_set_style_pad_all(g_ai_reply_card, 18, 0);
    lv_obj_set_style_pad_row(g_ai_reply_card, 10, 0);
    lv_obj_set_flex_flow(g_ai_reply_card, LV_FLEX_FLOW_COLUMN);

    g_ai_status_lbl = lv_label_create(g_ai_reply_card);
    lv_label_set_text(g_ai_status_lbl, "正在初始化 AI 多模态大脑...");
    lv_obj_set_style_text_font(g_ai_status_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_status_lbl, lv_color_hex(0x9B5CF6), 0);
    lv_obj_set_width(g_ai_status_lbl, 1136);

    g_ai_you_lbl = lv_label_create(g_ai_reply_card);
    lv_label_set_text(g_ai_you_lbl, "提示: 在网页控制台配置好 API Key 后，点击上方【拍图识物】即可体验！");
    lv_obj_set_style_text_font(g_ai_you_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_you_lbl, lv_color_hex(0xEC3B83), 0);
    lv_label_set_long_mode(g_ai_you_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_ai_you_lbl, 1136);

    g_ai_stage_pill = lv_obj_create(g_ai_reply_card);
    lv_obj_set_width(g_ai_stage_pill, 1136);
    lv_obj_set_height(g_ai_stage_pill, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(g_ai_stage_pill, 16, 0);
    lv_obj_set_style_bg_color(g_ai_stage_pill, lv_color_hex(0xF5F0FF), 0);
    lv_obj_set_style_border_width(g_ai_stage_pill, 2, 0);
    lv_obj_set_style_border_color(g_ai_stage_pill, lv_color_hex(0xC4B5FD), 0);
    lv_obj_set_style_pad_hor(g_ai_stage_pill, 16, 0);
    lv_obj_set_style_pad_ver(g_ai_stage_pill, 10, 0);
    lv_obj_remove_flag(g_ai_stage_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_ai_stage_pill, LV_OBJ_FLAG_HIDDEN);

    g_ai_stage_lbl = lv_label_create(g_ai_stage_pill);
    lv_obj_set_width(g_ai_stage_lbl, 1096);
    lv_label_set_long_mode(g_ai_stage_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_ai_stage_lbl, "智能体工作中 · 就绪");
    lv_obj_set_style_text_font(g_ai_stage_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_stage_lbl, lv_color_hex(0x6D28D9), 0);

    g_ai_reply_lbl = lv_label_create(g_ai_reply_card);
    lv_label_set_text(g_ai_reply_lbl, "P4-Jarvis 多模态 AI 大脑已就绪。");
    lv_obj_set_style_text_font(g_ai_reply_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_ai_reply_lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_text_line_space(g_ai_reply_lbl, 8, 0);
    lv_label_set_long_mode(g_ai_reply_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_ai_reply_lbl, 1136);

    /* Hidden On-Screen Keyboard for AI Prompt */
    g_ai_keyboard = lv_keyboard_create(panel);
    lv_obj_set_size(g_ai_keyboard, 1180, 250);
    lv_obj_align(g_ai_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(g_ai_keyboard, lv_color_hex(0xEEF1F7), 0);
    lv_obj_set_style_text_font(g_ai_keyboard, &lv_font_montserrat_20, 0);
    lv_obj_add_event_cb(g_ai_keyboard, ai_kbd_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_ai_keyboard, ai_kbd_event_cb, LV_EVENT_CANCEL, NULL);
    lv_obj_add_flag(g_ai_keyboard, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *create_rf_cmd_btn(lv_obj_t *parent, const char *text, uint32_t border_hex,
                                   uint32_t bg_hex, uint32_t txt_hex, lv_event_cb_t cb, const char *cmd_arg, int w)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, 42);
    lv_obj_set_style_radius(btn, 21, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_border_width(btn, border_hex ? 1 : 0, 0);
    if (border_hex) lv_obj_set_style_border_color(btn, lv_color_hex(border_hex), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)cmd_arg);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(txt_hex), 0);
    lv_obj_center(lbl);
    return btn;
}

static void build_rf_modal(lv_obj_t *scr)
{
    g_rf_modal = lv_obj_create(scr);
    lv_obj_set_size(g_rf_modal, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(g_rf_modal, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(g_rf_modal, LV_OPA_40, 0);
    lv_obj_set_style_border_width(g_rf_modal, 0, 0);
    lv_obj_set_style_pad_all(g_rf_modal, 0, 0);
    lv_obj_remove_flag(g_rf_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rf_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *panel = lv_obj_create(g_rf_modal);
    lv_obj_set_size(panel, 1220, 748);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0xF6F7FB), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(panel, 26, 0);
    lv_obj_set_style_pad_all(panel, 18, 0);
    lv_obj_set_style_shadow_width(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    /* Header row */
    lv_obj_t *hdr = lv_obj_create(panel);
    lv_obj_set_size(hdr, 1180, 52);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(hdr);
    lv_label_set_text(title, "射频雷达实验室");
    lv_obj_set_style_text_font(title, ui_font_28(), 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 4, 0);

    g_rf_tab_btn[0] = lv_button_create(hdr);
    lv_obj_set_size(g_rf_tab_btn[0], 210, 44);
    lv_obj_align(g_rf_tab_btn[0], LV_ALIGN_RIGHT_MID, -384, 0);
    lv_obj_set_style_radius(g_rf_tab_btn[0], 22, 0);
    lv_obj_set_style_border_width(g_rf_tab_btn[0], 2, 0);
    lv_obj_set_style_shadow_width(g_rf_tab_btn[0], 0, 0);
    lv_obj_add_event_cb(g_rf_tab_btn[0], rf_tab_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    lv_obj_t *t0l = lv_label_create(g_rf_tab_btn[0]);
    lv_label_set_text(t0l, "Wi-Fi 6 / BLE 雷达");
    lv_obj_set_style_text_font(t0l, ui_font_20(), 0);
    lv_obj_set_style_text_color(t0l, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(t0l);

    g_rf_tab_btn[1] = lv_button_create(hdr);
    lv_obj_set_size(g_rf_tab_btn[1], 246, 44);
    lv_obj_align(g_rf_tab_btn[1], LV_ALIGN_RIGHT_MID, -126, 0);
    lv_obj_set_style_radius(g_rf_tab_btn[1], 22, 0);
    lv_obj_set_style_border_width(g_rf_tab_btn[1], 2, 0);
    lv_obj_set_style_shadow_width(g_rf_tab_btn[1], 0, 0);
    lv_obj_add_event_cb(g_rf_tab_btn[1], rf_tab_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_t *t1l = lv_label_create(g_rf_tab_btn[1]);
    lv_label_set_text(t1l, "4G LTE 基站 (NoModem)");
    lv_obj_set_style_text_font(t1l, ui_font_20(), 0);
    lv_obj_set_style_text_color(t1l, lv_color_hex(0x5D6578), 0);
    lv_obj_center(t1l);

    lv_obj_t *close_btn = lv_button_create(hdr);
    lv_obj_set_size(close_btn, 114, 44);
    lv_obj_align(close_btn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(close_btn, 22, 0);
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(0xFFF1F3), 0);
    lv_obj_set_style_border_width(close_btn, 1, 0);
    lv_obj_set_style_border_color(close_btn, lv_color_hex(0xFDA4AF), 0);
    lv_obj_set_style_shadow_width(close_btn, 0, 0);
    lv_obj_add_event_cb(close_btn, close_rf_modal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close_btn);
    lv_label_set_text(cl, "关闭");
    lv_obj_set_style_text_font(cl, ui_font_20(), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(0xE11D48), 0);
    lv_obj_center(cl);

    /* ===== TAB 1: Real Wi-Fi 6 13-CH Spectrum + BLE 5.0 Radar (Onboard ESP32-C6) ===== */
    g_rf_tab_wifi = lv_obj_create(panel);
    lv_obj_set_size(g_rf_tab_wifi, 1180, 640);
    lv_obj_align(g_rf_tab_wifi, LV_ALIGN_TOP_MID, 0, 62);
    lv_obj_set_style_bg_opa(g_rf_tab_wifi, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_rf_tab_wifi, 0, 0);
    lv_obj_set_style_pad_all(g_rf_tab_wifi, 0, 0);
    lv_obj_remove_flag(g_rf_tab_wifi, LV_OBJ_FLAG_SCROLLABLE);

    /* Top spectrum card */
    lv_obj_t *spec_card = lv_obj_create(g_rf_tab_wifi);
    lv_obj_set_size(spec_card, 1180, 248);
    lv_obj_align(spec_card, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(spec_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(spec_card, 1, 0);
    lv_obj_set_style_border_color(spec_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(spec_card, 20, 0);
    lv_obj_set_style_pad_all(spec_card, 14, 0);
    lv_obj_set_style_shadow_width(spec_card, 0, 0);
    lv_obj_remove_flag(spec_card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *spec_hdr = lv_label_create(spec_card);
    lv_label_set_text(spec_hdr, "2.4GHz Wi-Fi 6 实时信道频谱 (CH1-CH13)  |  蓝=空闲  黄=轻拥挤  玫红=重拥挤");
    lv_obj_set_style_text_font(spec_hdr, ui_font_20(), 0);
    lv_obj_set_style_text_color(spec_hdr, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(spec_hdr, LV_ALIGN_TOP_LEFT, 4, 4);

    lv_obj_t *wscan_btn = lv_button_create(spec_card);
    lv_obj_set_size(wscan_btn, 162, 38);
    lv_obj_align(wscan_btn, LV_ALIGN_TOP_RIGHT, -176, -2);
    lv_obj_set_style_radius(wscan_btn, 19, 0);
    lv_obj_set_style_bg_color(wscan_btn, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(wscan_btn, 0, 0);
    lv_obj_set_style_shadow_width(wscan_btn, 0, 0);
    lv_obj_add_event_cb(wscan_btn, rf_wifi_scan_cb, LV_EVENT_CLICKED, NULL);
    g_rf_wifi_scan_lbl = lv_label_create(wscan_btn);
    lv_label_set_text(g_rf_wifi_scan_lbl, "扫描 Wi-Fi 6");
    lv_obj_set_style_text_font(g_rf_wifi_scan_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_wifi_scan_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(g_rf_wifi_scan_lbl);

    lv_obj_t *bscan_btn = lv_button_create(spec_card);
    lv_obj_set_size(bscan_btn, 166, 38);
    lv_obj_align(bscan_btn, LV_ALIGN_TOP_RIGHT, 0, -2);
    lv_obj_set_style_radius(bscan_btn, 19, 0);
    lv_obj_set_style_bg_color(bscan_btn, lv_color_hex(0xEEF8FF), 0);
    lv_obj_set_style_border_width(bscan_btn, 2, 0);
    lv_obj_set_style_border_color(bscan_btn, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_shadow_width(bscan_btn, 0, 0);
    lv_obj_add_event_cb(bscan_btn, rf_ble_scan_cb, LV_EVENT_CLICKED, NULL);
    g_rf_ble_scan_lbl = lv_label_create(bscan_btn);
    lv_label_set_text(g_rf_ble_scan_lbl, "扫描 BLE 蓝牙");
    lv_obj_set_style_text_font(g_rf_ble_scan_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_ble_scan_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_center(g_rf_ble_scan_lbl);

    /* 13-channel bar chart container */
    lv_obj_t *bars_row = lv_obj_create(spec_card);
    lv_obj_set_size(bars_row, 1148, 174);
    lv_obj_align(bars_row, LV_ALIGN_BOTTOM_MID, 0, 2);
    lv_obj_set_style_bg_color(bars_row, lv_color_hex(0xF7F8FC), 0);
    lv_obj_set_style_border_width(bars_row, 1, 0);
    lv_obj_set_style_border_color(bars_row, lv_color_hex(0xEAEFF6), 0);
    lv_obj_set_style_radius(bars_row, 16, 0);
    lv_obj_set_style_pad_hor(bars_row, 12, 0);
    lv_obj_set_style_pad_ver(bars_row, 6, 0);
    lv_obj_set_flex_flow(bars_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bars_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_remove_flag(bars_row, LV_OBJ_FLAG_SCROLLABLE);

    for (int c = 0; c < 13; c++) {
        lv_obj_t *col = lv_obj_create(bars_row);
        lv_obj_set_size(col, 74, 158);
        lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(col, 0, 0);
        lv_obj_set_style_pad_all(col, 0, 0);
        lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

        g_rf_ch_cnt_lbl[c] = lv_label_create(col);
        lv_label_set_text(g_rf_ch_cnt_lbl[c], "-");
        lv_obj_set_style_text_font(g_rf_ch_cnt_lbl[c], ui_font_20(), 0);
        lv_obj_set_style_text_color(g_rf_ch_cnt_lbl[c], lv_color_hex(0x5D6578), 0);
        lv_obj_align(g_rf_ch_cnt_lbl[c], LV_ALIGN_TOP_MID, 0, 0);

        g_rf_ch_bars[c] = lv_obj_create(col);
        lv_obj_set_size(g_rf_ch_bars[c], 38, 8);
        lv_obj_set_style_radius(g_rf_ch_bars[c], 8, 0);
        lv_obj_set_style_bg_color(g_rf_ch_bars[c], lv_color_hex(0xE2E8F0), 0);
        lv_obj_set_style_border_width(g_rf_ch_bars[c], 0, 0);
        lv_obj_align(g_rf_ch_bars[c], LV_ALIGN_BOTTOM_MID, 0, -24);

        char ch_lbl[8];
        snprintf(ch_lbl, sizeof(ch_lbl), "C%d", c + 1);
        lv_obj_t *clb = lv_label_create(col);
        lv_label_set_text(clb, ch_lbl);
        lv_obj_set_style_text_font(clb, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(clb, lv_color_hex(0x666E80), 0);
        lv_obj_align(clb, LV_ALIGN_BOTTOM_MID, 0, -2);
    }

    /* Bottom-left: Wi-Fi 6 AP table */
    lv_obj_t *wifi_card = lv_obj_create(g_rf_tab_wifi);
    lv_obj_set_size(wifi_card, 580, 378);
    lv_obj_align(wifi_card, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(wifi_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(wifi_card, 1, 0);
    lv_obj_set_style_border_color(wifi_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(wifi_card, 20, 0);
    lv_obj_set_style_pad_all(wifi_card, 14, 0);
    lv_obj_set_flex_flow(wifi_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(wifi_card, 8, 0);

    lv_obj_t *wt = lv_label_create(wifi_card);
    lv_label_set_text(wt, "附近 Wi-Fi 6 热点详情 (信道 / 信号 / 名称)");
    lv_obj_set_style_text_font(wt, ui_font_20(), 0);
    lv_obj_set_style_text_color(wt, lv_color_hex(0xEC3B83), 0);

    g_rf_wifi_list_lbl = lv_label_create(wifi_card);
    lv_obj_set_width(g_rf_wifi_list_lbl, 544);
    lv_label_set_long_mode(g_rf_wifi_list_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_rf_wifi_list_lbl, "正在扫描 Wi-Fi 6 频谱...");
    lv_obj_set_style_text_font(g_rf_wifi_list_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_wifi_list_lbl, lv_color_hex(0x1B1F2E), 0);

    /* Bottom-right: BLE 5.0 nearby radar */
    lv_obj_t *ble_card = lv_obj_create(g_rf_tab_wifi);
    lv_obj_set_size(ble_card, 580, 378);
    lv_obj_align(ble_card, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(ble_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(ble_card, 1, 0);
    lv_obj_set_style_border_color(ble_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(ble_card, 20, 0);
    lv_obj_set_style_pad_all(ble_card, 14, 0);
    lv_obj_set_flex_flow(ble_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(ble_card, 8, 0);

    lv_obj_t *bt = lv_label_create(ble_card);
    lv_label_set_text(bt, "附近 BLE 5.0 蓝牙设备雷达 (板载 ESP32-C6)");
    lv_obj_set_style_text_font(bt, ui_font_20(), 0);
    lv_obj_set_style_text_color(bt, lv_color_hex(0x0369A1), 0);

    g_rf_ble_list_lbl = lv_label_create(ble_card);
    lv_obj_set_width(g_rf_ble_list_lbl, 544);
    lv_label_set_long_mode(g_rf_ble_list_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_rf_ble_list_lbl, "点击上方【扫描 BLE 蓝牙】搜索手机/耳机/手表/信标信号强度与距离估算");
    lv_obj_set_style_text_font(g_rf_ble_list_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_ble_list_lbl, lv_color_hex(0x1B1F2E), 0);

    /* ===== TAB 2: NoModem 4G LTE Scanner via USB-CDC ESP32-S3 ===== */
    g_rf_tab_lte = lv_obj_create(panel);
    lv_obj_set_size(g_rf_tab_lte, 1180, 640);
    lv_obj_align(g_rf_tab_lte, LV_ALIGN_TOP_MID, 0, 62);
    lv_obj_set_style_bg_opa(g_rf_tab_lte, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_rf_tab_lte, 0, 0);
    lv_obj_set_style_pad_all(g_rf_tab_lte, 0, 0);
    lv_obj_remove_flag(g_rf_tab_lte, LV_OBJ_FLAG_SCROLLABLE);

    /* LTE status banner */
    lv_obj_t *lte_bar = lv_obj_create(g_rf_tab_lte);
    lv_obj_set_size(lte_bar, 1180, 46);
    lv_obj_align(lte_bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(lte_bar, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(lte_bar, 1, 0);
    lv_obj_set_style_border_color(lte_bar, lv_color_hex(0xDDD6FE), 0);
    lv_obj_set_style_radius(lte_bar, 16, 0);
    lv_obj_set_style_pad_hor(lte_bar, 14, 0);
    lv_obj_remove_flag(lte_bar, LV_OBJ_FLAG_SCROLLABLE);

    g_rf_lte_status_lbl = lv_label_create(lte_bar);
    lv_label_set_text(g_rf_lte_status_lbl, "[等待接入 ESP32-S3] 请将刷好 NoModem 的 ESP32-S3 插入 USB 2/3/4 号口，或先点【演示预览】");
    lv_obj_set_style_text_font(g_rf_lte_status_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_lte_status_lbl, lv_color_hex(0x6D28D9), 0);
    lv_obj_align(g_rf_lte_status_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    /* LTE command buttons row */
    lv_obj_t *lte_cmds = lv_obj_create(g_rf_tab_lte);
    lv_obj_set_size(lte_cmds, 1180, 48);
    lv_obj_align(lte_cmds, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_set_style_bg_opa(lte_cmds, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(lte_cmds, 0, 0);
    lv_obj_set_style_pad_all(lte_cmds, 0, 0);
    lv_obj_set_flex_flow(lte_cmds, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(lte_cmds, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(lte_cmds, LV_OBJ_FLAG_SCROLLABLE);

    create_rf_cmd_btn(lte_cmds, "射频自检",   0x000000, 0x10B981, 0xFFFFFF, rf_lte_cmd_cb,   "selftest",       136);
    create_rf_cmd_btn(lte_cmds, "实测底噪",   0x000000, 0xEC3B83, 0xFFFFFF, rf_lte_cmd_cb,   "diag 1850",      136);
    create_rf_cmd_btn(lte_cmds, "B3 1800M",  0x93C5FD, 0xEEF8FF, 0x0369A1, rf_lte_cmd_cb,   "scan 1840 1875", 142);
    create_rf_cmd_btn(lte_cmds, "B1 2100M",  0x93C5FD, 0xEEF8FF, 0x0369A1, rf_lte_cmd_cb,   "scan 2110 2155", 142);
    create_rf_cmd_btn(lte_cmds, "B40 2300M", 0xDDD6FE, 0xF4F0FF, 0x6D28D9, rf_lte_cmd_cb,   "scan 2350 2360", 146);
    create_rf_cmd_btn(lte_cmds, "停止扫描",   0xFDA4AF, 0xFFF1F3, 0xE11D48, rf_lte_stop_cb,  NULL,             132);
    create_rf_cmd_btn(lte_cmds, "演示预览",   0xFCD34D, 0xFFF7ED, 0xB45309, rf_lte_demo_cb,  NULL,             132);
    create_rf_cmd_btn(lte_cmds, "清空",       0xCBD5E1, 0xF1F5F9, 0x475569, rf_lte_clear_cb, NULL,              96);

    /* Parsed 4G LTE Cell Table card */
    lv_obj_t *cells_card = lv_obj_create(g_rf_tab_lte);
    lv_obj_set_size(cells_card, 1180, 318);
    lv_obj_align(cells_card, LV_ALIGN_TOP_MID, 0, 114);
    lv_obj_set_style_bg_color(cells_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(cells_card, 1, 0);
    lv_obj_set_style_border_color(cells_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(cells_card, 20, 0);
    lv_obj_set_style_pad_all(cells_card, 14, 0);
    lv_obj_set_flex_flow(cells_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(cells_card, 6, 0);

    lv_obj_t *ct = lv_label_create(cells_card);
    lv_label_set_text(ct, "NoModem 4G LTE 基站扫描结果 (仅被动接收解码，合规安全)");
    lv_obj_set_style_text_font(ct, ui_font_20(), 0);
    lv_obj_set_style_text_color(ct, lv_color_hex(0x6D28D9), 0);

    g_rf_lte_cells_lbl = lv_label_create(cells_card);
    lv_obj_set_width(g_rf_lte_cells_lbl, 1140);
    lv_label_set_long_mode(g_rf_lte_cells_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_rf_lte_cells_lbl, "尚未捕获 4G LTE 基站数据，可点【演示预览】查看效果。");
    lv_obj_set_style_text_font(g_rf_lte_cells_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_lte_cells_lbl, lv_color_hex(0x1B1F2E), 0);

    /* Raw lte> Terminal Log card (sleek AIMA dark-plum console) */
    lv_obj_t *log_card = lv_obj_create(g_rf_tab_lte);
    lv_obj_set_size(log_card, 1180, 196);
    lv_obj_align(log_card, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(log_card, lv_color_hex(0x2B2538), 0);
    lv_obj_set_style_border_width(log_card, 1, 0);
    lv_obj_set_style_border_color(log_card, lv_color_hex(0x463B5C), 0);
    lv_obj_set_style_radius(log_card, 18, 0);
    lv_obj_set_style_pad_all(log_card, 14, 0);

    g_rf_lte_log_lbl = lv_label_create(log_card);
    lv_obj_set_width(g_rf_lte_log_lbl, 1144);
    lv_label_set_long_mode(g_rf_lte_log_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_rf_lte_log_lbl, "lte> 等待 ESP32-S3 USB CDC-ACM 串口接入 (VID 0x303A / 115200 8N1)...");
    lv_obj_set_style_text_font(g_rf_lte_log_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_rf_lte_log_lbl, lv_color_hex(0x86EFAC), 0);

    rf_switch_tab(0);
}

static lv_obj_t *create_aima_chip_btn(lv_obj_t *parent, const char *text, int w, int h,
                                      uint32_t bg_hex, uint32_t bd_hex, uint32_t txt_hex,
                                      lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, h / 2, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(bd_hex), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(txt_hex), 0);
    lv_obj_center(lbl);
    return btn;
}

static void open_cc_top_cb(lv_event_t *e)     { (void)e; ui_tablet_os_open_cc(false); }
static void open_cc_bot_cb(lv_event_t *e)     { (void)e; ui_tablet_os_open_cc(true); }
static void open_remote_app_cb(lv_event_t *e) { (void)e; ui_tablet_os_open_remote(); }
static void open_sr_app_cb(lv_event_t *e)     { (void)e; ui_tablet_os_open_sr(); }
static void open_sys_app_cb(lv_event_t *e)    { (void)e; ui_tablet_os_open_sys(); }
static void open_pc_dash_cb(lv_event_t *e)    { (void)e; ui_proactive_open_pc_dash(); }
static void open_scenes_cb(lv_event_t *e)     { (void)e; ui_proactive_open_scenes(); }

static void os_set_brightness_direct(int pct) { apply_brightness(pct, true); }
static void os_open_dpp_direct(void)          { dpp_open_btn_cb(NULL); }
static void os_capture_photo_direct(void)     { ai_see_describe_cb(NULL); }
static void os_open_wifi_direct(void)         { open_net_modal_cb(NULL); }
static void os_open_vision_direct(void)       { open_vision_modal_cb(NULL); }
static void os_open_rf_direct(void)           { open_rf_modal_cb(NULL); }
static void os_open_pc_dash_direct(void)      { ui_proactive_open_pc_dash(); }
static void os_open_scenes_direct(void)       { ui_proactive_open_scenes(); }
static void os_start_voice_direct(void)       { ai_voice_chat_cb(NULL); }
static void os_req_standby_cb(bool en)        { g_req_standby = en ? 1 : 0; }
static void os_req_dark_cb(bool en)           { g_req_dark_mode = en ? 1 : 0; }
static void os_req_pc_dash_cb(bool en)        { g_req_pc_dash = en ? 1 : 0; }

static void close_all_including_os(void)
{
    ui_tablet_os_close_cc();
    ui_tablet_os_close_apps();
    close_all_main_modals_instant();
}

/* iOS-Style Touch Swipe Gestures (Swipe UP or DOWN -> iOS Liquid Glass Control Center; Swipe RIGHT -> Back) */
static void desktop_gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    if (ui_tablet_os_is_cc_open() || ui_tablet_os_is_standby()) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir == LV_DIR_TOP) {
        ui_tablet_os_open_cc(true);
    } else if (dir == LV_DIR_BOTTOM) {
        ui_tablet_os_open_cc(false);
    }
}

static void main_modal_swipe_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev || lv_indev_get_gesture_dir(indev) != LV_DIR_RIGHT) return;
    lv_obj_t *m = (lv_obj_t *)lv_event_get_user_data(e);
    if (m == g_net_modal)         close_net_modal_cb(NULL);
    else if (m == g_audio_modal)  close_audio_modal_cb(NULL);
    else if (m == g_vision_modal) close_vision_modal_cb(NULL);
    else if (m == g_ai_modal)     close_ai_modal_cb(NULL);
    else if (m == g_rf_modal)     close_rf_modal_cb(NULL);
}

/* Day Pearl-Lavender <-> Night Midnight-Slate Theme Switcher */
static void os_apply_dark_theme(bool dark)
{
    lv_obj_t *scr = lv_screen_active();
    if (scr) {
        lv_obj_set_style_bg_color(scr, lv_color_hex(dark ? 0x0B1120 : 0xF3F5FB), 0);
        lv_obj_set_style_bg_grad_color(scr, lv_color_hex(dark ? 0x161B33 : 0xF6EFFA), 0);
    }
    lv_color_t card_bg = lv_color_hex(dark ? 0x172033 : 0xFFFFFF);
    lv_color_t card_bd = lv_color_hex(dark ? 0x2B3954 : 0xE4E8F2);
    lv_obj_t *cards[4] = { g_top_bar, g_face_card, g_os_desk, g_ctrl_bar };
    for (int i = 0; i < 4; i++) {
        if (!cards[i]) continue;
        lv_obj_set_style_bg_color(cards[i], card_bg, 0);
        lv_obj_set_style_border_color(cards[i], card_bd, 0);
    }
    if (g_bright_label) {
        lv_obj_set_style_text_color(g_bright_label, lv_color_hex(dark ? 0xE2E8F0 : 0x1B1F2E), 0);
    }
    if (g_brand_lbl) {
        lv_obj_set_style_text_color(g_brand_lbl, lv_color_hex(dark ? 0xF8FAFC : 0x1B1F2E), 0);
    }
    if (g_desk_title_lbl) {
        lv_obj_set_style_text_color(g_desk_title_lbl, lv_color_hex(dark ? 0xF8FAFC : 0x1B1F2E), 0);
    }
}

static lv_obj_t *create_os_app_tile(lv_obj_t *parent, const char *badge_txt, const char *title, const char *sub,
                                    uint32_t badge_bg, uint32_t badge_fg, uint32_t border_hex,
                                    lv_event_cb_t cb)
{
    lv_obj_t *tile = lv_button_create(parent);
    lv_obj_set_size(tile, 174, 152);
    lv_obj_set_style_radius(tile, 22, 0);
    lv_obj_set_style_bg_color(tile, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(tile, 2, 0);
    lv_obj_set_style_border_color(tile, lv_color_hex(border_hex), 0);
    lv_obj_set_style_shadow_width(tile, 0, 0);
    lv_obj_set_style_pad_all(tile, 10, 0);
    lv_obj_add_event_cb(tile, cb, LV_EVENT_CLICKED, NULL);

    /* Crisp Rounded-Square OS App Icon Badge */
    lv_obj_t *ico = lv_obj_create(tile);
    lv_obj_set_size(ico, 58, 58);
    lv_obj_align(ico, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_radius(ico, 18, 0);
    lv_obj_set_style_bg_color(ico, lv_color_hex(badge_bg), 0);
    lv_obj_set_style_border_width(ico, 0, 0);
    lv_obj_set_style_pad_all(ico, 0, 0);
    lv_obj_remove_flag(ico, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(ico, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *ib = lv_label_create(ico);
    lv_label_set_text(ib, badge_txt);
    lv_obj_set_style_text_font(ib, ui_font_24(), 0);
    lv_obj_set_style_text_color(ib, lv_color_hex(badge_fg), 0);
    lv_obj_center(ib);

    lv_obj_t *tl = lv_label_create(tile);
    lv_label_set_text(tl, title);
    lv_obj_set_style_text_font(tl, ui_font_20(), 0);
    lv_obj_set_style_text_color(tl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(tl, LV_ALIGN_TOP_MID, 0, 72);

    lv_obj_t *sl = lv_label_create(tile);
    lv_label_set_text(sl, sub);
    lv_obj_set_style_text_font(sl, ui_font_16(), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(0x666E80), 0);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_MID, 0, -2);
    return tile;
}

static void build_jarvis_ui(lv_display_t *disp)
{
    lv_obj_t *scr = lv_screen_active();
    /* Soft Pearl-Lavender Tablet OS Ambient Backdrop */
    lv_obj_set_style_bg_color(scr, lv_color_hex(0xF3F5FB), 0);
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(0xF6EFFA), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr, desktop_gesture_cb, LV_EVENT_GESTURE, NULL);

    /* 1. Top OS Status Bar (1240x54 at y=10) — Tap center/handle or swipe DOWN to pull Control Center! */
    lv_obj_t *top_bar = lv_obj_create(scr);
    g_top_bar = top_bar;
    lv_obj_set_size(top_bar, 1240, 54);
    lv_obj_align(top_bar, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_bg_color(top_bar, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(top_bar, 1, 0);
    lv_obj_set_style_border_color(top_bar, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(top_bar, 20, 0);
    lv_obj_set_style_pad_hor(top_bar, 14, 0);
    lv_obj_set_style_shadow_width(top_bar, 0, 0);
    lv_obj_remove_flag(top_bar, LV_OBJ_FLAG_SCROLLABLE);

    /* Brand Avatar + OS Title */
    lv_obj_t *avatar_ring = lv_obj_create(top_bar);
    lv_obj_set_size(avatar_ring, 40, 40);
    lv_obj_align(avatar_ring, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(avatar_ring, 20, 0);
    lv_obj_set_style_bg_color(avatar_ring, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(avatar_ring, 0, 0);
    lv_obj_set_style_pad_all(avatar_ring, 2, 0);
    lv_obj_remove_flag(avatar_ring, LV_OBJ_FLAG_SCROLLABLE);
    g_brand_mascot_img = lv_image_create(avatar_ring);
    lv_image_set_src(g_brand_mascot_img, &g_img_mascot_stitch_44);
    lv_obj_set_style_radius(g_brand_mascot_img, 18, 0);
    lv_obj_set_style_clip_corner(g_brand_mascot_img, true, 0);
    lv_obj_center(g_brand_mascot_img);

    lv_obj_t *brand = lv_label_create(top_bar);
    g_brand_lbl = brand;
    lv_label_set_text(brand, "小P OS · P4-Jarvis");
    lv_obj_set_style_text_font(brand, ui_font_24(), 0);
    lv_obj_set_style_text_color(brand, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(brand, LV_ALIGN_LEFT_MID, 50, 0);

    /* Center iOS Liquid Glass Control Center Trigger Pill (Swipe UP or DOWN works anywhere on desktop) */
    lv_obj_t *cc_pill = lv_button_create(top_bar);
    lv_obj_set_size(cc_pill, 250, 36);
    lv_obj_align(cc_pill, LV_ALIGN_CENTER, -44, 0);
    lv_obj_set_style_radius(cc_pill, 18, 0);
    lv_obj_set_style_bg_color(cc_pill, lv_color_hex(0xF5F0FF), 0);
    lv_obj_set_style_border_width(cc_pill, 1, 0);
    lv_obj_set_style_border_color(cc_pill, lv_color_hex(0xDDD6FE), 0);
    lv_obj_set_style_shadow_width(cc_pill, 0, 0);
    lv_obj_add_event_cb(cc_pill, open_cc_top_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cc_lbl = lv_label_create(cc_pill);
    lv_label_set_text(cc_lbl, "▲ 上拉/下拉 iOS控制中心");
    lv_obj_set_style_text_font(cc_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(cc_lbl, lv_color_hex(0x6D28D9), 0);
    lv_obj_center(cc_lbl);

    g_clock_label = lv_label_create(top_bar);
    lv_label_set_text(g_clock_label, "已运行 00:00:00");
    lv_obj_set_style_text_font(g_clock_label, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_clock_label, lv_color_hex(0x666E80), 0);
    lv_obj_align(g_clock_label, LV_ALIGN_RIGHT_MID, -300, 0);

    g_net_pill = lv_button_create(top_bar);
    lv_obj_set_size(g_net_pill, 284, 38);
    lv_obj_align(g_net_pill, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(g_net_pill, 19, 0);
    lv_obj_set_style_bg_color(g_net_pill, lv_color_hex(0xF3F5FA), 0);
    lv_obj_set_style_border_width(g_net_pill, 2, 0);
    lv_obj_set_style_border_color(g_net_pill, lv_color_hex(0xD5DCEB), 0);
    lv_obj_set_style_shadow_width(g_net_pill, 0, 0);
    lv_obj_add_event_cb(g_net_pill, open_net_modal_cb, LV_EVENT_CLICKED, NULL);

    g_net_pill_label = lv_label_create(g_net_pill);
    lv_label_set_text(g_net_pill_label, "正在启动网络...");
    lv_obj_set_style_text_font(g_net_pill_label, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_net_pill_label, lv_color_hex(0x5D6578), 0);
    lv_obj_center(g_net_pill_label);

    /* 2A. Left Hero AI Cockpit Card (448x642 at x=20, y=74) */
    g_face_card = lv_obj_create(scr);
    lv_obj_set_size(g_face_card, 448, 642);
    lv_obj_set_pos(g_face_card, 20, 74);
    lv_obj_set_style_bg_color(g_face_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(g_face_card, 1, 0);
    lv_obj_set_style_border_color(g_face_card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(g_face_card, 26, 0);
    lv_obj_set_style_pad_all(g_face_card, 16, 0);
    lv_obj_set_style_shadow_width(g_face_card, 0, 0);
    lv_obj_remove_flag(g_face_card, LV_OBJ_FLAG_SCROLLABLE);

    /* Row 1: Engine & Target Quick Pills + Live Status Pill */
    g_home_engine_btn = lv_button_create(g_face_card);
    lv_obj_set_size(g_home_engine_btn, 134, 34);
    lv_obj_align(g_home_engine_btn, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_radius(g_home_engine_btn, 17, 0);
    lv_obj_set_style_bg_color(g_home_engine_btn, lv_color_hex(0xEEF6FF), 0);
    lv_obj_set_style_border_width(g_home_engine_btn, 2, 0);
    lv_obj_set_style_border_color(g_home_engine_btn, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_shadow_width(g_home_engine_btn, 0, 0);
    lv_obj_add_event_cb(g_home_engine_btn, ai_engine_btn_cb, LV_EVENT_CLICKED, NULL);
    g_home_engine_lbl = lv_label_create(g_home_engine_btn);
    lv_label_set_text(g_home_engine_lbl, "引擎: 小P");
    lv_obj_set_style_text_font(g_home_engine_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_home_engine_lbl, lv_color_hex(0x1D4ED8), 0);
    lv_obj_center(g_home_engine_lbl);

    g_home_target_btn = lv_button_create(g_face_card);
    lv_obj_set_size(g_home_target_btn, 128, 34);
    lv_obj_align(g_home_target_btn, LV_ALIGN_TOP_LEFT, 142, 0);
    lv_obj_set_style_radius(g_home_target_btn, 17, 0);
    lv_obj_set_style_bg_color(g_home_target_btn, lv_color_hex(0xEEF8FF), 0);
    lv_obj_set_style_border_width(g_home_target_btn, 2, 0);
    lv_obj_set_style_border_color(g_home_target_btn, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_shadow_width(g_home_target_btn, 0, 0);
    lv_obj_add_event_cb(g_home_target_btn, ai_target_btn_cb, LV_EVENT_CLICKED, NULL);
    g_home_target_lbl = lv_label_create(g_home_target_btn);
    lv_label_set_text(g_home_target_lbl, "控制: 电脑");
    lv_obj_set_style_text_font(g_home_target_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_home_target_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_center(g_home_target_lbl);

    g_status_pill = lv_obj_create(g_face_card);
    lv_obj_set_size(g_status_pill, 126, 34);
    lv_obj_align(g_status_pill, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_radius(g_status_pill, 17, 0);
    lv_obj_set_style_bg_color(g_status_pill, lv_color_hex(0xFFF0F6), 0);
    lv_obj_set_style_border_width(g_status_pill, 1, 0);
    lv_obj_set_style_border_color(g_status_pill, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_pad_all(g_status_pill, 0, 0);
    lv_obj_remove_flag(g_status_pill, LV_OBJ_FLAG_SCROLLABLE);

    g_status_label = lv_label_create(g_status_pill);
    lv_label_set_text(g_status_label, "待机就绪");
    lv_obj_set_style_text_font(g_status_label, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_status_label, lv_color_hex(0xEC3B83), 0);
    lv_obj_center(g_status_label);

    /* Row 2: Live ThorVG Lottie Vector Voice Halo + 3D Plush Hero Mascot Stage (414x248) */
    lv_obj_t *stage = lv_obj_create(g_face_card);
    lv_obj_set_size(stage, 414, 250);
    lv_obj_set_pos(stage, 0, 44);
    lv_obj_set_style_radius(stage, 24, 0);
    lv_obj_set_style_bg_color(stage, lv_color_hex(0xFAF9FE), 0);
    lv_obj_set_style_border_width(stage, 1, 0);
    lv_obj_set_style_border_color(stage, lv_color_hex(0xE8ECF5), 0);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_remove_flag(stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(stage, ai_voice_chat_cb, LV_EVENT_CLICKED, NULL);

    /* Layer 1: Live Lottie Vector Voice Halo (220x220 ARGB8888 in PSRAM) */
    lv_obj_t *halo = ui_lottie_halo_create(stage);
    if (halo) {
        lv_obj_align(halo, LV_ALIGN_CENTER, 0, -10);
    }

    /* Layer 2: 3D Plush Hero Mascot centered inside Lottie Aura */
    g_hero_mascot_img = lv_image_create(stage);
    lv_image_set_src(g_hero_mascot_img, &g_img_mascot_stitch_200);
    lv_obj_set_style_radius(g_hero_mascot_img, 96, 0);
    lv_obj_set_style_clip_corner(g_hero_mascot_img, true, 0);
    lv_obj_align(g_hero_mascot_img, LV_ALIGN_CENTER, 0, -10);

    g_hero_mascot_pill = lv_obj_create(stage);
    lv_obj_set_size(g_hero_mascot_pill, LV_SIZE_CONTENT, 30);
    lv_obj_align(g_hero_mascot_pill, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_radius(g_hero_mascot_pill, 15, 0);
    lv_obj_set_style_bg_color(g_hero_mascot_pill, lv_color_hex(0xEEF6FF), 0);
    lv_obj_set_style_border_width(g_hero_mascot_pill, 1, 0);
    lv_obj_set_style_border_color(g_hero_mascot_pill, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_pad_hor(g_hero_mascot_pill, 14, 0);
    lv_obj_set_style_pad_ver(g_hero_mascot_pill, 2, 0);
    lv_obj_remove_flag(g_hero_mascot_pill, LV_OBJ_FLAG_SCROLLABLE);

    g_hero_mascot_lbl = lv_label_create(g_hero_mascot_pill);
    lv_label_set_text(g_hero_mascot_lbl, "小P · 史迪仔模式在线");
    lv_obj_set_style_text_font(g_hero_mascot_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_hero_mascot_lbl, lv_color_hex(0x1D4ED8), 0);
    lv_obj_center(g_hero_mascot_lbl);

    /* Row 3: Premium iOS/Aima Slide-to-Enable / Tap-to-Disable Hands-Free Capsule */
    g_home_hf_btn = lv_obj_create(g_face_card);
    lv_obj_set_size(g_home_hf_btn, HF_TRACK_W, HF_TRACK_H);
    lv_obj_set_pos(g_home_hf_btn, 0, 302);
    lv_obj_set_style_radius(g_home_hf_btn, HF_TRACK_H / 2, 0);
    lv_obj_set_style_bg_color(g_home_hf_btn, lv_color_hex(0xF3F5FB), 0);
    lv_obj_set_style_border_width(g_home_hf_btn, 2, 0);
    lv_obj_set_style_border_color(g_home_hf_btn, lv_color_hex(0xDDD6FE), 0);
    lv_obj_set_style_shadow_width(g_home_hf_btn, 0, 0);
    lv_obj_set_style_pad_all(g_home_hf_btn, 0, 0);
    lv_obj_set_style_clip_corner(g_home_hf_btn, true, 0);
    lv_obj_remove_flag(g_home_hf_btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_home_hf_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_home_hf_btn, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(g_home_hf_btn, home_hf_slider_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_home_hf_btn, home_hf_slider_event_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_home_hf_btn, home_hf_slider_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(g_home_hf_btn, home_hf_slider_event_cb, LV_EVENT_PRESS_LOST, NULL);

    /* Dynamic glow progress track behind the sliding knob */
    g_home_hf_fill = lv_obj_create(g_home_hf_btn);
    lv_obj_set_size(g_home_hf_fill, HF_KNOB_SZ + HF_PAD, HF_TRACK_H - 2);
    lv_obj_set_pos(g_home_hf_fill, 0, 0);
    lv_obj_set_style_radius(g_home_hf_fill, (HF_TRACK_H - 2) / 2, 0);
    lv_obj_set_style_bg_color(g_home_hf_fill, lv_color_hex(0xEDE9FE), 0);
    lv_obj_set_style_bg_opa(g_home_hf_fill, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_home_hf_fill, 0, 0);
    lv_obj_remove_flag(g_home_hf_fill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_home_hf_fill, LV_OBJ_FLAG_SCROLLABLE);

    g_home_hf_lbl = lv_label_create(g_home_hf_btn);
    lv_label_set_text(g_home_hf_lbl, "右滑开启免按键声控  >>>");
    lv_obj_set_style_text_font(g_home_hf_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_home_hf_lbl, lv_color_hex(0x4C1D95), 0);
    lv_obj_align(g_home_hf_lbl, LV_ALIGN_CENTER, 20, 0);
    lv_obj_remove_flag(g_home_hf_lbl, LV_OBJ_FLAG_CLICKABLE);

    g_home_hf_knob = lv_obj_create(g_home_hf_btn);
    lv_obj_set_size(g_home_hf_knob, HF_KNOB_SZ, HF_KNOB_SZ);
    lv_obj_set_pos(g_home_hf_knob, HF_PAD, (HF_TRACK_H - HF_KNOB_SZ) / 2);
    lv_obj_set_style_radius(g_home_hf_knob, HF_KNOB_SZ / 2, 0);
    lv_obj_set_style_bg_color(g_home_hf_knob, lv_color_hex(0x6D28D9), 0);
    lv_obj_set_style_border_width(g_home_hf_knob, 2, 0);
    lv_obj_set_style_border_color(g_home_hf_knob, lv_color_hex(0xFFFFFF), 0);
    lv_obj_remove_flag(g_home_hf_knob, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_home_hf_knob, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *k_txt = lv_label_create(g_home_hf_knob);
    lv_label_set_text(k_txt, "声");
    lv_obj_set_style_text_font(k_txt, ui_font_20(), 0);
    lv_obj_set_style_text_color(k_txt, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(k_txt);

    /* Row 4: Primary Voice & Vision Action Pills */
    lv_obj_t *act3 = lv_obj_create(g_face_card);
    lv_obj_set_size(act3, 414, 52);
    lv_obj_set_pos(act3, 0, 364);
    lv_obj_set_style_bg_opa(act3, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(act3, 0, 0);
    lv_obj_set_style_pad_all(act3, 0, 0);
    lv_obj_set_flex_flow(act3, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(act3, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(act3, LV_OBJ_FLAG_SCROLLABLE);

    g_home_vchat_btn = lv_button_create(act3);
    lv_obj_set_size(g_home_vchat_btn, 134, 48);
    lv_obj_set_style_radius(g_home_vchat_btn, 24, 0);
    lv_obj_set_style_bg_color(g_home_vchat_btn, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(g_home_vchat_btn, 0, 0);
    lv_obj_set_style_shadow_width(g_home_vchat_btn, 0, 0);
    lv_obj_add_event_cb(g_home_vchat_btn, ai_voice_chat_cb, LV_EVENT_CLICKED, NULL);
    g_home_vchat_lbl = lv_label_create(g_home_vchat_btn);
    lv_label_set_text(g_home_vchat_lbl, "语音对话");
    lv_obj_set_style_text_font(g_home_vchat_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_home_vchat_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(g_home_vchat_lbl);

    create_aima_chip_btn(act3, "拍图识物", 128, 48, 0xEDFBF2, 0x22C55E, 0x14804A, ai_see_describe_cb, NULL);

    g_home_vsee_btn = lv_button_create(act3);
    lv_obj_set_size(g_home_vsee_btn, 138, 48);
    lv_obj_set_style_radius(g_home_vsee_btn, 24, 0);
    lv_obj_set_style_bg_color(g_home_vsee_btn, lv_color_hex(0xF4F0FF), 0);
    lv_obj_set_style_border_width(g_home_vsee_btn, 2, 0);
    lv_obj_set_style_border_color(g_home_vsee_btn, lv_color_hex(0xA855F7), 0);
    lv_obj_set_style_shadow_width(g_home_vsee_btn, 0, 0);
    lv_obj_add_event_cb(g_home_vsee_btn, ai_voice_see_cb, LV_EVENT_CLICKED, NULL);
    g_home_vsee_lbl = lv_label_create(g_home_vsee_btn);
    lv_label_set_text(g_home_vsee_lbl, "语音+识图");
    lv_obj_set_style_text_font(g_home_vsee_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_home_vsee_lbl, lv_color_hex(0x6D28D9), 0);
    lv_obj_center(g_home_vsee_lbl);

    /* Row 5: Live Telemetry Strip (PSRAM Bar + Chip Temp + Real FPS + Web URL) */
    lv_obj_t *loc_card = lv_obj_create(g_face_card);
    lv_obj_set_size(loc_card, 414, 184);
    lv_obj_set_pos(loc_card, 0, 426);
    lv_obj_set_style_radius(loc_card, 20, 0);
    lv_obj_set_style_bg_color(loc_card, lv_color_hex(0xF7F8FC), 0);
    lv_obj_set_style_border_width(loc_card, 1, 0);
    lv_obj_set_style_border_color(loc_card, lv_color_hex(0xE8ECF5), 0);
    lv_obj_set_style_pad_all(loc_card, 14, 0);
    lv_obj_remove_flag(loc_card, LV_OBJ_FLAG_SCROLLABLE);

    g_hero_mem_lbl = lv_label_create(loc_card);
    lv_label_set_text(g_hero_mem_lbl, "32.0");
    lv_obj_set_style_text_font(g_hero_mem_lbl, ui_font_28(), 0);
    lv_obj_set_style_text_color(g_hero_mem_lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_pos(g_hero_mem_lbl, 0, 0);

    lv_obj_t *mem_unit = lv_label_create(loc_card);
    lv_label_set_text(mem_unit, "MB PSRAM");
    lv_obj_set_style_text_font(mem_unit, ui_font_16(), 0);
    lv_obj_set_style_text_color(mem_unit, lv_color_hex(0x666E80), 0);
    lv_obj_set_pos(mem_unit, 70, 10);

    g_hero_eng_meta = lv_label_create(loc_card);
    lv_label_set_text(g_hero_eng_meta, "当前引擎 · 小P 7B");
    lv_obj_set_style_text_font(g_hero_eng_meta, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_hero_eng_meta, lv_color_hex(0x6D28D9), 0);
    lv_obj_align(g_hero_eng_meta, LV_ALIGN_TOP_RIGHT, 0, 8);

    lv_obj_t *bar_bg = lv_obj_create(loc_card);
    lv_obj_set_size(bar_bg, 384, 8);
    lv_obj_set_pos(bar_bg, 0, 42);
    lv_obj_set_style_radius(bar_bg, 4, 0);
    lv_obj_set_style_bg_color(bar_bg, lv_color_hex(0xE5EAF4), 0);
    lv_obj_set_style_border_width(bar_bg, 0, 0);
    lv_obj_set_style_pad_all(bar_bg, 0, 0);
    lv_obj_remove_flag(bar_bg, LV_OBJ_FLAG_SCROLLABLE);

    g_hero_health_bar = lv_obj_create(bar_bg);
    lv_obj_set_size(g_hero_health_bar, 230, 8);
    lv_obj_set_style_radius(g_hero_health_bar, 4, 0);
    lv_obj_set_style_bg_color(g_hero_health_bar, lv_color_hex(0x34C759), 0);
    lv_obj_set_style_border_width(g_hero_health_bar, 0, 0);
    lv_obj_align(g_hero_health_bar, LV_ALIGN_LEFT_MID, 0, 0);

    g_web_url_label = lv_label_create(loc_card);
    lv_label_set_text(g_web_url_label, "点击【网络配网】连接 Wi-Fi 6 或网线");
    lv_obj_set_style_text_font(g_web_url_label, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_web_url_label, lv_color_hex(0x666E80), 0);
    lv_obj_set_pos(g_web_url_label, 0, 62);

    g_psram_label = lv_label_create(loc_card);
    lv_label_set_text(g_psram_label, "正在读取芯片温度 / 帧率 / USB...");
    lv_obj_set_style_text_font(g_psram_label, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_psram_label, lv_color_hex(0x5D6578), 0);
    lv_obj_set_pos(g_psram_label, 0, 90);

    /* Quick 4-Mood Switcher Pills inside Telemetry Strip */
    lv_obj_t *mode_row = lv_obj_create(loc_card);
    lv_obj_set_size(mode_row, 384, 38);
    lv_obj_align(mode_row, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(mode_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(mode_row, 0, 0);
    lv_obj_set_style_pad_all(mode_row, 0, 0);
    lv_obj_set_flex_flow(mode_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mode_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(mode_row, LV_OBJ_FLAG_SCROLLABLE);

    create_aima_chip_btn(mode_row, "待机", 90, 34, 0xFFFFFF, 0xDCE2EF, 0x1B1F2E, mode_btn_cb, (void *)(uintptr_t)JARVIS_IDLE);
    create_aima_chip_btn(mode_row, "聆听", 90, 34, 0xEDFBF2, 0x86EFAC, 0x14804A, mode_btn_cb, (void *)(uintptr_t)JARVIS_LISTEN);
    create_aima_chip_btn(mode_row, "思考", 90, 34, 0xF4F0FF, 0xC4B5FD, 0x6D28D9, mode_btn_cb, (void *)(uintptr_t)JARVIS_THINK);
    create_aima_chip_btn(mode_row, "视觉", 90, 34, 0xFFF7ED, 0xFCD34D, 0xB45309, mode_btn_cb, (void *)(uintptr_t)JARVIS_VISION);

    /* 2B. Right Tablet OS Workspace (776x642 at x=484, y=74):
     *     Top: 4x2 Multi-App Desktop Launcher Grid (8 Standalone Apps!)
     *     Bottom: Live Multimodal AI Activity & Conversation Widget */
    lv_obj_t *os_desk = lv_obj_create(scr);
    g_os_desk = os_desk;
    lv_obj_set_size(os_desk, 776, 642);
    lv_obj_set_pos(os_desk, 484, 74);
    lv_obj_set_style_bg_color(os_desk, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(os_desk, 1, 0);
    lv_obj_set_style_border_color(os_desk, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(os_desk, 26, 0);
    lv_obj_set_style_pad_all(os_desk, 18, 0);
    lv_obj_set_style_shadow_width(os_desk, 0, 0);
    lv_obj_remove_flag(os_desk, LV_OBJ_FLAG_SCROLLABLE);

    /* Section Title Row */
    lv_obj_t *dhdr = lv_obj_create(os_desk);
    lv_obj_set_size(dhdr, 738, 36);
    lv_obj_align(dhdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(dhdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(dhdr, 0, 0);
    lv_obj_set_style_pad_all(dhdr, 0, 0);
    lv_obj_remove_flag(dhdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *dtitle = lv_label_create(dhdr);
    g_desk_title_lbl = dtitle;
    lv_label_set_text(dtitle, "桌面应用启动台");
    lv_obj_set_style_text_font(dtitle, ui_font_24(), 0);
    lv_obj_set_style_text_color(dtitle, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(dtitle, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *net_quick = create_aima_chip_btn(dhdr, "网络配网", 122, 34, 0xECFEFF, 0x67E8F9, 0x0E7490, open_net_modal_cb, NULL);
    lv_obj_align(net_quick, LV_ALIGN_RIGHT_MID, -278, 0);

    lv_obj_t *aud_quick = create_aima_chip_btn(dhdr, "声卡调试", 122, 34, 0xF8FAFC, 0xCBD5E1, 0x475569, open_audio_modal_cb, NULL);
    lv_obj_align(aud_quick, LV_ALIGN_RIGHT_MID, -148, 0);

    lv_obj_t *cc_quick = create_aima_chip_btn(dhdr, "iOS控制中心", 138, 34, 0xFFF0F6, 0xF9A8D4, 0xBE185D, open_cc_bot_cb, NULL);
    lv_obj_align(cc_quick, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 4x2 Multi-App Icon Grid (738x320 at y=44) — Music replaced with AIDA64 PC Sub-Screen & Stream Deck! */
    lv_obj_t *app_grid = lv_obj_create(os_desk);
    lv_obj_set_size(app_grid, 738, 320);
    lv_obj_align(app_grid, LV_ALIGN_TOP_MID, 0, 44);
    lv_obj_set_style_bg_opa(app_grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(app_grid, 0, 0);
    lv_obj_set_style_pad_all(app_grid, 0, 0);
    lv_obj_remove_flag(app_grid, LV_OBJ_FLAG_SCROLLABLE);

    /* Row 1: AI 智脑, 人脸视觉, 电脑副屏 (AIDA64), 场景流台 (Stream Deck) */
    lv_obj_t *t0 = create_os_app_tile(app_grid, "AI",   "AI 智脑",  "多模态对话/键盘",  0xF4F0FF, 0x6D28D9, 0xDDD6FE, open_ai_modal_cb);
    lv_obj_t *t1 = create_os_app_tile(app_grid, "视",   "人脸视觉", "OV5647 + ESP-WHO", 0xFFF7ED, 0xB45309, 0xFDE0B2, open_vision_modal_cb);
    lv_obj_t *t2 = create_os_app_tile(app_grid, "屏",   "电脑副屏", "AIDA64 RTX 遥测",  0xE0F2FE, 0x0284C7, 0x7DD3FC, open_pc_dash_cb);
    lv_obj_t *t3 = create_os_app_tile(app_grid, "流",   "场景流台", "4端联动/哨兵记忆", 0xEEF2FF, 0x4338CA, 0xC7D2FE, open_scenes_cb);
    lv_obj_set_pos(t0,   0, 0);
    lv_obj_set_pos(t1, 188, 0);
    lv_obj_set_pos(t2, 376, 0);
    lv_obj_set_pos(t3, 564, 0);

    /* Row 2: 跨端遥控, 射频雷达, 离线语音, 系统智控 */
    lv_obj_t *t4 = create_os_app_tile(app_grid, "控",   "跨端遥控", "电脑 & 华为平板",  0xEEF8FF, 0x0369A1, 0xBAE6FD, open_remote_app_cb);
    lv_obj_t *t5 = create_os_app_tile(app_grid, "频",   "射频雷达", "Wi-Fi 6/BLE/4G",   0xEDFBF2, 0x14804A, 0xBBF7D0, open_rf_modal_cb);
    lv_obj_t *t6 = create_os_app_tile(app_grid, "语",   "离线语音", "WakeNet9/MultiNet",0xFEF2F2, 0xDC2626, 0xFECACA, open_sr_app_cb);
    lv_obj_t *t7 = create_os_app_tile(app_grid, "系",   "系统智控", "遥测/MCP/PPA引擎", 0xF1F5F9, 0x334155, 0xCBD5E1, open_sys_app_cb);
    lv_obj_set_pos(t4,   0, 166);
    lv_obj_set_pos(t5, 188, 166);
    lv_obj_set_pos(t6, 376, 166);
    lv_obj_set_pos(t7, 564, 166);

    /* Live AI Conversation & Real-Time Agent Activity Widget (738x188 at y=374) */
    g_home_chat_box = lv_obj_create(os_desk);
    lv_obj_set_size(g_home_chat_box, 738, 188);
    lv_obj_align(g_home_chat_box, LV_ALIGN_TOP_MID, 0, 374);
    lv_obj_set_style_radius(g_home_chat_box, 20, 0);
    lv_obj_set_style_bg_color(g_home_chat_box, lv_color_hex(0xF7F8FC), 0);
    lv_obj_set_style_border_width(g_home_chat_box, 1, 0);
    lv_obj_set_style_border_color(g_home_chat_box, lv_color_hex(0xECEFF6), 0);
    lv_obj_set_style_pad_all(g_home_chat_box, 10, 0);
    lv_obj_set_style_pad_row(g_home_chat_box, 8, 0);
    lv_obj_set_flex_flow(g_home_chat_box, LV_FLEX_FLOW_COLUMN);

    /* User Prompt Rose Bubble */
    lv_obj_t *you_card = lv_obj_create(g_home_chat_box);
    lv_obj_set_width(you_card, 710);
    lv_obj_set_height(you_card, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(you_card, 14, 0);
    lv_obj_set_style_bg_color(you_card, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_border_width(you_card, 0, 0);
    lv_obj_set_style_pad_hor(you_card, 14, 0);
    lv_obj_set_style_pad_ver(you_card, 6, 0);
    lv_obj_remove_flag(you_card, LV_OBJ_FLAG_SCROLLABLE);

    g_home_you_lbl = lv_label_create(you_card);
    lv_obj_set_width(g_home_you_lbl, 680);
    lv_label_set_long_mode(g_home_you_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_home_you_lbl, "喊「你好小智」或点左侧玩偶，随时语音对话与跨端操控！");
    lv_obj_set_style_text_font(g_home_you_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_home_you_lbl, lv_color_hex(0xFFFFFF), 0);

    /* Real-Time Agent Activity Banner (lights up while agent works: "正在打开淘宝中...", etc.) */
    g_home_stage_pill = lv_obj_create(g_home_chat_box);
    lv_obj_set_width(g_home_stage_pill, 710);
    lv_obj_set_height(g_home_stage_pill, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(g_home_stage_pill, 14, 0);
    lv_obj_set_style_bg_color(g_home_stage_pill, lv_color_hex(0xF5F0FF), 0);
    lv_obj_set_style_border_width(g_home_stage_pill, 2, 0);
    lv_obj_set_style_border_color(g_home_stage_pill, lv_color_hex(0xC4B5FD), 0);
    lv_obj_set_style_pad_hor(g_home_stage_pill, 14, 0);
    lv_obj_set_style_pad_ver(g_home_stage_pill, 6, 0);
    lv_obj_remove_flag(g_home_stage_pill, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_home_stage_pill, LV_OBJ_FLAG_HIDDEN);

    g_home_stage_lbl = lv_label_create(g_home_stage_pill);
    lv_obj_set_width(g_home_stage_lbl, 678);
    lv_label_set_long_mode(g_home_stage_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_home_stage_lbl, "智能体工作中 · 就绪");
    lv_obj_set_style_text_font(g_home_stage_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_home_stage_lbl, lv_color_hex(0x6D28D9), 0);

    /* AI Live Reply Bubble */
    lv_obj_t *rep_card = lv_obj_create(g_home_chat_box);
    lv_obj_set_width(rep_card, 710);
    lv_obj_set_height(rep_card, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(rep_card, 14, 0);
    lv_obj_set_style_bg_color(rep_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(rep_card, 1, 0);
    lv_obj_set_style_border_color(rep_card, lv_color_hex(0xE6EAF3), 0);
    lv_obj_set_style_pad_hor(rep_card, 14, 0);
    lv_obj_set_style_pad_ver(rep_card, 8, 0);
    lv_obj_set_style_pad_row(rep_card, 4, 0);
    lv_obj_set_flex_flow(rep_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(rep_card, LV_OBJ_FLAG_SCROLLABLE);

    g_home_ai_meta = lv_label_create(rep_card);
    lv_label_set_text(g_home_ai_meta, "小P OS · 矢量字体 + Lottie 光环 + 多 App 桌面已就绪");
    lv_obj_set_style_text_font(g_home_ai_meta, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_home_ai_meta, lv_color_hex(0x9B5CF6), 0);

    g_home_reply_lbl = lv_label_create(rep_card);
    lv_obj_set_width(g_home_reply_lbl, 680);
    lv_label_set_long_mode(g_home_reply_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_home_reply_lbl, "你好！在桌面向上滑或向下滑可呼出 iOS 液态玻璃控制中心，点击上方图标可进入电脑副屏、场景流台、视觉与跨端智控。");
    lv_obj_set_style_text_font(g_home_reply_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(g_home_reply_lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_text_line_space(g_home_reply_lbl, 4, 0);

    /* Bottom 5 Quick Ask Chips inside OS Workspace */
    lv_obj_t *chips = lv_obj_create(os_desk);
    lv_obj_set_size(chips, 738, 38);
    lv_obj_align(chips, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(chips, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(chips, 0, 0);
    lv_obj_set_style_pad_all(chips, 0, 0);
    lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chips, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(chips, LV_OBJ_FLAG_SCROLLABLE);

    create_aima_chip_btn(chips, "今日简报",   140, 36, 0xFFFFFF, 0xE4E8F2, 0x5D6578, home_quick_ask_cb, (void *)"帮我播报今天的天气，顺便提醒我今天的重点安排");
    create_aima_chip_btn(chips, "查今日天气", 140, 36, 0xFFFFFF, 0xE4E8F2, 0x5D6578, home_quick_ask_cb, (void *)"今天天气怎么样？需要穿什么衣服？");
    create_aima_chip_btn(chips, "看电脑屏幕", 140, 36, 0xFFFFFF, 0xE4E8F2, 0x5D6578, home_quick_ask_cb, (void *)"帮我看看我现在电脑屏幕上显示的是什么内容？");
    create_aima_chip_btn(chips, "点评我桌面", 140, 36, 0xFFFFFF, 0xE4E8F2, 0x5D6578, ai_quick_chip_cb, (void *)(intptr_t)2);
    create_aima_chip_btn(chips, "打个招呼",   134, 36, 0xFFFFFF, 0xE4E8F2, 0x5D6578, ai_quick_chip_cb, (void *)(intptr_t)3);

    /* 3. Bottom Floating Tablet OS Dock (1240x62 at y=724) + iOS Bottom Home Grab Bar */
    lv_obj_t *ctrl_bar = lv_obj_create(scr);
    g_ctrl_bar = ctrl_bar;
    lv_obj_set_size(ctrl_bar, 1240, 62);
    lv_obj_align(ctrl_bar, LV_ALIGN_BOTTOM_MID, 0, -14);
    lv_obj_set_style_bg_color(ctrl_bar, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(ctrl_bar, 1, 0);
    lv_obj_set_style_border_color(ctrl_bar, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(ctrl_bar, 22, 0);
    lv_obj_set_style_pad_hor(ctrl_bar, 16, 0);
    lv_obj_set_style_pad_ver(ctrl_bar, 4, 0);
    lv_obj_set_style_shadow_width(ctrl_bar, 0, 0);
    lv_obj_remove_flag(ctrl_bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *btn_row = lv_obj_create(ctrl_bar);
    lv_obj_set_size(btn_row, 896, 52);
    lv_obj_align(btn_row, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_opa(btn_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(btn_row, 0, 0);
    lv_obj_set_style_pad_all(btn_row, 0, 0);
    lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(btn_row, LV_OBJ_FLAG_SCROLLABLE);

    create_aima_chip_btn(btn_row, "▲控制中心", 122, 44, 0xEC3B83, 0xEC3B83, 0xFFFFFF, open_cc_bot_cb, NULL);
    create_aima_chip_btn(btn_row, "电脑副屏",  118, 44, 0xE0F2FE, 0x7DD3FC, 0x0369A1, open_pc_dash_cb, NULL);
    create_aima_chip_btn(btn_row, "场景流台",  118, 44, 0xEEF2FF, 0x818CF8, 0x3730A3, open_scenes_cb, NULL);
    create_aima_chip_btn(btn_row, "AI 智脑",   118, 44, 0xF4F0FF, 0xC4B5FD, 0x6D28D9, open_ai_modal_cb, NULL);
    create_aima_chip_btn(btn_row, "人脸视觉",  118, 44, 0xFFF7ED, 0xFCD34D, 0xB45309, open_vision_modal_cb, NULL);
    create_aima_chip_btn(btn_row, "射频雷达",  118, 44, 0xEDFBF2, 0x86EFAC, 0x14804A, open_rf_modal_cb, NULL);
    create_aima_chip_btn(btn_row, "跨端遥控",  118, 44, 0xEEF8FF, 0x93C5FD, 0x0369A1, open_remote_app_cb, NULL);

    /* Sleek iOS Bottom Home Indicator Grab Bar (Tap or Swipe UP to summon Liquid Glass Control Center) */
    lv_obj_t *ios_grab_zone = lv_obj_create(scr);
    lv_obj_set_size(ios_grab_zone, 320, 14);
    lv_obj_align(ios_grab_zone, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(ios_grab_zone, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(ios_grab_zone, 0, 0);
    lv_obj_set_style_pad_all(ios_grab_zone, 0, 0);
    lv_obj_remove_flag(ios_grab_zone, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ios_grab_zone, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ios_grab_zone, open_cc_bot_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ios_grab_pill = lv_obj_create(ios_grab_zone);
    lv_obj_set_size(ios_grab_pill, 188, 5);
    lv_obj_align(ios_grab_pill, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_style_radius(ios_grab_pill, 3, 0);
    lv_obj_set_style_bg_color(ios_grab_pill, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_bg_opa(ios_grab_pill, LV_OPA_80, 0);
    lv_obj_set_style_border_width(ios_grab_pill, 0, 0);
    lv_obj_remove_flag(ios_grab_pill, LV_OBJ_FLAG_CLICKABLE);

    /* Right-side Quick Brightness Slider */
    lv_obj_t *bright_box = lv_obj_create(ctrl_bar);
    lv_obj_set_size(bright_box, 294, 52);
    lv_obj_align(bright_box, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_opa(bright_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bright_box, 0, 0);
    lv_obj_set_style_pad_all(bright_box, 2, 0);
    lv_obj_remove_flag(bright_box, LV_OBJ_FLAG_SCROLLABLE);

    g_bright_label = lv_label_create(bright_box);
    lv_label_set_text(g_bright_label, "屏幕亮度: 60%");
    lv_obj_set_style_text_font(g_bright_label, ui_font_16(), 0);
    lv_obj_set_style_text_color(g_bright_label, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(g_bright_label, LV_ALIGN_TOP_MID, 0, 0);

    g_bright_slider = lv_slider_create(bright_box);
    lv_obj_set_size(g_bright_slider, 248, 14);
    lv_slider_set_range(g_bright_slider, 15, 100);
    lv_slider_set_value(g_bright_slider, 60, LV_ANIM_OFF);
    lv_obj_align(g_bright_slider, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_style_bg_color(g_bright_slider, lv_color_hex(0xE6EAF3), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_bright_slider, lv_color_hex(0xEC3B83), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(g_bright_slider, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
    lv_obj_set_style_border_width(g_bright_slider, 2, LV_PART_KNOB);
    lv_obj_set_style_border_color(g_bright_slider, lv_color_hex(0xEC3B83), LV_PART_KNOB);
    lv_obj_add_event_cb(g_bright_slider, brightness_slider_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* 4. Hidden App Modals + Pull-Down Control Center Overlay + Swipe-Right Back */
    build_net_modal(scr);
    build_dpp_modal(scr);
    build_audio_modal(scr);
    build_vision_modal(scr);
    build_ai_modal(scr);
    build_rf_modal(scr);

    lv_obj_t *swipe_modals[5] = { g_net_modal, g_audio_modal, g_vision_modal, g_ai_modal, g_rf_modal };
    for (int i = 0; i < 5; i++) {
        if (swipe_modals[i]) {
            lv_obj_add_event_cb(swipe_modals[i], main_modal_swipe_cb, LV_EVENT_GESTURE, swipe_modals[i]);
        }
    }

    ui_tablet_os_cb_t os_cbs = {
        .get_brightness    = web_get_brightness_cb,
        .set_brightness    = os_set_brightness_direct,
        .open_dpp_qr       = os_open_dpp_direct,
        .close_all_modals  = close_all_main_modals_instant,
        .capture_photo_ask = os_capture_photo_direct,
        .apply_dark_theme  = os_apply_dark_theme,
        .open_wifi_app     = os_open_wifi_direct,
        .open_vision_app   = os_open_vision_direct,
        .open_rf_app       = os_open_rf_direct,
        .open_pc_dash      = os_open_pc_dash_direct,
        .open_scenes_app   = os_open_scenes_direct,
        .start_voice_chat  = os_start_voice_direct,
    };
    ui_tablet_os_build(scr, &os_cbs);
    ui_proactive_build(scr, close_all_including_os);

    /* 5. Register USB Mouse pointer input device + crisp arrow cursor */
    init_cursor_bitmap();
    g_mouse_cursor = lv_image_create(lv_layer_sys());
    lv_image_set_src(g_mouse_cursor, &g_cursor_dsc);
    lv_obj_add_flag(g_mouse_cursor, LV_OBJ_FLAG_HIDDEN);

    g_mouse_indev = lv_indev_create();
    lv_indev_set_type(g_mouse_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_disp(g_mouse_indev, disp);
    lv_indev_set_read_cb(g_mouse_indev, usb_mouse_read_cb);
    lv_indev_set_cursor(g_mouse_indev, g_mouse_cursor);
    lv_timer_t *mouse_tmr = lv_indev_get_read_timer(g_mouse_indev);
    if (mouse_tmr) {
        lv_timer_set_period(mouse_tmr, 12);
    }

    /* Ultra-snappy 83Hz capacitive touch polling */
    lv_indev_t *touch_indev = g_touch_indev ? g_touch_indev : bsp_display_get_input_dev();
    if (touch_indev) {
        lv_timer_t *tp_tmr = lv_indev_get_read_timer(touch_indev);
        if (tp_tmr) {
            lv_timer_set_period(tp_tmr, 12);
        }
    }

    apply_jarvis_state(JARVIS_IDLE, true);
    lv_timer_create(ui_tick_timer_cb, 50, NULL);
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== P4-Jarvis v0.5 (Stage 5: Multimodal AI Brain - Vision + Voice + TTS) ===");

    /* Quick I2C hardware check */
    bsp_i2c_init();
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();
    ESP_LOGI(TAG, "Scanning I2C bus (SDA=GPIO7, SCL=GPIO8)...");
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        if (i2c_master_probe(i2c_bus, addr, 50) == ESP_OK) {
            ESP_LOGI(TAG, "  -> Found I2C device at 0x%02X", addr);
        }
    }

    /* 1. Bring up 10.1" MIPI-DSI Display & GT9271 Touch on Core 1
     *    Exact inverse of ESP_LV_ADAPTER_ROTATE_90 (phy_x=799-lv_y, phy_y=lv_x):
     *    mirror_x=1 (x'=800-phy_x), mirror_y=0, swap_xy=1 -> out_x=phy_y, out_y=800-phy_x
     */
    bsp_display_cfg_t disp_cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_90,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
        .touch_flags = {
            .swap_xy = 1,
            .mirror_x = 1,
            .mirror_y = 0,
        },
    };
    disp_cfg.lv_adapter_cfg.task_core_id = 1;
    disp_cfg.lv_adapter_cfg.stack_in_psram = true;
    disp_cfg.lv_adapter_cfg.task_stack_size = 32 * 1024;

    /* Allocate LVGL partial draw buffer in 200MHz Hexa-PSRAM (frees 128KB internal DMA SRAM!) */
    ESP_ERROR_CHECK(esp_lv_adapter_init(&disp_cfg.lv_adapter_cfg));
    ESP_ERROR_CHECK(bsp_display_brightness_init());

    esp_lcd_panel_handle_t lcd_panel = NULL;
    esp_lcd_panel_io_handle_t lcd_io = NULL;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &lcd_panel, &lcd_io));
    screen_mirror_set_panel(lcd_panel);

    esp_lv_adapter_display_config_t lv_disp_cfg = {
        .panel = lcd_panel,
        .panel_io = lcd_io,
        .profile = {
            .interface = ESP_LV_ADAPTER_PANEL_IF_MIPI_DSI,
            .rotation = disp_cfg.rotation,
            .hor_res = BSP_LCD_H_RES,
            .ver_res = BSP_LCD_V_RES,
            .buffer_height = 44,
            .use_psram = false,
            .enable_ppa_accel = false,
            .require_double_buffer = false,
        },
        .tear_avoid_mode = disp_cfg.tear_avoid_mode,
    };
    lv_display_t *disp = esp_lv_adapter_register_display(&lv_disp_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "Display init failed! Check DSI cable & 5V power.");
        return;
    }
    esp_lcd_touch_handle_t tp_handle = NULL;
    if (bsp_touch_new(&disp_cfg, &tp_handle) == ESP_OK && tp_handle) {
        const esp_lv_adapter_touch_config_t touch_cfg = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(disp, tp_handle);
        g_touch_indev = esp_lv_adapter_register_touch(&touch_cfg);
    } else {
        ESP_LOGW(TAG, "GT9271 touch init warning (USB mouse/remote mirror still active)");
    }
    ESP_ERROR_CHECK(esp_lv_adapter_start());
    g_main_disp = disp;
#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
    esp_lv_adapter_fps_stats_enable(disp, true);
#endif

    /* Initialize ESP32-P4 onboard silicon temperature sensor (-10C .. 80C) */
    temperature_sensor_config_t tcfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&tcfg, &g_tsens) == ESP_OK) {
        temperature_sensor_enable(g_tsens);
    }

    bsp_display_brightness_set(g_brightness);

    int32_t scr_w = (int32_t)lv_display_get_horizontal_resolution(disp);
    int32_t scr_h = (int32_t)lv_display_get_vertical_resolution(disp);

    /* Load TinyTTF Vector Chinese Font (/spiffs/zh.ttf) into 32MB PSRAM BEFORE building UI */
    ui_fonts_init();

    if (bsp_display_lock(UINT32_MAX) == ESP_OK) {
        build_jarvis_ui(disp);
        bsp_display_unlock();
    }

    ESP_LOGI(TAG, "P4-Jarvis v0.5 UI Ready! Resolution: %ldx%ld", (long)scr_w, (long)scr_h);

    /* 2. Start Stage 3 Full-Duplex ES8311 + ESP-SR (NS/VAD/AGC/AEC/WakeNet9/MultiNet7) on Core 0 */
    offline_sr_hw_cb_t osr_cbs = {
        .get_brightness = web_get_brightness_cb,
        .set_brightness = web_set_brightness_cb,
        .open_dpp_qr    = osr_open_dpp_cb,
        .set_standby    = os_req_standby_cb,
        .set_dark_mode  = os_req_dark_cb,
    };
    offline_sr_set_hw_callbacks(&osr_cbs);
    sys_profiler_init(); /* Record boot/crash/WDT blackbox on internal SRAM stack */
    offline_sr_init(); /* Mount 'model' Flash partition (WakeNet9 + MultiNet7) on internal SRAM stack */
    audio_engine_start();

    /* 3. Start Stage 4 OV5647 MIPI-CSI + Hardware ISP + Hardware JPEG Camera Engine + ESP-WHO Face AI */
    camera_engine_start();
    face_who_start();
    screen_mirror_start();

    /* 4. Start USB 2.0 Host + CH334 Hub + HID Mouse/Keyboard + MSC Hard Drive
     *    (Onboard TF Card on SDMMC Slot 0 is mounted inside net_worker_task AFTER ESP32-C6 Wi-Fi 6
     *     SDIO Slot 1 initializes, so a missing/busy TF card can NEVER block Wi-Fi 6!) */
    usb_hid_input_start(scr_w, scr_h);
    usb_msc_storage_start();
    rf_radar_start();

    ESP_LOGI(TAG, "Before net_manager: IRAM free=%uKB (max=%uKB) PSRAM free=%uKB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));

    /* 5. Start Dual-Link Network (RJ45 Ethernet + ESP32-C6 Wi-Fi 6 + SNTP) on Core 0 */
    ESP_ERROR_CHECK(net_manager_start());

    /* 6. Start Stage 5 Multimodal AI Brain + Jarvis Proactive OS Worker */
    ai_brain_start();
    proactive_ui_cb_t pro_cbs = {
        .set_standby       = os_req_standby_cb,
        .open_pc_dashboard = os_req_pc_dash_cb,
    };
    proactive_os_start(&pro_cbs);

    /* 7. Start Embedded Local Web Control Portal on port 80 */
    web_portal_callbacks_t web_cbs = {
        .get_mode = web_get_mode_cb,
        .get_brightness = web_get_brightness_cb,
        .on_set_mode = web_set_mode_cb,
        .on_set_brightness = web_set_brightness_cb,
        .on_set_message = web_set_message_cb,
        .on_set_standby = os_req_standby_cb,
        .on_set_dark_mode = os_req_dark_cb,
    };
    web_portal_start(&web_cbs);

    ESP_LOGI(TAG, "=== ALL SUBSYSTEMS ONLINE! IRAM free=%uKB (max=%uKB) PSRAM free=%uKB ===",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
