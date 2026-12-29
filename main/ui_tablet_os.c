#include "ui_tablet_os.h"
#include "ui_theme.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "ai_brain.h"
#include "audio_engine.h"
#include "camera_engine.h"
#include "offline_sr.h"
#include "face_who.h"
#include "mcp_server.h"
#include "net_manager.h"
#include "proactive_os.h"
#include "rf_radar.h"
#include "sys_profiler.h"
#include "usb_hid_input.h"
#include "usb_msc_storage.h"
#include "sd_storage.h"

static ui_tablet_os_cb_t s_cb = {0};

/* iOS 18 Liquid Glass 2-Page Control Center */
static lv_obj_t *s_cc_overlay    = NULL;
static lv_obj_t *s_cc_body       = NULL;
static lv_obj_t *s_cc_page_main  = NULL;
static lv_obj_t *s_cc_page_conn  = NULL;
static lv_obj_t *s_cc_tab_btn[2] = {0};
static int       s_cc_page_idx   = 0;
static bool      s_cc_open       = false;
static bool      s_cc_from_bot   = true;
static bool      s_dark_mode     = false;

/* Dynamic Island & Live Controls inside iOS Control Center */
static lv_obj_t *s_cc_island_lbl = NULL;
static lv_obj_t *s_cc_top_net    = NULL;
static lv_obj_t *s_cc_dark_btn   = NULL;
static lv_obj_t *s_cc_dark_lbl   = NULL;
static lv_obj_t *s_cc_mute_btn   = NULL;
static lv_obj_t *s_cc_mute_lbl   = NULL;
static lv_obj_t *s_cc_focus_btn  = NULL;
static lv_obj_t *s_cc_focus_lbl  = NULL;
static lv_obj_t *s_cc_br_sld     = NULL;
static lv_obj_t *s_cc_br_pct     = NULL;
static lv_obj_t *s_cc_vol_sld    = NULL;
static lv_obj_t *s_cc_vol_pct    = NULL;
static lv_obj_t *s_cc_eng_btn    = NULL;
static lv_obj_t *s_cc_eng_lbl    = NULL;
static lv_obj_t *s_cc_hf_btn     = NULL;
static lv_obj_t *s_cc_hf_fill    = NULL;
static lv_obj_t *s_cc_hf_knob    = NULL;
static lv_obj_t *s_cc_hf_knob_lb = NULL;
static lv_obj_t *s_cc_hf_lbl     = NULL;
static bool      s_cc_hf_drag    = false;
static int32_t   s_cc_hf_pct     = 0;
static int       s_cc_hf_prev    = -1;
static lv_point_t s_cc_sw_start  = {0, 0};
static bool      s_cc_sw_active  = false;
static bool      s_cc_sw_done    = false;
static lv_obj_t *s_cc_tgt_sub    = NULL;
static lv_obj_t *s_cc_pc_glance  = NULL;
static lv_obj_t *s_cc_face_cir   = NULL;

/* Page 2 (iOS Connectivity Detail Page) live sub-labels */
static lv_obj_t *s_cc_c_sr_sub   = NULL;
static lv_obj_t *s_cc_c_wifi_sub = NULL;
static lv_obj_t *s_cc_c_mir_sub  = NULL;
static lv_obj_t *s_cc_c_lte_sub  = NULL;
static lv_obj_t *s_cc_c_pc_sub   = NULL;

/* StandBy Ambient Clock Screensaver */
static lv_obj_t *s_standby_scr  = NULL;
static lv_obj_t *s_sb_time_lbl  = NULL;
static lv_obj_t *s_sb_date_lbl  = NULL;
static lv_obj_t *s_sb_meta_lbl  = NULL;
static bool      s_standby_on   = false;
static int       s_sb_prev_br   = 60;

/* App 5: Cross-Device Remote Control Modal (跨端遥控) */
static lv_obj_t *s_remote_modal   = NULL;
static lv_obj_t *s_rem_tgt_btn[3] = {0};
static lv_obj_t *s_rem_status_lbl = NULL;

/* App 7: Offline Speech AI Center Modal (离线语音) */
static lv_obj_t *s_sr_modal      = NULL;
static lv_obj_t *s_sr_status_lbl = NULL;
static lv_obj_t *s_sr_last_lbl   = NULL;
static lv_obj_t *s_sr_wn_btn[3]  = {0};
static const char *s_wn_keys[3]  = { "nihaoxiaozhi", "jarvis", "hilexin" };
static const char *s_wn_lbls[3]  = { "你好小智", "Jarvis", "Hi LeXin" };

/* App 8: System Telemetry, LVGL 9 Live Chart & MCP Center Modal (系统智控) */
static lv_obj_t *s_sys_modal     = NULL;
static lv_obj_t *s_sys_hw_lbl    = NULL;
static lv_obj_t *s_sys_net_lbl   = NULL;
static lv_obj_t *s_sys_mcp_lbl   = NULL;
static lv_obj_t *s_sys_font_lbl  = NULL;
static lv_obj_t *s_sys_chart     = NULL;
static lv_chart_series_t *s_ser_temp = NULL;
static lv_chart_series_t *s_ser_fps  = NULL;

static const char *reset_reason_zh(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:  return "正常上电";
        case ESP_RST_SW:       return "软件重启";
        case ESP_RST_PANIC:    return "异常保护重启";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:      return "看门狗复位";
        case ESP_RST_BROWNOUT: return "供电欠压复位";
        case ESP_RST_USB:      return "USB 烧录复位";
        default:               return "外部/系统复位";
    }
}

/* ==================== Liquid Glass & Standard Helpers ==================== */

static void style_liquid_glass(lv_obj_t *obj, int32_t radius)
{
    /* Solid frosted-slate fill avoids multi-pass software alpha blending -> 5x faster touch/slider FPS! */
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x2F3545), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(0x566078), 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
}

static lv_obj_t *mk_pill_btn(lv_obj_t *parent, const char *text, int32_t w, int32_t h,
                             uint32_t bg_hex, uint32_t bd_hex, uint32_t txt_hex,
                             const lv_font_t *font, lv_event_cb_t cb, void *ud, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, h / 2, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_border_width(btn, bd_hex ? 2 : 0, 0);
    if (bd_hex) lv_obj_set_style_border_color(btn, lv_color_hex(bd_hex), 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, font ? font : ui_font_20(), 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(txt_hex), 0);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

static lv_obj_t *mk_ios_circle(lv_obj_t *parent, const char *txt, int32_t sz,
                               uint32_t bg_hex, lv_opa_t bg_opa, uint32_t fg_hex,
                               lv_event_cb_t cb, void *ud, lv_obj_t **out_lbl)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, sz, sz);
    lv_obj_set_style_radius(b, sz / 2, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(b, bg_opa, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_30, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, ui_font_20(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(fg_hex), 0);
    lv_obj_center(l);
    if (out_lbl) *out_lbl = l;
    return b;
}

static void modal_swipe_back_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    if (lv_indev_get_gesture_dir(indev) == LV_DIR_RIGHT) {
        lv_obj_t *modal = (lv_obj_t *)lv_event_get_user_data(e);
        if (modal) ui_anim_modal_close(modal);
    }
}

static lv_obj_t *mk_modal_shell(lv_obj_t *scr, const char *title, const char *subtitle,
                                uint32_t accent_hex, lv_event_cb_t close_cb, lv_obj_t **out_card)
{
    lv_obj_t *overlay = lv_obj_create(scr);
    lv_obj_set_size(overlay, lv_pct(100), lv_pct(100));
    lv_obj_center(overlay);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_50, 0);
    lv_obj_set_style_border_width(overlay, 0, 0);
    lv_obj_set_style_radius(overlay, 0, 0);
    lv_obj_set_style_pad_all(overlay, 0, 0);
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(overlay, modal_swipe_back_cb, LV_EVENT_GESTURE, overlay);

    lv_obj_t *card = lv_obj_create(overlay);
    lv_obj_set_size(card, 1188, 720);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0xF8F9FD), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(card, 28, 0);
    lv_obj_set_style_pad_all(card, 22, 0);
    lv_obj_set_style_shadow_width(card, 0, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(card, modal_swipe_back_cb, LV_EVENT_GESTURE, overlay);

    lv_obj_t *hdr = lv_obj_create(card);
    lv_obj_set_size(hdr, 1140, 56);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *dot = lv_obj_create(hdr);
    lv_obj_set_size(dot, 14, 34);
    lv_obj_align(dot, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(dot, 7, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(accent_hex), 0);
    lv_obj_set_style_border_width(dot, 0, 0);

    lv_obj_t *tl = lv_label_create(hdr);
    lv_label_set_text(tl, title);
    lv_obj_set_style_text_font(tl, ui_font_28(), 0);
    lv_obj_set_style_text_color(tl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(tl, LV_ALIGN_LEFT_MID, 24, -10);

    if (subtitle && subtitle[0]) {
        lv_obj_t *sl = lv_label_create(hdr);
        lv_label_set_text(sl, subtitle);
        lv_obj_set_style_text_font(sl, ui_font_16(), 0);
        lv_obj_set_style_text_color(sl, lv_color_hex(0x666E80), 0);
        lv_obj_align(sl, LV_ALIGN_LEFT_MID, 24, 16);
    }

    lv_obj_t *cbtn = mk_pill_btn(hdr, "返回桌面", 128, 44, 0xFFF1F3, 0xFDA4AF, 0xE11D48,
                                 ui_font_20(), close_cb, NULL, NULL);
    lv_obj_align(cbtn, LV_ALIGN_RIGHT_MID, 0, 0);

    if (out_card) *out_card = card;
    return overlay;
}

/* ==================== iOS Control Center Callbacks ==================== */

static void cc_switch_page(int idx)
{
    s_cc_page_idx = (idx == 1) ? 1 : 0;
    if (s_cc_page_main && s_cc_page_conn) {
        if (s_cc_page_idx == 0) {
            lv_obj_remove_flag(s_cc_page_main, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_cc_page_conn, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_cc_page_main, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_cc_page_conn, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (int i = 0; i < 2; i++) {
        if (!s_cc_tab_btn[i]) continue;
        bool on = (i == s_cc_page_idx);
        lv_obj_set_style_bg_color(s_cc_tab_btn[i], lv_color_hex(on ? 0xFFFFFF : 0x3B4152), 0);
        lv_obj_set_style_bg_opa(s_cc_tab_btn[i], on ? LV_OPA_90 : LV_OPA_70, 0);
        lv_obj_t *l = lv_obj_get_child(s_cc_tab_btn[i], 0);
        if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0x111827 : 0xE2E8F0), 0);
    }
}

static void cc_close_cb(lv_event_t *e) { (void)e; ui_tablet_os_close_cc(); }
static void cc_page_btn_cb(lv_event_t *e) { cc_switch_page((int)(intptr_t)lv_event_get_user_data(e)); }

static void cc_gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t d = lv_indev_get_gesture_dir(indev);
    if (d == LV_DIR_LEFT) {
        cc_switch_page(1);
    } else if (d == LV_DIR_RIGHT) {
        cc_switch_page(0);
    } else if (d == LV_DIR_TOP) {
        lv_indev_wait_release(indev);
        ui_tablet_os_close_cc();
    }
}

static void cc_swipe_tracker_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;

    if (code == LV_EVENT_PRESSED) {
        lv_indev_get_point(indev, &s_cc_sw_start);
        s_cc_sw_active = true;
        s_cc_sw_done   = false;
    } else if (code == LV_EVENT_PRESSING) {
        if (!s_cc_sw_active || s_cc_sw_done) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        int32_t dx  = pt.x - s_cc_sw_start.x;
        int32_t dy  = pt.y - s_cc_sw_start.y;
        int32_t adx = dx < 0 ? -dx : dx;
        int32_t ady = dy < 0 ? -dy : dy;

        /* Swipe UP anywhere on Control Center -> dismiss cleanly */
        if (dy <= -46 && ady * 3 >= adx * 4) {
            s_cc_sw_done   = true;
            s_cc_sw_active = false;
            lv_indev_wait_release(indev);
            ui_tablet_os_close_cc();
            return;
        }
        /* Horizontal swipe -> switch Main / Connectivity pages */
        if (adx >= 72 && adx * 2 >= ady * 3) {
            s_cc_sw_done   = true;
            s_cc_sw_active = false;
            lv_indev_wait_release(indev);
            cc_switch_page(dx < 0 ? 1 : 0);
            return;
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (s_cc_sw_active && !s_cc_sw_done) {
            lv_point_t pt;
            lv_indev_get_point(indev, &pt);
            int32_t dx  = pt.x - s_cc_sw_start.x;
            int32_t dy  = pt.y - s_cc_sw_start.y;
            int32_t adx = dx < 0 ? -dx : dx;
            int32_t ady = dy < 0 ? -dy : dy;
            if (dy <= -36 && ady * 3 >= adx * 4) {
                s_cc_sw_done   = true;
                s_cc_sw_active = false;
                lv_indev_wait_release(indev);
                ui_tablet_os_close_cc();
                return;
            }
        }
        s_cc_sw_active = false;
        s_cc_sw_done   = false;
    }
}

/* Mini Slide-to-Enable / Tap-to-Disable Hands-Free Capsule inside Control Center (224x54) */
#define CC_HF_TRACK_W   224
#define CC_HF_TRACK_H   54
#define CC_HF_KNOB_SZ   42
#define CC_HF_PAD       4
#define CC_HF_MAX_TRV   (CC_HF_TRACK_W - 4 - (CC_HF_PAD * 2) - CC_HF_KNOB_SZ)

static void cc_hf_apply_visual(bool hf_on, int32_t pct, bool dragging)
{
    if (!s_cc_hf_btn || !s_cc_hf_knob || !s_cc_hf_lbl) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    int32_t knob_x = CC_HF_PAD + (CC_HF_MAX_TRV * pct) / 100;
    lv_obj_align(s_cc_hf_knob, LV_ALIGN_LEFT_MID, knob_x, 0);

    if (s_cc_hf_fill) {
        if (hf_on) {
            lv_obj_add_flag(s_cc_hf_fill, LV_OBJ_FLAG_HIDDEN);
        } else if (pct > 3) {
            int32_t fw = knob_x + CC_HF_KNOB_SZ + 4;
            if (fw > CC_HF_TRACK_W - 4) fw = CC_HF_TRACK_W - 4;
            lv_obj_set_width(s_cc_hf_fill, fw);
            lv_obj_set_style_bg_color(s_cc_hf_fill, lv_color_hex(pct >= 65 ? 0xA7F3D0 : 0xBAE6FD), 0);
            lv_obj_remove_flag(s_cc_hf_fill, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_cc_hf_fill, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (hf_on) {
        lv_obj_set_style_bg_color(s_cc_hf_btn, lv_color_hex(0x10B981), 0);
        lv_obj_set_style_border_color(s_cc_hf_btn, lv_color_hex(0x6EE7B7), 0);
        lv_obj_set_style_bg_color(s_cc_hf_knob, lv_color_hex(0xFFFFFF), 0);
        if (s_cc_hf_knob_lb) {
            lv_label_set_text(s_cc_hf_knob_lb, "开");
            lv_obj_set_style_text_color(s_cc_hf_knob_lb, lv_color_hex(0x059669), 0);
        }
        lv_label_set_text(s_cc_hf_lbl, "声控已开 · 点关");
        lv_obj_set_style_text_color(s_cc_hf_lbl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_align(s_cc_hf_lbl, LV_ALIGN_CENTER, -18, 0);
    } else {
        bool ready = (dragging && pct >= 65);
        lv_obj_set_style_bg_color(s_cc_hf_btn, lv_color_hex(0xE0F2FE), 0);
        lv_obj_set_style_border_color(s_cc_hf_btn, lv_color_hex(ready ? 0x10B981 : 0x38BDF8), 0);
        lv_obj_set_style_bg_color(s_cc_hf_knob, lv_color_hex(ready ? 0x10B981 : 0x0284C7), 0);
        if (s_cc_hf_knob_lb) {
            lv_label_set_text(s_cc_hf_knob_lb, "声");
            lv_obj_set_style_text_color(s_cc_hf_knob_lb, lv_color_hex(0xFFFFFF), 0);
        }
        lv_label_set_text(s_cc_hf_lbl, ready ? "松手开启声控" : "右滑开声控 >>");
        lv_obj_set_style_text_color(s_cc_hf_lbl, lv_color_hex(ready ? 0x047857 : 0x0369A1), 0);
        lv_obj_align(s_cc_hf_lbl, LV_ALIGN_CENTER, 20, 0);
    }
}

static void cc_hf_spring_cb(void *var, int32_t v)
{
    (void)var;
    cc_hf_apply_visual(false, v, v > 4);
}

static void cc_hf_slider_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    bool hf_on = ai_brain_get_handsfree();

    if (code == LV_EVENT_PRESSED) {
        lv_anim_delete(s_cc_hf_knob, cc_hf_spring_cb);
        if (!hf_on) {
            s_cc_hf_drag = true;
            s_cc_hf_pct  = 0;
        }
    } else if (code == LV_EVENT_PRESSING) {
        if (!hf_on && s_cc_hf_drag) {
            lv_indev_t *indev = lv_indev_active();
            if (indev) {
                lv_point_t pt;
                lv_indev_get_point(indev, &pt);
                lv_area_t area;
                lv_obj_get_coords(s_cc_hf_btn, &area);
                int32_t rel = pt.x - area.x1 - CC_HF_PAD - (CC_HF_KNOB_SZ / 2);
                int32_t pct = (rel * 100) / CC_HF_MAX_TRV;
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                if (pct != s_cc_hf_pct) {
                    s_cc_hf_pct = pct;
                    cc_hf_apply_visual(false, pct, true);
                }
            }
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (hf_on) {
            s_cc_hf_drag = false;
            s_cc_hf_prev = 0;
            ai_brain_set_handsfree(false);
            cc_hf_apply_visual(false, 0, false);
        } else if (s_cc_hf_drag) {
            s_cc_hf_drag = false;
            if (s_cc_hf_pct >= 65) {
                s_cc_hf_pct  = 100;
                s_cc_hf_prev = 1;
                ai_brain_set_handsfree(true);
                cc_hf_apply_visual(true, 100, false);
            } else {
                lv_anim_t a;
                lv_anim_init(&a);
                lv_anim_set_var(&a, s_cc_hf_knob);
                lv_anim_set_values(&a, s_cc_hf_pct, 0);
                lv_anim_set_duration(&a, 130);
                lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
                lv_anim_set_exec_cb(&a, cc_hf_spring_cb);
                lv_anim_start(&a);
                s_cc_hf_pct = 0;
            }
        }
    }
}

static void cc_bind_swipe_recursive(lv_obj_t *obj)
{
    if (!obj) return;
    if (obj == s_cc_br_sld || obj == s_cc_vol_sld || obj == s_cc_hf_btn) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_GESTURE_BUBBLE);
        return;
    }
    lv_obj_add_flag(obj, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_CLICKABLE)) {
        lv_obj_add_event_cb(obj, cc_swipe_tracker_cb, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(obj, cc_swipe_tracker_cb, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(obj, cc_swipe_tracker_cb, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(obj, cc_swipe_tracker_cb, LV_EVENT_PRESS_LOST, NULL);
    }
    uint32_t cnt = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < cnt; i++) {
        cc_bind_swipe_recursive(lv_obj_get_child(obj, i));
    }
}

static void cc_eng_cb(lv_event_t *e)      { (void)e; ai_brain_set_engine_mode(ai_brain_get_engine_mode() == AI_ENGINE_XIAOP ? AI_ENGINE_MUSE : AI_ENGINE_XIAOP); }
static void cc_tgt_cb(lv_event_t *e)      { (void)e; ai_brain_set_control_target((ai_control_target_t)(((int)ai_brain_get_control_target() + 1) % 3)); }
static void cc_dark_cb(lv_event_t *e)     { (void)e; ui_tablet_os_set_dark_mode(!s_dark_mode); }
static void cc_mute_cb(lv_event_t *e)     { (void)e; audio_engine_stop(); audio_engine_set_volume(0); }

static void cc_focus_cb(lv_event_t *e)
{
    (void)e;
    proactive_presence_t pr;
    proactive_os_get_presence(&pr);
    bool en = !pr.guard_enabled;
    proactive_os_set_guard(en);
    if (en) proactive_os_start_pomodoro(25);
    else    proactive_os_start_pomodoro(0);
}

static void cc_face_cb(lv_event_t *e)
{
    (void)e;
    face_who_status_t fst;
    face_who_get_status(&fst);
    face_who_set_enabled(!fst.enabled, true);
}

static void cc_bright_cb(lv_event_t *e)
{
    int v = (int)lv_slider_get_value((lv_obj_t *)lv_event_get_target(e));
    if (s_cb.set_brightness) s_cb.set_brightness(v);
    if (s_cc_br_pct) {
        char buf[20];
        snprintf(buf, sizeof(buf), "亮度\n%d%%", v);
        lv_label_set_text(s_cc_br_pct, buf);
    }
}

static void cc_vol_cb(lv_event_t *e)
{
    int v = (int)lv_slider_get_value((lv_obj_t *)lv_event_get_target(e));
    audio_engine_set_volume(v);
    if (s_cc_vol_pct) {
        char buf[20];
        snprintf(buf, sizeof(buf), "音量\n%d%%", v);
        lv_label_set_text(s_cc_vol_pct, buf);
    }
}

static void cc_open_wifi_cb(lv_event_t *e)   { (void)e; ui_tablet_os_close_cc(); if (s_cb.open_wifi_app) s_cb.open_wifi_app(); }
static void cc_open_vision_cb(lv_event_t *e) { (void)e; ui_tablet_os_close_cc(); if (s_cb.open_vision_app) s_cb.open_vision_app(); }
static void cc_open_rf_cb(lv_event_t *e)     { (void)e; ui_tablet_os_close_cc(); if (s_cb.open_rf_app) s_cb.open_rf_app(); }
static void cc_open_dash_cb(lv_event_t *e)   { (void)e; ui_tablet_os_close_cc(); if (s_cb.open_pc_dash) s_cb.open_pc_dash(); }
static void cc_open_scenes_cb(lv_event_t *e) { (void)e; ui_tablet_os_close_cc(); if (s_cb.open_scenes_app) s_cb.open_scenes_app(); }
static void cc_dpp_cb(lv_event_t *e)         { (void)e; ui_tablet_os_close_cc(); if (s_cb.open_dpp_qr) s_cb.open_dpp_qr(); }
static void cc_photo_cb(lv_event_t *e)       { (void)e; ui_tablet_os_close_cc(); if (s_cb.capture_photo_ask) s_cb.capture_photo_ask(); }
static void cc_voice_cb(lv_event_t *e)       { (void)e; ui_tablet_os_close_cc(); if (s_cb.start_voice_chat) s_cb.start_voice_chat(); }
static void cc_standby_cb(lv_event_t *e)     { (void)e; ui_tablet_os_close_cc(); ui_tablet_os_set_standby(true); }
static void cc_sr_cb(lv_event_t *e)          { (void)e; ui_tablet_os_close_cc(); ui_tablet_os_open_sr(); }
static void cc_sys_cb(lv_event_t *e)         { (void)e; ui_tablet_os_close_cc(); ui_tablet_os_open_sys(); }
static void cc_scene_quick_cb(lv_event_t *e) { proactive_os_trigger_scene((const char *)lv_event_get_user_data(e)); ui_tablet_os_close_cc(); }
static void standby_wake_cb(lv_event_t *e)   { (void)e; ui_tablet_os_set_standby(false); }

/* ==================== App 5/7/8 Callbacks ==================== */

static void remote_close_cb(lv_event_t *e) { (void)e; ui_anim_modal_close(s_remote_modal); }
static void remote_target_cb(lv_event_t *e) { ai_brain_set_control_target((ai_control_target_t)(int)(intptr_t)lv_event_get_user_data(e)); }

static void remote_action_cb(lv_event_t *e)
{
    const char *prompt = (const char *)lv_event_get_user_data(e);
    if (!prompt) return;
    ai_control_target_t tgt = ai_brain_get_control_target();
    const char *prefix = (tgt == AI_TARGET_PHONE) ? "在平板上" : (tgt == AI_TARGET_PC ? "在电脑上" : "");
    char full[192];
    snprintf(full, sizeof(full), "%s%s", prefix, prompt);
    ai_brain_ask_text(full, false);
    if (s_rem_status_lbl) {
        char st[224];
        snprintf(st, sizeof(st), "已下发跨端指令 -> %s", full);
        lv_label_set_text(s_rem_status_lbl, st);
    }
}

static void sr_close_cb(lv_event_t *e) { (void)e; ui_anim_modal_close(s_sr_modal); }
static void sr_wake_select_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx >= 0 && idx < 3) offline_sr_set_wake_word(s_wn_keys[idx]);
}
static void sys_close_cb(lv_event_t *e) { (void)e; ui_anim_modal_close(s_sys_modal); }

/* ==================== Build iOS 18 Liquid Glass 2-Page Control Center ==================== */

static lv_obj_t *mk_conn_card(lv_obj_t *parent, const char *ico, uint32_t ico_bg,
                              const char *title, const char *sub,
                              int32_t x, int32_t y, int32_t w, int32_t h,
                              lv_event_cb_t cb, lv_obj_t **out_sub)
{
    lv_obj_t *c = lv_button_create(parent);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    style_liquid_glass(c, 32);
    lv_obj_set_style_pad_all(c, 18, 0);
    if (cb) lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ci = lv_obj_create(c);
    lv_obj_set_size(ci, 58, 58);
    lv_obj_align(ci, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(ci, 29, 0);
    lv_obj_set_style_bg_color(ci, lv_color_hex(ico_bg), 0);
    lv_obj_set_style_border_width(ci, 0, 0);
    lv_obj_remove_flag(ci, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *il = lv_label_create(ci);
    lv_label_set_text(il, ico);
    lv_obj_set_style_text_font(il, ui_font_20(), 0);
    lv_obj_set_style_text_color(il, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(il);

    lv_obj_t *tl = lv_label_create(c);
    lv_label_set_text(tl, title);
    lv_obj_set_style_text_font(tl, ui_font_24(), 0);
    lv_obj_set_style_text_color(tl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(tl, LV_ALIGN_LEFT_MID, 76, -14);

    lv_obj_t *sl = lv_label_create(c);
    lv_label_set_text(sl, sub);
    lv_obj_set_style_text_font(sl, ui_font_16(), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(0xCBD5E1), 0);
    lv_obj_align(sl, LV_ALIGN_LEFT_MID, 76, 16);
    if (out_sub) *out_sub = sl;
    return c;
}

static void build_control_center(lv_obj_t *scr)
{
    /* Full-Screen Smoked Translucent iOS Liquid Glass Backdrop */
    s_cc_overlay = lv_obj_create(scr);
    lv_obj_set_size(s_cc_overlay, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(s_cc_overlay, 0, 0);
    lv_obj_set_style_bg_color(s_cc_overlay, lv_color_hex(0x1B1F2B), 0);
    lv_obj_set_style_bg_opa(s_cc_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_cc_overlay, 0, 0);
    lv_obj_set_style_radius(s_cc_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_cc_overlay, 0, 0);
    lv_obj_remove_flag(s_cc_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_cc_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_cc_overlay, cc_gesture_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_flag(s_cc_overlay, LV_OBJ_FLAG_HIDDEN);

    /* Sliding Glass Container (allows smooth slide-up from bottom OR slide-down from top!) */
    s_cc_body = lv_obj_create(s_cc_overlay);
    lv_obj_set_size(s_cc_body, 1280, 800);
    lv_obj_set_pos(s_cc_body, 0, 0);
    lv_obj_set_style_bg_opa(s_cc_body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_cc_body, 0, 0);
    lv_obj_set_style_pad_all(s_cc_body, 0, 0);
    lv_obj_remove_flag(s_cc_body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_cc_body, cc_gesture_cb, LV_EVENT_GESTURE, NULL);

    /* Top Bar with iOS Dynamic Island + Page Switcher + Power/Close */
    lv_obj_t *top = lv_obj_create(s_cc_body);
    lv_obj_set_size(top, 1150, 62);
    lv_obj_align(top, LV_ALIGN_TOP_MID, 0, 18);
    lv_obj_set_style_bg_opa(top, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(top, 0, 0);
    lv_obj_set_style_pad_all(top, 0, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    s_cc_top_net = lv_label_create(top);
    lv_label_set_text(s_cc_top_net, "Wi-Fi 6 · P4-Jarvis OS");
    lv_obj_set_style_text_font(s_cc_top_net, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_cc_top_net, lv_color_hex(0xE2E8F0), 0);
    lv_obj_align(s_cc_top_net, LV_ALIGN_LEFT_MID, 6, 0);

    /* Center Pure-Black Dynamic Island Capsule */
    lv_obj_t *island = lv_obj_create(top);
    lv_obj_set_size(island, 356, 46);
    lv_obj_center(island);
    lv_obj_set_style_radius(island, 23, 0);
    lv_obj_set_style_bg_color(island, lv_color_hex(0x000000), 0);
    lv_obj_set_style_border_width(island, 1, 0);
    lv_obj_set_style_border_color(island, lv_color_hex(0x334155), 0);
    lv_obj_remove_flag(island, LV_OBJ_FLAG_SCROLLABLE);
    s_cc_island_lbl = lv_label_create(island);
    lv_label_set_text(s_cc_island_lbl, "● 小P 7B · 0ms 离线唤醒就绪");
    lv_obj_set_style_text_font(s_cc_island_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(s_cc_island_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_center(s_cc_island_lbl);

    /* Right: 2-Page Switcher Pills + StandBy Power + Close */
    s_cc_tab_btn[0] = mk_pill_btn(top, "主控", 84, 42, 0xFFFFFF, 0, 0x111827, ui_font_16(), cc_page_btn_cb, (void *)(intptr_t)0, NULL);
    lv_obj_align(s_cc_tab_btn[0], LV_ALIGN_RIGHT_MID, -252, 0);
    s_cc_tab_btn[1] = mk_pill_btn(top, "连接", 84, 42, 0x3B4152, 0, 0xE2E8F0, ui_font_16(), cc_page_btn_cb, (void *)(intptr_t)1, NULL);
    lv_obj_align(s_cc_tab_btn[1], LV_ALIGN_RIGHT_MID, -158, 0);

    lv_obj_t *pwr = mk_ios_circle(top, "休", 46, 0x3B4152, LV_OPA_80, 0xF8FAFC, cc_standby_cb, NULL, NULL);
    lv_obj_align(pwr, LV_ALIGN_RIGHT_MID, -88, 0);
    lv_obj_t *cls = mk_pill_btn(top, "收起", 76, 42, 0x3B4152, 0, 0xF8FAFC, ui_font_16(), cc_close_cb, NULL, NULL);
    lv_obj_align(cls, LV_ALIGN_RIGHT_MID, 0, 0);

    /* ==================== PAGE 1: iOS Main Control Center ==================== */
    s_cc_page_main = lv_obj_create(s_cc_body);
    lv_obj_set_size(s_cc_page_main, 1140, 626);
    lv_obj_align(s_cc_page_main, LV_ALIGN_TOP_MID, 0, 96);
    lv_obj_set_style_bg_opa(s_cc_page_main, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_cc_page_main, 0, 0);
    lv_obj_set_style_pad_all(s_cc_page_main, 0, 0);
    lv_obj_remove_flag(s_cc_page_main, LV_OBJ_FLAG_SCROLLABLE);

    /* [1A] Top-Left 2x2 iOS Connectivity Liquid-Glass Square (466x264) */
    lv_obj_t *conn_sq = lv_obj_create(s_cc_page_main);
    lv_obj_set_size(conn_sq, 466, 264);
    lv_obj_set_pos(conn_sq, 0, 0);
    style_liquid_glass(conn_sq, 36);
    lv_obj_set_style_pad_all(conn_sq, 20, 0);
    lv_obj_remove_flag(conn_sq, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *b_wifi = mk_ios_circle(conn_sq, "WiFi", 86, 0x0A84FF, LV_OPA_COVER, 0xFFFFFF, cc_open_wifi_cb, NULL, NULL);
    lv_obj_set_pos(b_wifi, 24, 10);
    lv_obj_t *l_wifi = lv_label_create(conn_sq);
    lv_label_set_text(l_wifi, "无线局域网");
    lv_obj_set_style_text_font(l_wifi, ui_font_16(), 0);
    lv_obj_set_style_text_color(l_wifi, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(l_wifi, 28, 100);

    lv_obj_t *b_tgt = mk_ios_circle(conn_sq, "跨端", 86, 0x5E5CE6, LV_OPA_COVER, 0xFFFFFF, cc_tgt_cb, NULL, NULL);
    lv_obj_set_pos(b_tgt, 232, 10);
    s_cc_tgt_sub = lv_label_create(conn_sq);
    lv_label_set_text(s_cc_tgt_sub, "挡位: 电脑");
    lv_obj_set_style_text_font(s_cc_tgt_sub, ui_font_16(), 0);
    lv_obj_set_style_text_color(s_cc_tgt_sub, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(s_cc_tgt_sub, 234, 100);

    lv_obj_t *b_4g = mk_ios_circle(conn_sq, "4G", 86, 0x30D158, LV_OPA_COVER, 0xFFFFFF, cc_open_rf_cb, NULL, NULL);
    lv_obj_set_pos(b_4g, 24, 128);
    lv_obj_t *l_4g = lv_label_create(conn_sq);
    lv_label_set_text(l_4g, "射频基站");
    lv_obj_set_style_text_font(l_4g, ui_font_16(), 0);
    lv_obj_set_style_text_color(l_4g, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(l_4g, 34, 218);

    lv_obj_t *b_more = mk_ios_circle(conn_sq, "详情", 86, 0x0A84FF, LV_OPA_80, 0xFFFFFF, cc_page_btn_cb, (void *)(intptr_t)1, NULL);
    lv_obj_set_pos(b_more, 232, 128);
    lv_obj_t *l_more = lv_label_create(conn_sq);
    lv_label_set_text(l_more, "全部连接 >");
    lv_obj_set_style_text_font(l_more, ui_font_16(), 0);
    lv_obj_set_style_text_color(l_more, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_pos(l_more, 236, 218);

    /* [1B] Mid-Left iOS Round Toggles (Dark Mode + Mute) & Focus Mode Glass Capsule */
    s_cc_dark_btn = mk_ios_circle(s_cc_page_main, "深色", 96, 0x3B4152, LV_OPA_70, 0xFFFFFF, cc_dark_cb, NULL, &s_cc_dark_lbl);
    lv_obj_set_pos(s_cc_dark_btn, 0, 286);

    s_cc_mute_btn = mk_ios_circle(s_cc_page_main, "静音", 96, 0x3B4152, LV_OPA_70, 0xFFFFFF, cc_mute_cb, NULL, &s_cc_mute_lbl);
    lv_obj_set_pos(s_cc_mute_btn, 114, 286);

    s_cc_focus_btn = lv_button_create(s_cc_page_main);
    lv_obj_set_size(s_cc_focus_btn, 238, 96);
    lv_obj_set_pos(s_cc_focus_btn, 228, 286);
    style_liquid_glass(s_cc_focus_btn, 48);
    lv_obj_add_event_cb(s_cc_focus_btn, cc_focus_cb, LV_EVENT_CLICKED, NULL);
    s_cc_focus_lbl = lv_label_create(s_cc_focus_btn);
    lv_label_set_text(s_cc_focus_lbl, "专注守护\n存在感知: 关");
    lv_obj_set_style_text_align(s_cc_focus_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_cc_focus_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_cc_focus_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(s_cc_focus_lbl);

    /* [1C] Bottom-Left 2x4 Circular Liquid-Glass Quick Buttons (matches iOS bottom circles!) */
    lv_obj_t *c0 = mk_ios_circle(s_cc_page_main, "副屏", 96, 0x3B4152, LV_OPA_70, 0x38BDF8, cc_open_dash_cb, NULL, NULL);
    lv_obj_t *c1 = mk_ios_circle(s_cc_page_main, "场景", 96, 0x3B4152, LV_OPA_70, 0xC4B5FD, cc_open_scenes_cb, NULL, NULL);
    lv_obj_t *c2 = mk_ios_circle(s_cc_page_main, "相机", 96, 0x3B4152, LV_OPA_70, 0xFCD34D, cc_open_vision_cb, NULL, NULL);
    lv_obj_t *c3 = mk_ios_circle(s_cc_page_main, "扫码", 96, 0x3B4152, LV_OPA_70, 0x7DD3FC, cc_dpp_cb, NULL, NULL);
    lv_obj_set_pos(c0, 0,   404);
    lv_obj_set_pos(c1, 123, 404);
    lv_obj_set_pos(c2, 246, 404);
    lv_obj_set_pos(c3, 370, 404);

    lv_obj_t *c4 = mk_ios_circle(s_cc_page_main, "拍图", 96, 0x3B4152, LV_OPA_70, 0x86EFAC, cc_photo_cb, NULL, NULL);
    s_cc_face_cir = mk_ios_circle(s_cc_page_main, "人脸", 96, 0x3B4152, LV_OPA_70, 0xF9A8D4, cc_face_cb, NULL, NULL);
    lv_obj_t *c6 = mk_ios_circle(s_cc_page_main, "语音", 96, 0x3B4152, LV_OPA_70, 0xFDA4AF, cc_sr_cb, NULL, NULL);
    lv_obj_t *c7 = mk_ios_circle(s_cc_page_main, "系统", 96, 0x3B4152, LV_OPA_70, 0xE2E8F0, cc_sys_cb, NULL, NULL);
    lv_obj_set_pos(c4, 0,   518);
    lv_obj_set_pos(s_cc_face_cir, 123, 518);
    lv_obj_set_pos(c6, 246, 518);
    lv_obj_set_pos(c7, 370, 518);

    /* [2] CENTER: ICONIC iOS VERTICAL THICK PILL BRIGHTNESS & VOLUME SLIDERS! */
    /* Vertical Brightness Pill (118x382) */
    s_cc_br_sld = lv_slider_create(s_cc_page_main);
    lv_obj_set_size(s_cc_br_sld, 118, 382);
    lv_obj_set_pos(s_cc_br_sld, 496, 0);
    lv_slider_set_range(s_cc_br_sld, 15, 100);
    lv_slider_set_value(s_cc_br_sld, 60, LV_ANIM_OFF);
    lv_obj_set_style_radius(s_cc_br_sld, 36, LV_PART_MAIN);
    lv_obj_set_style_radius(s_cc_br_sld, 36, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_cc_br_sld, lv_color_hex(0x3B4152), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cc_br_sld, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cc_br_sld, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_cc_br_sld, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_cc_br_sld, LV_OPA_30, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_cc_br_sld, lv_color_hex(0xFFFFFF), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_cc_br_sld, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_cc_br_sld, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_cc_br_sld, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(s_cc_br_sld, cc_bright_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_cc_br_pct = lv_label_create(s_cc_br_sld);
    lv_label_set_text(s_cc_br_pct, "亮度\n60%");
    lv_obj_set_style_text_align(s_cc_br_pct, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_cc_br_pct, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_cc_br_pct, lv_color_hex(0xF59E0B), 0);
    lv_obj_align(s_cc_br_pct, LV_ALIGN_BOTTOM_MID, 0, -22);

    /* Vertical Volume Pill (118x382) */
    s_cc_vol_sld = lv_slider_create(s_cc_page_main);
    lv_obj_set_size(s_cc_vol_sld, 118, 382);
    lv_obj_set_pos(s_cc_vol_sld, 636, 0);
    lv_slider_set_range(s_cc_vol_sld, 0, 100);
    lv_slider_set_value(s_cc_vol_sld, 80, LV_ANIM_OFF);
    lv_obj_set_style_radius(s_cc_vol_sld, 36, LV_PART_MAIN);
    lv_obj_set_style_radius(s_cc_vol_sld, 36, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_cc_vol_sld, lv_color_hex(0x3B4152), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_cc_vol_sld, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_cc_vol_sld, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_cc_vol_sld, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_border_opa(s_cc_vol_sld, LV_OPA_30, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_cc_vol_sld, lv_color_hex(0xFFFFFF), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_cc_vol_sld, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_cc_vol_sld, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_cc_vol_sld, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(s_cc_vol_sld, cc_vol_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_cc_vol_pct = lv_label_create(s_cc_vol_sld);
    lv_label_set_text(s_cc_vol_pct, "音量\n80%");
    lv_obj_set_style_text_align(s_cc_vol_pct, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_cc_vol_pct, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_cc_vol_pct, lv_color_hex(0x0EA5E9), 0);
    lv_obj_align(s_cc_vol_pct, LV_ALIGN_BOTTOM_MID, 0, -22);

    /* Center-Bottom AI Engine & Hands-Free Glass Square (258x210) */
    lv_obj_t *ai_sq = lv_obj_create(s_cc_page_main);
    lv_obj_set_size(ai_sq, 258, 210);
    lv_obj_set_pos(ai_sq, 496, 404);
    style_liquid_glass(ai_sq, 34);
    lv_obj_set_style_pad_all(ai_sq, 16, 0);
    lv_obj_remove_flag(ai_sq, LV_OBJ_FLAG_SCROLLABLE);

    s_cc_eng_btn = mk_pill_btn(ai_sq, "AI引擎: 小P 7B", 224, 52, 0x0A84FF, 0, 0xFFFFFF, ui_font_20(), cc_eng_cb, NULL, &s_cc_eng_lbl);
    lv_obj_align(s_cc_eng_btn, LV_ALIGN_TOP_MID, 0, 2);

    /* Upgraded Ice-Blue <-> Emerald Slide-to-Enable / Tap-to-Disable Hands-Free Capsule */
    s_cc_hf_btn = lv_obj_create(ai_sq);
    lv_obj_set_size(s_cc_hf_btn, CC_HF_TRACK_W, CC_HF_TRACK_H);
    lv_obj_align(s_cc_hf_btn, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_radius(s_cc_hf_btn, CC_HF_TRACK_H / 2, 0);
    lv_obj_set_style_bg_color(s_cc_hf_btn, lv_color_hex(0xE0F2FE), 0);
    lv_obj_set_style_bg_opa(s_cc_hf_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_cc_hf_btn, 2, 0);
    lv_obj_set_style_border_color(s_cc_hf_btn, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_pad_all(s_cc_hf_btn, 0, 0);
    lv_obj_set_style_shadow_width(s_cc_hf_btn, 0, 0);
    lv_obj_remove_flag(s_cc_hf_btn, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(s_cc_hf_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_cc_hf_btn, cc_hf_slider_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_cc_hf_btn, cc_hf_slider_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_cc_hf_btn, cc_hf_slider_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_cc_hf_btn, cc_hf_slider_cb, LV_EVENT_PRESS_LOST, NULL);

    s_cc_hf_fill = lv_obj_create(s_cc_hf_btn);
    lv_obj_set_size(s_cc_hf_fill, CC_HF_KNOB_SZ + 8, CC_HF_TRACK_H - 4);
    lv_obj_align(s_cc_hf_fill, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(s_cc_hf_fill, (CC_HF_TRACK_H - 4) / 2, 0);
    lv_obj_set_style_bg_color(s_cc_hf_fill, lv_color_hex(0xBAE6FD), 0);
    lv_obj_set_style_bg_opa(s_cc_hf_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_cc_hf_fill, 0, 0);
    lv_obj_remove_flag(s_cc_hf_fill, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_cc_hf_fill, LV_OBJ_FLAG_HIDDEN);

    s_cc_hf_lbl = lv_label_create(s_cc_hf_btn);
    lv_label_set_text(s_cc_hf_lbl, "右滑开声控 >>");
    lv_obj_set_style_text_font(s_cc_hf_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(s_cc_hf_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_align(s_cc_hf_lbl, LV_ALIGN_CENTER, 20, 0);

    s_cc_hf_knob = lv_obj_create(s_cc_hf_btn);
    lv_obj_set_size(s_cc_hf_knob, CC_HF_KNOB_SZ, CC_HF_KNOB_SZ);
    lv_obj_align(s_cc_hf_knob, LV_ALIGN_LEFT_MID, CC_HF_PAD, 0);
    lv_obj_set_style_radius(s_cc_hf_knob, CC_HF_KNOB_SZ / 2, 0);
    lv_obj_set_style_bg_color(s_cc_hf_knob, lv_color_hex(0x0284C7), 0);
    lv_obj_set_style_bg_opa(s_cc_hf_knob, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_cc_hf_knob, 0, 0);
    lv_obj_set_style_pad_all(s_cc_hf_knob, 0, 0);
    lv_obj_remove_flag(s_cc_hf_knob, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_cc_hf_knob_lb = lv_label_create(s_cc_hf_knob);
    lv_label_set_text(s_cc_hf_knob_lb, "声");
    lv_obj_set_style_text_font(s_cc_hf_knob_lb, ui_font_16(), 0);
    lv_obj_set_style_text_color(s_cc_hf_knob_lb, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(s_cc_hf_knob_lb);

    lv_obj_t *vc_btn = mk_pill_btn(ai_sq, "立即语音对话", 224, 52, 0xFFFFFF, 0, 0x111827, ui_font_20(), cc_voice_cb, NULL, NULL);
    lv_obj_align(vc_btn, LV_ALIGN_BOTTOM_MID, 0, -2);

    /* [3] RIGHT COLUMN: Live PC RTX 4060 Glance + Four-Device Quick Scenes (356px wide) */
    lv_obj_t *pc_sq = lv_obj_create(s_cc_page_main);
    lv_obj_set_size(pc_sq, 356, 264);
    lv_obj_set_pos(pc_sq, 784, 0);
    style_liquid_glass(pc_sq, 36);
    lv_obj_set_style_pad_all(pc_sq, 20, 0);
    lv_obj_remove_flag(pc_sq, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *pt = lv_label_create(pc_sq);
    lv_label_set_text(pt, "电脑性能速览 (AIDA64)");
    lv_obj_set_style_text_font(pt, ui_font_20(), 0);
    lv_obj_set_style_text_color(pt, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(pt, LV_ALIGN_TOP_LEFT, 0, 0);

    s_cc_pc_glance = lv_label_create(pc_sq);
    lv_obj_set_width(s_cc_pc_glance, 314);
    lv_label_set_long_mode(s_cc_pc_glance, LV_LABEL_LONG_WRAP);
    lv_label_set_text(s_cc_pc_glance, "等待电脑 8765 网关实时同步\nCPU / RTX 4060 / 内存数据...");
    lv_obj_set_style_text_font(s_cc_pc_glance, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_cc_pc_glance, lv_color_hex(0xF8FAFC), 0);
    lv_obj_set_style_text_line_space(s_cc_pc_glance, 8, 0);
    lv_obj_align(s_cc_pc_glance, LV_ALIGN_TOP_LEFT, 0, 42);

    lv_obj_t *od = mk_pill_btn(pc_sq, "展开全屏 AIDA64 副屏", 314, 52, 0x0A84FF, 0, 0xFFFFFF, ui_font_20(), cc_open_dash_cb, NULL, NULL);
    lv_obj_align(od, LV_ALIGN_BOTTOM_MID, 0, 0);

    /* Right-Bottom 4-Device Quick Scene Macros Glass Square (356x328) */
    lv_obj_t *sc_sq = lv_obj_create(s_cc_page_main);
    lv_obj_set_size(sc_sq, 356, 328);
    lv_obj_set_pos(sc_sq, 784, 286);
    style_liquid_glass(sc_sq, 36);
    lv_obj_set_style_pad_all(sc_sq, 18, 0);
    lv_obj_remove_flag(sc_sq, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *sct = lv_label_create(sc_sq);
    lv_label_set_text(sct, "四端一键场景流");
    lv_obj_set_style_text_font(sct, ui_font_20(), 0);
    lv_obj_set_style_text_color(sct, lv_color_hex(0xE2E8F0), 0);
    lv_obj_align(sct, LV_ALIGN_TOP_LEFT, 4, 0);

    lv_obj_t *s0 = mk_pill_btn(sc_sq, "工作 / 科研模式", 318, 56, 0x0A84FF, 0, 0xFFFFFF, ui_font_20(), cc_scene_quick_cb, (void *)"work", NULL);
    lv_obj_t *s1 = mk_pill_btn(sc_sq, "摸鱼 / 刷剧模式", 318, 56, 0xEC4899, 0, 0xFFFFFF, ui_font_20(), cc_scene_quick_cb, (void *)"relax", NULL);
    lv_obj_t *s2 = mk_pill_btn(sc_sq, "晚安 / 助眠模式", 318, 56, 0x7C3AED, 0xC4B5FD, 0xFAF5FF, ui_font_20(), cc_scene_quick_cb, (void *)"goodnight", NULL);
    lv_obj_t *s3 = mk_pill_btn(sc_sq, "关心宝宝 (先审后发)", 318, 56, 0xF43F5E, 0, 0xFFFFFF, ui_font_20(), cc_scene_quick_cb, (void *)"care_msg", NULL);
    lv_obj_set_pos(s0, 0, 38);
    lv_obj_set_pos(s1, 0, 104);
    lv_obj_set_pos(s2, 0, 170);
    lv_obj_set_pos(s3, 0, 236);

    /* ==================== PAGE 2: iOS Connectivity Detail Page (Screenshot #3!) ==================== */
    s_cc_page_conn = lv_obj_create(s_cc_body);
    lv_obj_set_size(s_cc_page_conn, 1140, 626);
    lv_obj_align(s_cc_page_conn, LV_ALIGN_TOP_MID, 0, 96);
    lv_obj_set_style_bg_opa(s_cc_page_conn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_cc_page_conn, 0, 0);
    lv_obj_set_style_pad_all(s_cc_page_conn, 0, 0);
    lv_obj_remove_flag(s_cc_page_conn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_cc_page_conn, LV_OBJ_FLAG_HIDDEN);

    mk_conn_card(s_cc_page_conn, "语", 0xEC3B83, "ESP-SR 0ms 离线语音引擎", "WakeNet9 + 16 条断网指令", 0, 0, 1140, 104, cc_sr_cb, &s_cc_c_sr_sub);

    mk_conn_card(s_cc_page_conn, "WiFi", 0x0A84FF, "无线局域网 (Wi-Fi 6)", "点击配置网络或 DPP 扫码", 0, 124, 558, 162, cc_open_wifi_cb, &s_cc_c_wifi_sub);
    mk_conn_card(s_cc_page_conn, "投屏", 0x32ADE6, "网页镜像 & 81 端口视频流", "电脑浏览器直接反控大屏", 582, 124, 558, 162, cc_open_vision_cb, &s_cc_c_mir_sub);

    mk_conn_card(s_cc_page_conn, "4G", 0x30D158, "4G LTE 基站雷达 (S3)", "NoModem 被动基站解码", 0, 306, 558, 162, cc_open_rf_cb, &s_cc_c_lte_sub);
    mk_conn_card(s_cc_page_conn, "MCP", 0x5E5CE6, "Xiaozhi MCP 物联网中枢", "20 项原生硬件工具 · JSON-RPC 2.0", 582, 306, 558, 162, cc_sys_cb, NULL);

    mk_conn_card(s_cc_page_conn, "电脑", 0xF59E0B, "Windows PC 网关 & 长期记忆库", "等待 8765 网关推送实时数据", 0, 488, 1140, 110, cc_open_dash_cb, &s_cc_c_pc_sub);

    /* Generous Bottom iOS Grab Bar Zone (tap OR swipe UP to dismiss Control Center) */
    lv_obj_t *grab_zone = lv_obj_create(s_cc_body);
    lv_obj_set_size(grab_zone, 680, 58);
    lv_obj_align(grab_zone, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(grab_zone, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grab_zone, 0, 0);
    lv_obj_set_style_pad_all(grab_zone, 0, 0);
    lv_obj_remove_flag(grab_zone, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(grab_zone, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(grab_zone, cc_close_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *grab = lv_obj_create(grab_zone);
    lv_obj_set_size(grab, 220, 6);
    lv_obj_align(grab, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_set_style_radius(grab, 3, 0);
    lv_obj_set_style_bg_color(grab, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(grab, LV_OPA_80, 0);
    lv_obj_set_style_border_width(grab, 0, 0);
    lv_obj_remove_flag(grab, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *hint = lv_label_create(grab_zone);
    lv_label_set_text(hint, "左右滑动切换「主控 / 连接」页 · 向上滑动或轻点底条关闭控制面板");
    lv_obj_set_style_text_font(hint, ui_font_16(), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0xCBD5E1), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -6);

    /* Attach swipe-UP dismiss & horizontal page-switch tracker across Control Center (excluding sliders) */
    cc_bind_swipe_recursive(s_cc_overlay);
}

/* ==================== Build StandBy Ambient Clock Screensaver ==================== */

static void build_standby_screensaver(lv_obj_t *scr)
{
    s_standby_scr = lv_obj_create(scr);
    lv_obj_set_size(s_standby_scr, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(s_standby_scr, 0, 0);
    lv_obj_set_style_bg_color(s_standby_scr, lv_color_hex(0x090C14), 0);
    lv_obj_set_style_bg_grad_color(s_standby_scr, lv_color_hex(0x131728), 0);
    lv_obj_set_style_bg_grad_dir(s_standby_scr, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_standby_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_standby_scr, 0, 0);
    lv_obj_set_style_radius(s_standby_scr, 0, 0);
    lv_obj_remove_flag(s_standby_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_standby_scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_standby_scr, standby_wake_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_standby_scr, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *ring = lv_obj_create(s_standby_scr);
    lv_obj_set_size(ring, 780, 420);
    lv_obj_center(ring);
    lv_obj_set_style_radius(ring, 42, 0);
    lv_obj_set_style_bg_color(ring, lv_color_hex(0x111626), 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(0x3B2A5A), 0);
    lv_obj_set_style_pad_all(ring, 32, 0);
    lv_obj_remove_flag(ring, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *tag = lv_label_create(ring);
    lv_label_set_text(tag, "P4-Jarvis OS · 极简待机时钟屏保");
    lv_obj_set_style_text_font(tag, ui_font_20(), 0);
    lv_obj_set_style_text_color(tag, lv_color_hex(0xA78BFA), 0);
    lv_obj_align(tag, LV_ALIGN_TOP_MID, 0, 8);

    s_sb_time_lbl = lv_label_create(ring);
    lv_label_set_text(s_sb_time_lbl, "00:00:00");
    lv_obj_set_style_text_font(s_sb_time_lbl, ui_font_36(), 0);
    lv_obj_set_style_text_color(s_sb_time_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(s_sb_time_lbl, LV_ALIGN_CENTER, 0, -44);

    s_sb_date_lbl = lv_label_create(ring);
    lv_label_set_text(s_sb_date_lbl, "等待 NTP 校时...");
    lv_obj_set_style_text_font(s_sb_date_lbl, ui_font_24(), 0);
    lv_obj_set_style_text_color(s_sb_date_lbl, lv_color_hex(0x94A3B8), 0);
    lv_obj_align(s_sb_date_lbl, LV_ALIGN_CENTER, 0, 26);

    s_sb_meta_lbl = lv_label_create(ring);
    lv_label_set_text(s_sb_meta_lbl, "芯片 --°C | Wi-Fi -- | 0ms 离线唤醒就绪");
    lv_obj_set_style_text_font(s_sb_meta_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_sb_meta_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(s_sb_meta_lbl, LV_ALIGN_BOTTOM_MID, 0, -42);

    lv_obj_t *hint = lv_label_create(ring);
    lv_label_set_text(hint, "轻触屏幕任意位置，或直接喊「你好小智」瞬间唤醒桌面");
    lv_obj_set_style_text_font(hint, ui_font_16(), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0xEC3B83), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -6);
}

/* ==================== Build App 5: Cross-Device Remote Control ==================== */

static void build_remote_app(lv_obj_t *scr)
{
    lv_obj_t *card = NULL;
    s_remote_modal = mk_modal_shell(scr, "跨端智控遥控器",
                                    "无线直控 Windows 电脑 & 华为 MatePad Pro (HarmonyOS NEXT HDC) · 向右滑返回桌面",
                                    0x0EA5E9, remote_close_cb, &card);

    lv_obj_t *tbar = lv_obj_create(card);
    lv_obj_set_size(tbar, 1140, 68);
    lv_obj_align(tbar, LV_ALIGN_TOP_MID, 0, 72);
    lv_obj_set_style_radius(tbar, 20, 0);
    lv_obj_set_style_bg_color(tbar, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(tbar, 1, 0);
    lv_obj_set_style_border_color(tbar, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_hor(tbar, 16, 0);
    lv_obj_set_flex_flow(tbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(tbar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *tlbl = lv_label_create(tbar);
    lv_label_set_text(tlbl, "当前控制目标挡位:");
    lv_obj_set_style_text_font(tlbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(tlbl, lv_color_hex(0x1B1F2E), 0);

    s_rem_tgt_btn[0] = mk_pill_btn(tbar, "Windows 电脑", 270, 46, 0xEEF6FF, 0x3B82F6, 0x1D4ED8, ui_font_20(), remote_target_cb, (void *)(intptr_t)AI_TARGET_PC, NULL);
    s_rem_tgt_btn[1] = mk_pill_btn(tbar, "华为 MatePad 平板", 270, 46, 0xF7F8FC, 0xDCE2EF, 0x5D6578, ui_font_20(), remote_target_cb, (void *)(intptr_t)AI_TARGET_PHONE, NULL);
    s_rem_tgt_btn[2] = mk_pill_btn(tbar, "智能自动判断", 270, 46, 0xF7F8FC, 0xDCE2EF, 0x5D6578, ui_font_20(), remote_target_cb, (void *)(intptr_t)AI_TARGET_AUTO, NULL);

    typedef struct {
        const char *title;
        const char *sub;
        const char *cmd;
        uint32_t bg;
        uint32_t bd;
        uint32_t fg;
    } rem_item_t;

    static const rem_item_t items[8] = {
        { "打开抖音",     "启动短视频 App",   "帮我打开抖音",                     0xFFF0F6, 0xF9A8D4, 0xBE185D },
        { "打开哔哩哔哩", "启动 B 站客户端",  "帮我打开哔哩哔哩",                 0xEEF8FF, 0x93C5FD, 0x0369A1 },
        { "打开微信",     "启动社交消息中心", "帮我打开微信",                     0xEDFBF2, 0x86EFAC, 0x14804A },
        { "打开淘宝",     "一键直达购物商城", "帮我打开淘宝",                     0xFFF7ED, 0xFCD34D, 0xB45309 },
        { "返回上一级",   "遥控返回 / 退出",  "帮我按返回键退出当前页面",         0xF4F0FF, 0xC4B5FD, 0x6D28D9 },
        { "回到主桌面",   "一键返回系统主页", "帮我回到主桌面",                   0xF1F5F9, 0xCBD5E1, 0x334155 },
        { "视觉看屏幕",   "截屏并 AI 解读",   "帮我看看当前屏幕上显示的是什么内容", 0xECFEFF, 0x67E8F9, 0x0E7490 },
        { "查郑州天气",   "播报气温穿衣建议", "郑州今天天气怎么样？需要穿什么衣服？", 0xFEF2F2, 0xFCA5A5, 0xB91C1C },
    };

    lv_obj_t *grid = lv_obj_create(card);
    lv_obj_set_size(grid, 1140, 420);
    lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, 154);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 8; i++) {
        int col = i % 4;
        int row = i / 4;
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_size(b, 272, 196);
        lv_obj_set_pos(b, col * 289, row * 214);
        lv_obj_set_style_radius(b, 24, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(items[i].bg), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(items[i].bd), 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, remote_action_cb, LV_EVENT_CLICKED, (void *)items[i].cmd);

        lv_obj_t *t = lv_label_create(b);
        lv_label_set_text(t, items[i].title);
        lv_obj_set_style_text_font(t, ui_font_28(), 0);
        lv_obj_set_style_text_color(t, lv_color_hex(items[i].fg), 0);
        lv_obj_align(t, LV_ALIGN_CENTER, 0, -18);

        lv_obj_t *s = lv_label_create(b);
        lv_label_set_text(s, items[i].sub);
        lv_obj_set_style_text_font(s, ui_font_20(), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(0x666E80), 0);
        lv_obj_align(s, LV_ALIGN_CENTER, 0, 26);
    }

    lv_obj_t *fcard = lv_obj_create(card);
    lv_obj_set_size(fcard, 1140, 74);
    lv_obj_align(fcard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_radius(fcard, 20, 0);
    lv_obj_set_style_bg_color(fcard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(fcard, 1, 0);
    lv_obj_set_style_border_color(fcard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_hor(fcard, 20, 0);
    lv_obj_remove_flag(fcard, LV_OBJ_FLAG_SCROLLABLE);

    s_rem_status_lbl = lv_label_create(fcard);
    lv_label_set_text(s_rem_status_lbl, "就绪：点击任意遥控卡片，即刻通过电脑 AI 网关 / 无线 HDC 控制目标设备");
    lv_obj_set_style_text_font(s_rem_status_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_rem_status_lbl, lv_color_hex(0x0369A1), 0);
    lv_obj_align(s_rem_status_lbl, LV_ALIGN_LEFT_MID, 0, 0);
}

/* ==================== Build App 7: Offline Speech AI Center (16 Commands) ==================== */

static void build_sr_app(lv_obj_t *scr)
{
    lv_obj_t *card = NULL;
    s_sr_modal = mk_modal_shell(scr, "离线语音 AI 引擎 (ESP-SR v3.0)",
                                "0ms WakeNet9 唤醒词 · MultiNet7 16条断网中文指令 · AEC 回声消除 + NS 降噪 + AGC + VAD",
                                0xEC3B83, sr_close_cb, &card);

    lv_obj_t *scard = lv_obj_create(card);
    lv_obj_set_size(scard, 1140, 122);
    lv_obj_align(scard, LV_ALIGN_TOP_MID, 0, 68);
    lv_obj_set_style_radius(scard, 22, 0);
    lv_obj_set_style_bg_color(scard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(scard, 1, 0);
    lv_obj_set_style_border_color(scard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(scard, 14, 0);
    lv_obj_remove_flag(scard, LV_OBJ_FLAG_SCROLLABLE);

    s_sr_status_lbl = lv_label_create(scard);
    lv_label_set_text(s_sr_status_lbl, "正在读取 ESP-SR 离线模型分区状态...");
    lv_obj_set_style_text_font(s_sr_status_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_sr_status_lbl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(s_sr_status_lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    s_sr_last_lbl = lv_label_create(scard);
    lv_label_set_text(s_sr_last_lbl, "最近触发：等待唤醒词或离线中文命令...");
    lv_obj_set_style_text_font(s_sr_last_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_sr_last_lbl, lv_color_hex(0xEC3B83), 0);
    lv_obj_align(s_sr_last_lbl, LV_ALIGN_TOP_LEFT, 0, 34);

    lv_obj_t *dsp_lbl = lv_label_create(scard);
    lv_label_set_text(dsp_lbl, "ESP-SR 音频管线: [AEC 全双工回声消除]  [NS 稳态降噪]  [AGC 自动增益]  [WebRTC VAD 人声检测]");
    lv_obj_set_style_text_font(dsp_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(dsp_lbl, lv_color_hex(0x14804A), 0);
    lv_obj_align(dsp_lbl, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_t *wrow = lv_obj_create(card);
    lv_obj_set_size(wrow, 1140, 68);
    lv_obj_align(wrow, LV_ALIGN_TOP_MID, 0, 202);
    lv_obj_set_style_radius(wrow, 20, 0);
    lv_obj_set_style_bg_color(wrow, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(wrow, 1, 0);
    lv_obj_set_style_border_color(wrow, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_hor(wrow, 18, 0);
    lv_obj_set_flex_flow(wrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wrow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(wrow, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *wl = lv_label_create(wrow);
    lv_label_set_text(wl, "切换 0ms 离线唤醒词:");
    lv_obj_set_style_text_font(wl, ui_font_20(), 0);
    lv_obj_set_style_text_color(wl, lv_color_hex(0x1B1F2E), 0);

    for (int i = 0; i < 3; i++) {
        s_sr_wn_btn[i] = mk_pill_btn(wrow, s_wn_lbls[i], 260, 44, 0xF7F8FC, 0xDCE2EF, 0x5D6578,
                                     ui_font_20(), sr_wake_select_cb, (void *)(intptr_t)i, NULL);
    }

    lv_obj_t *mcard = lv_obj_create(card);
    lv_obj_set_size(mcard, 1140, 388);
    lv_obj_align(mcard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_radius(mcard, 22, 0);
    lv_obj_set_style_bg_color(mcard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(mcard, 1, 0);
    lv_obj_set_style_border_color(mcard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(mcard, 16, 0);
    lv_obj_remove_flag(mcard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *mt = lv_label_create(mcard);
    lv_label_set_text(mt, "MultiNet7 16 条断网离线语音指令表（唤醒后 6 秒内直接本地执行，零云端延迟）");
    lv_obj_set_style_text_font(mt, ui_font_20(), 0);
    lv_obj_set_style_text_color(mt, lv_color_hex(0x6D28D9), 0);
    lv_obj_align(mt, LV_ALIGN_TOP_LEFT, 0, 0);

    static const char *cmds[16] = {
        "01. 拍照 / 拍一张照",
        "02. 打开人脸识别",
        "03. 关闭人脸识别",
        "04. 录入人脸",
        "05. 声音大一点 (+15%)",
        "06. 声音小一点 (-15%)",
        "07. 亮一点 (亮度+20%)",
        "08. 暗一点 (亮度-20%)",
        "09. 停止播放 / 别说了",
        "10. 切换 AI 引擎",
        "11. 扫描 4G 基站",
        "12. 扫码配网 (DPP)",
        "13. 待机时钟 (屏保)",
        "14. 退出待机 (唤醒)",
        "15. 深色模式 (护眼)",
        "16. 浅色模式 (珠光白)",
    };

    for (int i = 0; i < 16; i++) {
        int col = i % 4;
        int row = i / 4;
        lv_obj_t *chip = lv_obj_create(mcard);
        lv_obj_set_size(chip, 266, 70);
        lv_obj_set_pos(chip, col * 280, 42 + row * 80);
        lv_obj_set_style_radius(chip, 16, 0);
        lv_obj_set_style_bg_color(chip, lv_color_hex(i >= 12 ? 0xF5F0FF : 0xF7F8FC), 0);
        lv_obj_set_style_border_width(chip, 1, 0);
        lv_obj_set_style_border_color(chip, lv_color_hex(i >= 12 ? 0xDDD6FE : 0xE6EAF3), 0);
        lv_obj_set_style_pad_hor(chip, 12, 0);
        lv_obj_remove_flag(chip, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *cl = lv_label_create(chip);
        lv_label_set_text(cl, cmds[i]);
        lv_obj_set_style_text_font(cl, ui_font_20(), 0);
        lv_obj_set_style_text_color(cl, lv_color_hex(0x1B1F2E), 0);
        lv_obj_align(cl, LV_ALIGN_LEFT_MID, 0, 0);
    }
}

/* ==================== Build App 8: System Telemetry + LVGL 9 Live Chart ==================== */

static lv_obj_t *mk_sys_card(lv_obj_t *parent, const char *title, uint32_t accent,
                             int32_t x, int32_t y, int32_t w, int32_t h, lv_obj_t **out_lbl)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_style_radius(c, 22, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(c, 16, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(c);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, ui_font_20(), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(accent), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *b = lv_label_create(c);
    lv_obj_set_width(b, w - 34);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_label_set_text(b, "正在读取系统遥测数据...");
    lv_obj_set_style_text_font(b, ui_font_16(), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_text_line_space(b, 6, 0);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, 32);

    if (out_lbl) *out_lbl = b;
    return c;
}

static void build_sys_app(lv_obj_t *scr)
{
    lv_obj_t *card = NULL;
    s_sys_modal = mk_modal_shell(scr, "系统智控与硬件波形遥测",
                                 "ESP32-P4 400MHz · LVGL 9 实时波形 · ESP-IDF 诊断 · ESP-DL PIE · Xiaozhi MCP",
                                 0x6D28D9, sys_close_cb, &card);

    lv_obj_t *ccard = lv_obj_create(card);
    lv_obj_set_size(ccard, 1140, 178);
    lv_obj_set_pos(ccard, 0, 68);
    lv_obj_set_style_radius(ccard, 22, 0);
    lv_obj_set_style_bg_color(ccard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(ccard, 1, 0);
    lv_obj_set_style_border_color(ccard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(ccard, 14, 0);
    lv_obj_remove_flag(ccard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ct = lv_label_create(ccard);
    lv_label_set_text(ct, "LVGL 9 PPA 硬件实时监控曲线   [玫红: P4 芯片温度 °C]   [翠绿: 实时 UI 帧率 FPS]");
    lv_obj_set_style_text_font(ct, ui_font_16(), 0);
    lv_obj_set_style_text_color(ct, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(ct, LV_ALIGN_TOP_LEFT, 0, 0);

    s_sys_chart = lv_chart_create(ccard);
    lv_obj_set_size(s_sys_chart, 1108, 120);
    lv_obj_align(s_sys_chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_chart_set_type(s_sys_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_sys_chart, 30);
    lv_chart_set_range(s_sys_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 80);
    lv_chart_set_div_line_count(s_sys_chart, 4, 6);
    lv_obj_set_style_bg_color(s_sys_chart, lv_color_hex(0xF8FAFC), 0);
    lv_obj_set_style_border_color(s_sys_chart, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_radius(s_sys_chart, 14, 0);
    lv_obj_set_style_line_width(s_sys_chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_width(s_sys_chart, 0, LV_PART_INDICATOR);
    lv_obj_set_style_height(s_sys_chart, 0, LV_PART_INDICATOR);

    s_ser_temp = lv_chart_add_series(s_sys_chart, lv_color_hex(0xEC3B83), LV_CHART_AXIS_PRIMARY_Y);
    s_ser_fps  = lv_chart_add_series(s_sys_chart, lv_color_hex(0x10B981), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(s_sys_chart, s_ser_temp, 38);
    lv_chart_set_all_values(s_sys_chart, s_ser_fps, 40);

    mk_sys_card(card, "P4 双核 CPU 负载 & 崩溃黑匣子", 0xEC3B83, 0,   258, 558, 198, &s_sys_hw_lbl);
    mk_sys_card(card, "FreeRTOS 任务栈高水位线 (HWM)", 0x0369A1, 582, 258, 558, 198, &s_sys_net_lbl);
    mk_sys_card(card, "AI 全链路毫秒级时延剖析 (E2E)", 0x14804A, 0,   468, 558, 198, &s_sys_mcp_lbl);
    mk_sys_card(card, "Wi-Fi 6 / 矢量字体 / 外设与存储", 0x6D28D9, 582, 468, 558, 198, &s_sys_font_lbl);
}

/* ==================== Public API ==================== */

void ui_tablet_os_build(lv_obj_t *scr, const ui_tablet_os_cb_t *cbs)
{
    if (cbs) s_cb = *cbs;
    build_remote_app(scr);
    build_sr_app(scr);
    build_sys_app(scr);
    build_control_center(scr);
    build_standby_screensaver(scr);
}

void ui_tablet_os_open_cc(bool from_bottom)
{
    if (!s_cc_overlay || !s_cc_body) return;
    s_cc_open = true;
    s_cc_from_bot = from_bottom;
    s_cc_sw_active = false;
    s_cc_sw_done   = false;
    s_cc_hf_prev   = -1;
    lv_obj_remove_flag(s_cc_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_cc_overlay);
    ui_anim_drawer_slide(s_cc_body, from_bottom ? 780 : -780, 0, false);
}

void ui_tablet_os_toggle_cc(void)
{
    if (s_cc_open) ui_tablet_os_close_cc();
    else           ui_tablet_os_open_cc(false);
}

void ui_tablet_os_close_cc(void)
{
    if (!s_cc_open) return;
    s_cc_open = false;
    s_cc_sw_active = false;
    s_cc_sw_done   = false;
    s_cc_hf_drag   = false;
    ui_anim_drawer_slide(s_cc_body, 0, s_cc_from_bot ? 780 : -780, false);
    ui_anim_modal_close(s_cc_overlay);
}

bool ui_tablet_os_is_cc_open(void) { return s_cc_open; }

void ui_tablet_os_set_standby(bool enable)
{
    if (!s_standby_scr || enable == s_standby_on) return;
    s_standby_on = enable;
    if (enable) {
        ui_tablet_os_close_cc();
        s_sb_prev_br = s_cb.get_brightness ? s_cb.get_brightness() : 60;
        if (s_cb.set_brightness && s_sb_prev_br > 24) {
            s_cb.set_brightness(24);
        }
        lv_obj_remove_flag(s_standby_scr, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_standby_scr);
    } else {
        lv_obj_add_flag(s_standby_scr, LV_OBJ_FLAG_HIDDEN);
        if (s_cb.set_brightness) {
            s_cb.set_brightness(s_sb_prev_br < 20 ? 60 : s_sb_prev_br);
        }
    }
}

bool ui_tablet_os_is_standby(void) { return s_standby_on; }

void ui_tablet_os_set_dark_mode(bool dark)
{
    s_dark_mode = dark;
    if (s_cb.apply_dark_theme) {
        s_cb.apply_dark_theme(dark);
    }
}

bool ui_tablet_os_is_dark_mode(void) { return s_dark_mode; }

void ui_tablet_os_open_remote(void)
{
    ui_tablet_os_close_cc();
    if (s_cb.close_all_modals) s_cb.close_all_modals();
    ui_anim_modal_open(s_remote_modal);
}

void ui_tablet_os_open_sr(void)
{
    ui_tablet_os_close_cc();
    if (s_cb.close_all_modals) s_cb.close_all_modals();
    ui_anim_modal_open(s_sr_modal);
}

void ui_tablet_os_open_sys(void)
{
    ui_tablet_os_close_cc();
    if (s_cb.close_all_modals) s_cb.close_all_modals();
    ui_anim_modal_open(s_sys_modal);
}

void ui_tablet_os_close_apps(void)
{
    if (s_remote_modal && !lv_obj_has_flag(s_remote_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_remote_modal, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_sr_modal && !lv_obj_has_flag(s_sr_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_sr_modal, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_sys_modal && !lv_obj_has_flag(s_sys_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_sys_modal, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_tablet_os_any_app_open(void)
{
    bool r = (s_remote_modal && !lv_obj_has_flag(s_remote_modal, LV_OBJ_FLAG_HIDDEN));
    bool s = (s_sr_modal && !lv_obj_has_flag(s_sr_modal, LV_OBJ_FLAG_HIDDEN));
    bool y = (s_sys_modal && !lv_obj_has_flag(s_sys_modal, LV_OBJ_FLAG_HIDDEN));
    return r || s || y;
}

void ui_tablet_os_tick(float chip_temp_c, uint32_t ui_fps)
{
    /* 0. Always feed real hardware telemetry into rolling LVGL 9 chart & 1Hz FreeRTOS profiler */
    static uint32_t s_last_chart_sec = 0;
    uint32_t now_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    if (now_sec != s_last_chart_sec) {
        s_last_chart_sec = now_sec;
        sys_profiler_sample();
        if (s_sys_chart && s_ser_temp && s_ser_fps) {
            int32_t tv = (int32_t)(chip_temp_c > 5.0f ? chip_temp_c : 38.0f);
            int32_t fv = (int32_t)(ui_fps > 80U ? 80U : ui_fps);
            lv_chart_set_next_value(s_sys_chart, s_ser_temp, tv);
            lv_chart_set_next_value(s_sys_chart, s_ser_fps, fv);
        }
    }

    /* 0b. Update StandBy Ambient Clock when active */
    if (s_standby_on && s_standby_scr) {
        net_status_t nst; net_manager_get_status(&nst);
        offline_sr_status_t osr; offline_sr_get_status(&osr);
        char ip[16] = {0};
        net_manager_get_active_ip(ip, sizeof(ip));

        if (nst.time_synced) {
            time_t now = 0;
            struct tm ti = {0};
            time(&now);
            localtime_r(&now, &ti);
            char tbuf[16], dbuf[40];
            strftime(tbuf, sizeof(tbuf), "%H:%M:%S", &ti);
            strftime(dbuf, sizeof(dbuf), "%Y年%m月%d日", &ti);
            lv_label_set_text(s_sb_time_lbl, tbuf);
            lv_label_set_text(s_sb_date_lbl, dbuf);
        } else {
            char tbuf[20];
            snprintf(tbuf, sizeof(tbuf), "%02lu:%02lu:%02lu",
                     (unsigned long)(now_sec / 3600U),
                     (unsigned long)((now_sec % 3600U) / 60U),
                     (unsigned long)(now_sec % 60U));
            lv_label_set_text(s_sb_time_lbl, tbuf);
            lv_label_set_text(s_sb_date_lbl, "系统运行时长 · 等待联网自动校时");
        }
        char mbuf[128];
        snprintf(mbuf, sizeof(mbuf), "芯片 %.1f°C  |  %s  |  唤醒词: %s",
                 (double)chip_temp_c, ip[0] ? ip : "离线模式",
                 osr.wake_label[0] ? osr.wake_label : "你好小智");
        lv_label_set_text(s_sb_meta_lbl, mbuf);
        return;
    }

    /* 1. Sync iOS Liquid Glass 2-Page Control Center when open */
    if (s_cc_open) {
        bool is_muse = (ai_brain_get_engine_mode() == AI_ENGINE_MUSE);
        bool hf = ai_brain_get_handsfree();
        ai_control_target_t tgt = ai_brain_get_control_target();
        net_status_t nst; net_manager_get_status(&nst);
        audio_status_t ast; audio_engine_get_status(&ast);
        face_who_status_t fst; face_who_get_status(&fst);
        proactive_presence_t pr; proactive_os_get_presence(&pr);
        pc_telemetry_t pc; proactive_os_get_pc_telemetry(&pc);
        offline_sr_status_t osr; offline_sr_get_status(&osr);
        char ip[16] = {0};
        net_manager_get_active_ip(ip, sizeof(ip));

        if (s_cc_island_lbl) {
            char ib[88];
            snprintf(ib, sizeof(ib), "● %s · 唤醒:%s",
                     is_muse ? "Meta Muse" : "小P 7B",
                     osr.wake_label[0] ? osr.wake_label : "小智");
            lv_label_set_text(s_cc_island_lbl, ib);
        }
        if (s_cc_top_net) {
            char nb[80];
            snprintf(nb, sizeof(nb), "%s · %.0f°C · %luFPS",
                     ip[0] ? ip : "Wi-Fi 未连", (double)chip_temp_c, (unsigned long)ui_fps);
            lv_label_set_text(s_cc_top_net, nb);
        }
        if (s_cc_tgt_sub) {
            lv_label_set_text(s_cc_tgt_sub,
                              tgt == AI_TARGET_PHONE ? "挡位: 平板" : (tgt == AI_TARGET_AUTO ? "挡位: 任意" : "挡位: 电脑"));
        }
        if (s_cc_dark_btn && s_cc_dark_lbl) {
            lv_obj_set_style_bg_color(s_cc_dark_btn, lv_color_hex(s_dark_mode ? 0xFFFFFF : 0x3B4152), 0);
            lv_obj_set_style_bg_opa(s_cc_dark_btn, s_dark_mode ? LV_OPA_COVER : LV_OPA_70, 0);
            lv_obj_set_style_text_color(s_cc_dark_lbl, lv_color_hex(s_dark_mode ? 0xEC3B83 : 0xFFFFFF), 0);
        }
        if (s_cc_mute_btn && s_cc_mute_lbl) {
            bool muted = (ast.volume == 0);
            lv_obj_set_style_bg_color(s_cc_mute_btn, lv_color_hex(muted ? 0xFFFFFF : 0x3B4152), 0);
            lv_obj_set_style_bg_opa(s_cc_mute_btn, muted ? LV_OPA_COVER : LV_OPA_70, 0);
            lv_obj_set_style_text_color(s_cc_mute_lbl, lv_color_hex(muted ? 0xE11D48 : 0xFFFFFF), 0);
        }
        if (s_cc_focus_btn && s_cc_focus_lbl) {
            lv_obj_set_style_bg_color(s_cc_focus_btn, lv_color_hex(pr.guard_enabled ? 0xFFFFFF : 0x3B4152), 0);
            lv_obj_set_style_bg_opa(s_cc_focus_btn, pr.guard_enabled ? LV_OPA_COVER : LV_OPA_70, 0);
            lv_obj_set_style_text_color(s_cc_focus_lbl, lv_color_hex(pr.guard_enabled ? 0x5E5CE6 : 0xFFFFFF), 0);
            lv_label_set_text(s_cc_focus_lbl, pr.guard_enabled ? "专注守护\n存在感知: 开" : "专注守护\n存在感知: 关");
        }
        if (s_cc_face_cir) {
            lv_obj_set_style_bg_color(s_cc_face_cir, lv_color_hex(fst.enabled ? 0xEC3B83 : 0x3B4152), 0);
        }
        if (s_cc_eng_btn && s_cc_eng_lbl) {
            lv_label_set_text(s_cc_eng_lbl, is_muse ? "AI引擎: Muse" : "AI引擎: 小P 7B");
            lv_obj_set_style_bg_color(s_cc_eng_btn, lv_color_hex(is_muse ? 0xEC3B83 : 0x0A84FF), 0);
        }
        if (s_cc_hf_btn && s_cc_hf_lbl && !s_cc_hf_drag) {
            int hf_i = hf ? 1 : 0;
            if (hf_i != s_cc_hf_prev) {
                s_cc_hf_prev = hf_i;
                cc_hf_apply_visual(hf, hf ? 100 : 0, false);
            }
        }
        if (s_cb.get_brightness && s_cc_br_sld && !lv_obj_has_state(s_cc_br_sld, LV_STATE_PRESSED)) {
            int br = s_cb.get_brightness();
            lv_slider_set_value(s_cc_br_sld, br, LV_ANIM_OFF);
            char btxt[20];
            snprintf(btxt, sizeof(btxt), "亮度\n%d%%", br);
            lv_label_set_text(s_cc_br_pct, btxt);
        }
        if (s_cc_vol_sld && !lv_obj_has_state(s_cc_vol_sld, LV_STATE_PRESSED)) {
            lv_slider_set_value(s_cc_vol_sld, ast.volume, LV_ANIM_OFF);
            char vtxt[20];
            snprintf(vtxt, sizeof(vtxt), "音量\n%d%%", ast.volume);
            lv_label_set_text(s_cc_vol_pct, vtxt);
        }
        if (s_cc_pc_glance) {
            char pbuf[160];
            if (pc.online) {
                snprintf(pbuf, sizeof(pbuf),
                         "CPU %d%%  |  内存 %d%%\n%s: %d%% (%d°C)\n记忆 %d条 · 哨兵 %d个",
                         pc.cpu_pct, pc.ram_pct,
                         pc.gpu_name[0] ? pc.gpu_name : "GPU", pc.gpu_pct, pc.gpu_temp_c,
                         pc.mem_count, pc.watcher_count);
            } else {
                snprintf(pbuf, sizeof(pbuf), "等待电脑 8765 网关上线...\n连网后自动同步 CPU/RTX 显卡数据");
            }
            lv_label_set_text(s_cc_pc_glance, pbuf);
        }

        /* Sync Page 2 (iOS Connectivity Details) when visible */
        if (s_cc_page_idx == 1) {
            char buf[112];
            if (s_cc_c_sr_sub) {
                snprintf(buf, sizeof(buf), "唤醒词:【%s】· 累计唤醒 %lu 次",
                         osr.wake_label[0] ? osr.wake_label : "你好小智", (unsigned long)osr.wake_count);
                lv_label_set_text(s_cc_c_sr_sub, buf);
            }
            if (s_cc_c_wifi_sub) {
                snprintf(buf, sizeof(buf), "%s · %s (%d dBm)",
                         nst.wifi_ssid[0] ? nst.wifi_ssid : "未连接",
                         nst.wifi_ip[0] ? nst.wifi_ip : "--", (int)nst.wifi_rssi);
                lv_label_set_text(s_cc_c_wifi_sub, buf);
            }
            if (s_cc_c_mir_sub) {
                snprintf(buf, sizeof(buf), "http://%s | 视频 :81/stream", ip[0] ? ip : "<等待联网>");
                lv_label_set_text(s_cc_c_mir_sub, buf);
            }
            if (s_cc_c_lte_sub) {
                rf_lte_status_t lte; rf_radar_lte_get_status(&lte);
                snprintf(buf, sizeof(buf), "%s · 已捕获 %d 基站",
                         lte.usb_connected ? "ESP32-S3 已直连" : "等待插 ESP32-S3", lte.cell_count);
                lv_label_set_text(s_cc_c_lte_sub, buf);
            }
            if (s_cc_c_pc_sub) {
                snprintf(buf, sizeof(buf),
                         pc.online ? "在线 · %s %d%% | 长期记忆 %d条 · 哨兵 %d个"
                                   : "等待电脑 8765 网关同步数据",
                         pc.gpu_name[0] ? pc.gpu_name : "GPU", pc.gpu_pct, pc.mem_count, pc.watcher_count);
                lv_label_set_text(s_cc_c_pc_sub, buf);
            }
        }
    }

    /* 2. Sync Remote Control target buttons when open */
    if (s_remote_modal && !lv_obj_has_flag(s_remote_modal, LV_OBJ_FLAG_HIDDEN)) {
        int cur = (int)ai_brain_get_control_target();
        for (int i = 0; i < 3; i++) {
            bool on = (i == cur);
            if (!s_rem_tgt_btn[i]) continue;
            lv_obj_set_style_bg_color(s_rem_tgt_btn[i], lv_color_hex(on ? 0x0EA5E9 : 0xF7F8FC), 0);
            lv_obj_set_style_border_color(s_rem_tgt_btn[i], lv_color_hex(on ? 0x0284C7 : 0xDCE2EF), 0);
            lv_obj_t *l = lv_obj_get_child(s_rem_tgt_btn[i], 0);
            if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xFFFFFF : 0x5D6578), 0);
        }
    }

    /* 3. Sync Offline Speech AI Center when open */
    if (s_sr_modal && !lv_obj_has_flag(s_sr_modal, LV_OBJ_FLAG_HIDDEN)) {
        offline_sr_status_t osr; offline_sr_get_status(&osr);
        if (s_sr_status_lbl) {
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "状态: %s | 唤醒词:【%s】| 累计唤醒 %lu 次 · 离线指令 %lu 次",
                     osr.wn_ready ? "WakeNet9 + MultiNet7 实时运行中" : osr.note,
                     osr.wake_label[0] ? osr.wake_label : "未就绪",
                     (unsigned long)osr.wake_count, (unsigned long)osr.cmd_count);
            lv_label_set_text(s_sr_status_lbl, buf);
        }
        if (s_sr_last_lbl) {
            char lbuf[192];
            if (osr.last_cmd_text[0]) {
                snprintf(lbuf, sizeof(lbuf), "最近执行离线指令:【%s】(ID=%d)%s",
                         osr.last_cmd_text, osr.last_cmd_id,
                         osr.listening_cmd ? "  |  正在倾听后续指令..." : "");
            } else {
                snprintf(lbuf, sizeof(lbuf), "最近触发: %s",
                         osr.listening_cmd ? "已唤醒！请说出上方任意一条中文离线指令..." : "待机监听中（说唤醒词即可 0ms 触发）");
            }
            lv_label_set_text(s_sr_last_lbl, lbuf);
        }
        for (int i = 0; i < 3; i++) {
            if (!s_sr_wn_btn[i]) continue;
            bool on = (strcmp(osr.active_wake_word, s_wn_keys[i]) == 0);
            lv_obj_set_style_bg_color(s_sr_wn_btn[i], lv_color_hex(on ? 0xEC3B83 : 0xF7F8FC), 0);
            lv_obj_set_style_border_color(s_sr_wn_btn[i], lv_color_hex(on ? 0xEC3B83 : 0xDCE2EF), 0);
            lv_obj_t *l = lv_obj_get_child(s_sr_wn_btn[i], 0);
            if (l) lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xFFFFFF : 0x5D6578), 0);
        }
    }

    /* 4. Sync System Telemetry, FreeRTOS Dual-Core Profiler, E2E Latency & Blackbox when open */
    if (s_sys_modal && !lv_obj_has_flag(s_sys_modal, LV_OBJ_FLAG_HIDDEN)) {
        sys_profiler_snapshot_t prof;
        sys_profiler_get_snapshot(&prof);
        float psram_free = (float)prof.psram_free_kb / 1024.0f;
        float psram_tot  = (float)prof.psram_total_kb / 1024.0f;

        if (s_sys_hw_lbl) {
            char buf[320];
            snprintf(buf, sizeof(buf),
                     "Core0: %u%% | Core1: %u%% | 温度 %.1f°C | %lu FPS\n"
                     "片内SRAM: %luKB (最大块 %luKB · 碎片 %u%% · 最低 %luKB)\n"
                     "外部PSRAM: %.1f / %.1f MB | FreeRTOS任务: %u 个\n"
                     "黑匣子: 启动#%lu | %s | 异常%lu/WDT%lu/欠压%lu",
                     (unsigned)prof.core0_cpu_pct, (unsigned)prof.core1_cpu_pct,
                     (double)chip_temp_c, (unsigned long)ui_fps,
                     (unsigned long)prof.iram_free_kb, (unsigned long)prof.iram_largest_kb,
                     (unsigned)prof.iram_frag_pct, (unsigned long)prof.iram_min_kb,
                     psram_free, psram_tot, (unsigned)prof.task_count,
                     (unsigned long)prof.blackbox.boot_count,
                     prof.blackbox.reset_reason_zh[0] ? prof.blackbox.reset_reason_zh : reset_reason_zh(esp_reset_reason()),
                     (unsigned long)prof.blackbox.panic_count,
                     (unsigned long)prof.blackbox.wdt_count,
                     (unsigned long)prof.blackbox.brownout_count);
            lv_label_set_text(s_sys_hw_lbl, buf);
        }

        if (s_sys_net_lbl) {
            char buf[340] = {0};
            size_t pos = 0;
            int show = prof.top_task_count > 5 ? 5 : (int)prof.top_task_count;
            if (show == 0) {
                snprintf(buf, sizeof(buf), "正在采样 FreeRTOS 双核任务运行态与栈水位...");
            } else {
                for (int i = 0; i < show && pos + 60 < sizeof(buf); i++) {
                    const profiler_task_info_t *ti = &prof.top_tasks[i];
                    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos,
                                            "%-12.12s C%d P%-2u CPU:%2u%% 栈余:%luB%s",
                                            ti->name, ti->core_id < 0 ? 0 : (int)ti->core_id,
                                            (unsigned)ti->priority, (unsigned)ti->cpu_pct,
                                            (unsigned long)ti->stack_hwm_bytes,
                                            (i + 1 < show) ? "\n" : "");
                }
            }
            lv_label_set_text(s_sys_net_lbl, buf);
        }

        face_who_status_t fst; face_who_get_status(&fst);
        net_status_t nst; net_manager_get_status(&nst);
        char ip[16] = {0};
        net_manager_get_active_ip(ip, sizeof(ip));
        if (s_sys_mcp_lbl) {
            char buf[320];
            if (prof.last_e2e.seq > 0) {
                snprintf(buf, sizeof(buf),
                         "最近模式: %s (%s) | 累计流式 %lu 次\n"
                         "首声 TTFA: %lu ms (均值 %lu ms) | ASR: %lu ms\n"
                         "LLM首字: %lu ms | 首句TTS: %lu ms | 总耗: %lu ms\n"
                         "MCP: %d工具 | ESP-WHO PIE: %lu ms (库%d人)",
                         prof.last_e2e.streaming ? "单次流式边生边播" : "标准多模态链路",
                         prof.last_e2e.model[0] ? prof.last_e2e.model : "xiaop",
                         (unsigned long)prof.streaming_turns,
                         (unsigned long)prof.last_e2e.ttfa_ms, (unsigned long)prof.avg_ttfa_ms,
                         (unsigned long)prof.last_e2e.stt_ms,
                         (unsigned long)prof.last_e2e.ttft_ms, (unsigned long)prof.last_e2e.tts_first_ms,
                         (unsigned long)prof.last_e2e.total_ms,
                         mcp_server_get_tool_count(), (unsigned long)fst.avg_infer_ms, fst.enrolled_count);
            } else {
                snprintf(buf, sizeof(buf),
                         "单次流式语音管线已就绪 (WAV -> 流式PCM 边收边播)\n"
                         "发起一次语音对话即可自动采样 ASR/TTFT/TTFA 时延\n"
                         "Xiaozhi MCP: POST http://%s/mcp (%d 工具)\n"
                         "ESP-WHO PIE: 均耗 %lu ms | 已录人脸 %d 人",
                         ip[0] ? ip : "<IP>", mcp_server_get_tool_count(),
                         (unsigned long)fst.avg_infer_ms, fst.enrolled_count);
            }
            lv_label_set_text(s_sys_mcp_lbl, buf);
        }

        if (s_sys_font_lbl) {
            usb_hid_state_t hid; usb_hid_get_mouse_state(&hid);
            usb_msc_status_t msc; usb_msc_storage_get_status(&msc);
            sd_storage_status_t sd; sd_storage_get_status(&sd);
            camera_status_t cst; camera_engine_get_status(&cst);
            char buf[300];
            snprintf(buf, sizeof(buf),
                     "Wi-Fi 6: %s (%d dBm) | C6自愈: %u 次\n"
                     "后台: http://%s | 流: :81/stream\n"
                     "字库: %s (%.2f MB) | ISP: %s\n"
                     "外设: 鼠=%s 键=%s USB=%s TF=%s",
                     nst.wifi_ip[0] ? nst.wifi_ip : "未连", (int)nst.wifi_rssi, (unsigned)nst.c6_recoveries,
                     ip[0] ? ip : "<IP>",
                     ui_fonts_is_vector() ? "TinyTTF矢量" : "后备",
                     (double)ui_fonts_ttf_bytes() / (1024.0 * 1024.0),
                     camera_engine_get_isp_preset_name(cst.isp_preset),
                     hid.mouse_connected ? "连" : "无",
                     hid.kbd_connected ? "连" : "无",
                     msc.mounted ? "挂" : "无",
                     sd.mounted ? "挂" : "无");
            lv_label_set_text(s_sys_font_lbl, buf);
        }
    }
}
