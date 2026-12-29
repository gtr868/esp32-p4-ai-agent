#include "ui_proactive_views.h"
#include "ui_theme.h"
#include "proactive_os.h"

#include <stdio.h>
#include <string.h>

static void (*s_close_others)(void) = NULL;

/* 1. Full-screen AIDA64 PC Telemetry Sub-Screen */
static lv_obj_t *s_pc_dash      = NULL;
static lv_obj_t *s_pc_sub_lbl   = NULL;
static lv_obj_t *s_arc_cpu      = NULL;
static lv_obj_t *s_lbl_cpu_val  = NULL;
static lv_obj_t *s_lbl_cpu_sub  = NULL;
static lv_obj_t *s_arc_gpu      = NULL;
static lv_obj_t *s_lbl_gpu_val  = NULL;
static lv_obj_t *s_lbl_gpu_sub  = NULL;
static lv_obj_t *s_bar_vram     = NULL;
static lv_obj_t *s_arc_ram      = NULL;
static lv_obj_t *s_lbl_ram_val  = NULL;
static lv_obj_t *s_lbl_ram_sub  = NULL;
static lv_obj_t *s_pc_chart     = NULL;
static lv_chart_series_t *s_ch_cpu = NULL;
static lv_chart_series_t *s_ch_gpu = NULL;
static lv_obj_t *s_lbl_net_dn   = NULL;
static lv_obj_t *s_lbl_net_up   = NULL;
static lv_obj_t *s_lbl_pc_info  = NULL;
static uint32_t  s_last_pc_seq  = 0;

/* 2. Stream Deck 4-Device Scene Studio + Presence Guard + Focus Pomodoro */
static lv_obj_t *s_scene_modal    = NULL;
static lv_obj_t *s_guard_btn      = NULL;
static lv_obj_t *s_guard_btn_lbl  = NULL;
static lv_obj_t *s_guard_note_lbl = NULL;
static lv_obj_t *s_pomo_time_lbl  = NULL;
static lv_obj_t *s_pomo_note_lbl  = NULL;

/* 3. Proactive Watchdog Alert & Confirm-to-Send Overlay */
static lv_obj_t *s_alert_modal    = NULL;
static lv_obj_t *s_alert_card     = NULL;
static lv_obj_t *s_alert_title    = NULL;
static lv_obj_t *s_alert_body     = NULL;
static lv_obj_t *s_alert_ok_btn   = NULL;
static lv_obj_t *s_alert_ok_lbl   = NULL;
static lv_obj_t *s_alert_no_btn   = NULL;
static uint32_t  s_last_alert_seq = 0;

/* ==================== Callbacks ==================== */

static void pc_dash_close_cb(lv_event_t *e) { (void)e; ui_proactive_close_pc_dash(); }
static void scenes_close_cb(lv_event_t *e)  { (void)e; ui_proactive_close_scenes(); }

static void open_scenes_from_dash_cb(lv_event_t *e)
{
    (void)e;
    ui_proactive_open_scenes();
}

static void scene_trigger_cb(lv_event_t *e)
{
    const char *sid = (const char *)lv_event_get_user_data(e);
    if (sid) proactive_os_trigger_scene(sid);
}

static void guard_toggle_cb(lv_event_t *e)
{
    (void)e;
    proactive_presence_t pr;
    proactive_os_get_presence(&pr);
    proactive_os_set_guard(!pr.guard_enabled);
}

static void pomo_btn_cb(lv_event_t *e)
{
    int mins = (int)(intptr_t)lv_event_get_user_data(e);
    proactive_os_start_pomodoro(mins);
}

static void add_drink_watcher_cb(lv_event_t *e)
{
    (void)e;
    proactive_os_add_watcher("timer", "喝水活动提醒", 20);
}

static void add_gpu_watcher_cb(lv_event_t *e)
{
    (void)e;
    proactive_os_add_watcher("gpu_idle", "RTX4060训练完工哨兵", 0);
}

static void alert_confirm_cb(lv_event_t *e)
{
    (void)e;
    proactive_alert_t al;
    proactive_os_get_alert(&al);
    if (al.type == PROACTIVE_ALERT_CONFIRM && al.confirm_id[0]) {
        proactive_os_confirm_alert(true);
    } else {
        proactive_os_dismiss_alert();
    }
    ui_anim_modal_close(s_alert_modal);
}

static void alert_cancel_cb(lv_event_t *e)
{
    (void)e;
    proactive_os_confirm_alert(false);
    ui_anim_modal_close(s_alert_modal);
}

static void swipe_back_dash_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (indev && lv_indev_get_gesture_dir(indev) == LV_DIR_RIGHT) {
        ui_proactive_close_pc_dash();
    }
}

static void swipe_back_scenes_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (indev && lv_indev_get_gesture_dir(indev) == LV_DIR_RIGHT) {
        ui_proactive_close_scenes();
    }
}

static lv_obj_t *mk_btn(lv_obj_t *parent, const char *txt, int32_t w, int32_t h,
                        uint32_t bg, uint32_t bd, uint32_t fg, const lv_font_t *font,
                        lv_event_cb_t cb, void *ud, lv_obj_t **out_lbl)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_border_width(b, bd ? 2 : 0, 0);
    if (bd) lv_obj_set_style_border_color(b, lv_color_hex(bd), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font ? font : ui_font_20(), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), 0);
    lv_obj_center(l);
    if (out_lbl) *out_lbl = l;
    return b;
}

/* ==================== Build View 1: AIDA64 Esports PC Telemetry Sub-Screen ==================== */

static lv_obj_t *mk_gauge_card(lv_obj_t *parent, const char *title, uint32_t accent_hex, uint32_t track_hex,
                               int32_t x, int32_t y, int32_t w, int32_t h,
                               lv_obj_t **out_arc, lv_obj_t **out_val, lv_obj_t **out_sub)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_style_radius(c, 26, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(c, 16, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(c);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, ui_font_20(), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(accent_hex), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 4, 0);

    lv_obj_t *arc = lv_arc_create(c);
    lv_obj_set_size(arc, 184, 184);
    lv_obj_align(arc, LV_ALIGN_CENTER, 0, -2);
    lv_arc_set_rotation(arc, 135);
    lv_arc_set_bg_angles(arc, 0, 270);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 0);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(track_hex), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(accent_hex), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);

    lv_obj_t *v = lv_label_create(arc);
    lv_label_set_text(v, "0%");
    lv_obj_set_style_text_font(v, ui_font_36(), 0);
    lv_obj_set_style_text_color(v, lv_color_hex(0x1B1F2E), 0);
    lv_obj_center(v);

    lv_obj_t *sub = lv_label_create(c);
    lv_label_set_text(sub, "等待电脑实时数据...");
    lv_obj_set_style_text_font(sub, ui_font_16(), 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(0x64748B), 0);
    lv_obj_align(sub, LV_ALIGN_BOTTOM_MID, 0, -2);

    if (out_arc) *out_arc = arc;
    if (out_val) *out_val = v;
    if (out_sub) *out_sub = sub;
    return c;
}

static void build_pc_dashboard(lv_obj_t *scr)
{
    s_pc_dash = lv_obj_create(scr);
    lv_obj_set_size(s_pc_dash, lv_pct(100), lv_pct(100));
    lv_obj_set_pos(s_pc_dash, 0, 0);
    /* Bright Pearl-Lavender Light Theme matching P4-Jarvis OS Desktop & Web Console */
    lv_obj_set_style_bg_color(s_pc_dash, lv_color_hex(0xF3F5FB), 0);
    lv_obj_set_style_bg_grad_color(s_pc_dash, lv_color_hex(0xF6EFFA), 0);
    lv_obj_set_style_bg_grad_dir(s_pc_dash, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_pc_dash, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pc_dash, 0, 0);
    lv_obj_set_style_radius(s_pc_dash, 0, 0);
    lv_obj_set_style_pad_all(s_pc_dash, 0, 0);
    lv_obj_remove_flag(s_pc_dash, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_pc_dash, swipe_back_dash_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_flag(s_pc_dash, LV_OBJ_FLAG_HIDDEN);

    /* Top Pearl White Header Bar (1236x56 at y=14) */
    lv_obj_t *hdr = lv_obj_create(s_pc_dash);
    lv_obj_set_size(hdr, 1236, 56);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_set_style_radius(hdr, 20, 0);
    lv_obj_set_style_bg_color(hdr, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(hdr, 1, 0);
    lv_obj_set_style_border_color(hdr, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_hor(hdr, 18, 0);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ttl = lv_label_create(hdr);
    lv_label_set_text(ttl, "AIDA64 电脑性能副屏");
    lv_obj_set_style_text_font(ttl, ui_font_24(), 0);
    lv_obj_set_style_text_color(ttl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(ttl, LV_ALIGN_LEFT_MID, 0, 0);

    s_pc_sub_lbl = lv_label_create(hdr);
    lv_label_set_text(s_pc_sub_lbl, "等待电脑 8765 网关推送实时数据...");
    lv_obj_set_style_text_font(s_pc_sub_lbl, ui_font_16(), 0);
    lv_obj_set_style_text_color(s_pc_sub_lbl, lv_color_hex(0x64748B), 0);
    lv_obj_align(s_pc_sub_lbl, LV_ALIGN_LEFT_MID, 252, 1);

    /* Right Pastel Capsule Scene Buttons + Back Button */
    mk_btn(hdr, "工作", 74, 36, 0xEEF2FF, 0x818CF8, 0x3730A3, ui_font_16(), scene_trigger_cb, (void *)"work", NULL);
    lv_obj_align(lv_obj_get_child(hdr, lv_obj_get_child_count(hdr) - 1), LV_ALIGN_RIGHT_MID, -310, 0);
    mk_btn(hdr, "摸鱼", 74, 36, 0xFFF0F6, 0xF9A8D4, 0xBE185D, ui_font_16(), scene_trigger_cb, (void *)"relax", NULL);
    lv_obj_align(lv_obj_get_child(hdr, lv_obj_get_child_count(hdr) - 1), LV_ALIGN_RIGHT_MID, -228, 0);
    mk_btn(hdr, "晚安", 74, 36, 0xF4F0FF, 0xC4B5FD, 0x6D28D9, ui_font_16(), scene_trigger_cb, (void *)"goodnight", NULL);
    lv_obj_align(lv_obj_get_child(hdr, lv_obj_get_child_count(hdr) - 1), LV_ALIGN_RIGHT_MID, -146, 0);

    lv_obj_t *bk = mk_btn(hdr, "返回桌面", 124, 38, 0xFFF1F3, 0xFDA4AF, 0xE11D48, ui_font_16(), pc_dash_close_cb, NULL, NULL);
    lv_obj_align(bk, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Row 1: 3 Pearl White Ring Gauge Cards (CPU / GPU / RAM) */
    mk_gauge_card(s_pc_dash, "CPU 处理器负载", 0x0284C7, 0xE0F2FE, 22,  84, 398, 294, &s_arc_cpu, &s_lbl_cpu_val, &s_lbl_cpu_sub);
    lv_obj_t *gpu_card = mk_gauge_card(s_pc_dash, "GPU 独立显卡", 0xEC3B83, 0xFCE7F3, 441, 84, 398, 294, &s_arc_gpu, &s_lbl_gpu_val, &s_lbl_gpu_sub);
    mk_gauge_card(s_pc_dash, "RAM 系统内存",   0x7C3AED, 0xEDE9FE, 860, 84, 398, 294, &s_arc_ram, &s_lbl_ram_val, &s_lbl_ram_sub);

    /* Extra VRAM bar inside GPU card */
    s_bar_vram = lv_bar_create(gpu_card);
    lv_obj_set_size(s_bar_vram, 240, 8);
    lv_bar_set_range(s_bar_vram, 0, 100);
    lv_bar_set_value(s_bar_vram, 15, LV_ANIM_OFF);
    lv_obj_align(s_bar_vram, LV_ALIGN_BOTTOM_MID, 0, -26);
    lv_obj_set_style_bg_color(s_bar_vram, lv_color_hex(0xFCE7F3), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar_vram, lv_color_hex(0xEC3B83), LV_PART_INDICATOR);

    /* Row 2 Left: Live Dual-Series CPU vs GPU Waveform Chart (790x388) */
    lv_obj_t *ccard = lv_obj_create(s_pc_dash);
    lv_obj_set_size(ccard, 790, 388);
    lv_obj_set_pos(ccard, 22, 394);
    lv_obj_set_style_radius(ccard, 26, 0);
    lv_obj_set_style_bg_color(ccard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(ccard, 1, 0);
    lv_obj_set_style_border_color(ccard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(ccard, 18, 0);
    lv_obj_remove_flag(ccard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ct = lv_label_create(ccard);
    lv_label_set_text(ct, "实时负载趋势图   [天蓝: CPU 占用 %]   [玫粉: GPU 占用 %]");
    lv_obj_set_style_text_font(ct, ui_font_20(), 0);
    lv_obj_set_style_text_color(ct, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(ct, LV_ALIGN_TOP_LEFT, 0, 0);

    s_pc_chart = lv_chart_create(ccard);
    lv_obj_set_size(s_pc_chart, 750, 314);
    lv_obj_align(s_pc_chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_chart_set_type(s_pc_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_pc_chart, 30);
    lv_chart_set_range(s_pc_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_div_line_count(s_pc_chart, 5, 6);
    lv_obj_set_style_bg_color(s_pc_chart, lv_color_hex(0xF8FAFC), 0);
    lv_obj_set_style_border_color(s_pc_chart, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_line_color(s_pc_chart, lv_color_hex(0xE2E8F0), LV_PART_MAIN);
    lv_obj_set_style_radius(s_pc_chart, 16, 0);
    lv_obj_set_style_line_width(s_pc_chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_width(s_pc_chart, 0, LV_PART_INDICATOR);
    lv_obj_set_style_height(s_pc_chart, 0, LV_PART_INDICATOR);

    s_ch_cpu = lv_chart_add_series(s_pc_chart, lv_color_hex(0x0284C7), LV_CHART_AXIS_PRIMARY_Y);
    s_ch_gpu = lv_chart_add_series(s_pc_chart, lv_color_hex(0xEC3B83), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(s_pc_chart, s_ch_cpu, 0);
    lv_chart_set_all_values(s_pc_chart, s_ch_gpu, 0);

    /* Row 2 Right Top: Real-Time PC Network Speed Card (426x150) */
    lv_obj_t *ncard = lv_obj_create(s_pc_dash);
    lv_obj_set_size(ncard, 426, 150);
    lv_obj_set_pos(ncard, 832, 394);
    lv_obj_set_style_radius(ncard, 26, 0);
    lv_obj_set_style_bg_color(ncard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(ncard, 1, 0);
    lv_obj_set_style_border_color(ncard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(ncard, 18, 0);
    lv_obj_remove_flag(ncard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *nt = lv_label_create(ncard);
    lv_label_set_text(nt, "实时网络吞吐 (Windows 电脑)");
    lv_obj_set_style_text_font(nt, ui_font_16(), 0);
    lv_obj_set_style_text_color(nt, lv_color_hex(0x64748B), 0);
    lv_obj_align(nt, LV_ALIGN_TOP_LEFT, 0, 0);

    s_lbl_net_dn = lv_label_create(ncard);
    lv_label_set_text(s_lbl_net_dn, "下载: 0.0 KB/s");
    lv_obj_set_style_text_font(s_lbl_net_dn, ui_font_28(), 0);
    lv_obj_set_style_text_color(s_lbl_net_dn, lv_color_hex(0x16A34A), 0);
    lv_obj_align(s_lbl_net_dn, LV_ALIGN_TOP_LEFT, 0, 34);

    s_lbl_net_up = lv_label_create(ncard);
    lv_label_set_text(s_lbl_net_up, "上传: 0.0 KB/s");
    lv_obj_set_style_text_font(s_lbl_net_up, ui_font_24(), 0);
    lv_obj_set_style_text_color(s_lbl_net_up, lv_color_hex(0xD97706), 0);
    lv_obj_align(s_lbl_net_up, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    /* Row 2 Right Bottom: Foreground Window & Board Status Card (426x222) */
    lv_obj_t *icard = lv_obj_create(s_pc_dash);
    lv_obj_set_size(icard, 426, 222);
    lv_obj_set_pos(icard, 832, 560);
    lv_obj_set_style_radius(icard, 26, 0);
    lv_obj_set_style_bg_color(icard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(icard, 1, 0);
    lv_obj_set_style_border_color(icard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(icard, 18, 0);
    lv_obj_remove_flag(icard, LV_OBJ_FLAG_SCROLLABLE);

    s_lbl_pc_info = lv_label_create(icard);
    lv_obj_set_width(s_lbl_pc_info, 386);
    lv_label_set_long_mode(s_lbl_pc_info, LV_LABEL_LONG_WRAP);
    lv_label_set_text(s_lbl_pc_info, "电脑前台: 等待连接\n小P 芯片: --°C | -- FPS\n提示: 喊「你好小智」随时唤起 AI");
    lv_obj_set_style_text_font(s_lbl_pc_info, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_lbl_pc_info, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_text_line_space(s_lbl_pc_info, 6, 0);
    lv_obj_align(s_lbl_pc_info, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *sc_btn = mk_btn(icard, "打开四端场景流台", 386, 48, 0xEC3B83, 0xEC3B83, 0xFFFFFF,
                              ui_font_20(), open_scenes_from_dash_cb, NULL, NULL);
    lv_obj_align(sc_btn, LV_ALIGN_BOTTOM_MID, 0, 0);
}

/* ==================== Build View 2: Stream Deck Scenes + Presence Guard + Pomodoro ==================== */

static void build_scene_studio(lv_obj_t *scr)
{
    s_scene_modal = lv_obj_create(scr);
    lv_obj_set_size(s_scene_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(s_scene_modal);
    lv_obj_set_style_bg_color(s_scene_modal, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_bg_opa(s_scene_modal, LV_OPA_50, 0);
    lv_obj_set_style_border_width(s_scene_modal, 0, 0);
    lv_obj_set_style_radius(s_scene_modal, 0, 0);
    lv_obj_remove_flag(s_scene_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_scene_modal, swipe_back_scenes_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_flag(s_scene_modal, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *card = lv_obj_create(s_scene_modal);
    lv_obj_set_size(card, 1188, 720);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0xF8F9FD), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_radius(card, 28, 0);
    lv_obj_set_style_pad_all(card, 22, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(card, swipe_back_scenes_cb, LV_EVENT_GESTURE, NULL);

    /* Header */
    lv_obj_t *hdr = lv_obj_create(card);
    lv_obj_set_size(hdr, 1140, 56);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *tl = lv_label_create(hdr);
    lv_label_set_text(tl, "Jarvis 主动场景流台 & 视觉存在守护");
    lv_obj_set_style_text_font(tl, ui_font_28(), 0);
    lv_obj_set_style_text_color(tl, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(tl, LV_ALIGN_LEFT_MID, 0, -10);

    lv_obj_t *sl = lv_label_create(hdr);
    lv_label_set_text(sl, "一键联动 Windows 电脑 + 华为平板 + 小P 大屏 + 音乐 · 右滑返回桌面");
    lv_obj_set_style_text_font(sl, ui_font_16(), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(0x666E80), 0);
    lv_obj_align(sl, LV_ALIGN_LEFT_MID, 0, 16);

    lv_obj_t *cbtn = mk_btn(hdr, "返回桌面", 128, 44, 0xFFF1F3, 0xFDA4AF, 0xE11D48, ui_font_20(), scenes_close_cb, NULL, NULL);
    lv_obj_align(cbtn, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 4 Giant Stream Deck Four-Device Scene Cards (y=72, h=330) */
    typedef struct {
        const char *id;
        const char *badge;
        const char *title;
        const char *desc;
        uint32_t bg;
        uint32_t bd;
        uint32_t fg;
    } sc_def_t;

    static const sc_def_t scenes[4] = {
        { "work",      "科研", "一键工作模式", "电脑打开工作区与\n项目管理平台\n+ 25分专注番茄钟\n+ 播放专注轻音乐", 0xEEF2FF, 0x818CF8, 0x3730A3 },
        { "relax",     "刷剧", "一键摸鱼模式", "华为平板直开B站\n+ 电脑一键静音\n+ 小P切换柔和\n氛围待机屏保",       0xFFF0F6, 0xF472B6, 0xBE185D },
        { "goodnight", "晚安", "一键晚安模式", "电脑息屏休眠\n+ 华为平板锁屏\n+ 15分助眠纯音乐\n+ 24%护眼时钟",   0xF5F0FF, 0xA78BFA, 0x6D28D9 },
        { "care_msg",  "关心", "一键关心宝宝", "自动查郑州实时气温\n+ 拟好贴心加衣文案\n+ 大屏弹窗确认\n确认后再发微信", 0xFEF2F2, 0xFB7185, 0xE11D48 },
    };

    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = lv_button_create(card);
        lv_obj_set_size(b, 272, 326);
        lv_obj_set_pos(b, i * 289, 74);
        lv_obj_set_style_radius(b, 26, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(scenes[i].bg), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(scenes[i].bd), 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 18, 0);
        lv_obj_add_event_cb(b, scene_trigger_cb, LV_EVENT_CLICKED, (void *)scenes[i].id);

        lv_obj_t *pill = lv_obj_create(b);
        lv_obj_set_size(pill, 72, 36);
        lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 6);
        lv_obj_set_style_radius(pill, 18, 0);
        lv_obj_set_style_bg_color(pill, lv_color_hex(scenes[i].fg), 0);
        lv_obj_set_style_border_width(pill, 0, 0);
        lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *pl = lv_label_create(pill);
        lv_label_set_text(pl, scenes[i].badge);
        lv_obj_set_style_text_font(pl, ui_font_20(), 0);
        lv_obj_set_style_text_color(pl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_center(pl);

        lv_obj_t *st = lv_label_create(b);
        lv_label_set_text(st, scenes[i].title);
        lv_obj_set_style_text_font(st, ui_font_24(), 0);
        lv_obj_set_style_text_color(st, lv_color_hex(scenes[i].fg), 0);
        lv_obj_align(st, LV_ALIGN_TOP_MID, 0, 64);

        lv_obj_t *sd = lv_label_create(b);
        lv_obj_set_width(sd, 232);
        lv_label_set_long_mode(sd, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(sd, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(sd, scenes[i].desc);
        lv_obj_set_style_text_font(sd, ui_font_20(), 0);
        lv_obj_set_style_text_color(sd, lv_color_hex(0x475569), 0);
        lv_obj_set_style_text_line_space(sd, 6, 0);
        lv_obj_align(sd, LV_ALIGN_BOTTOM_MID, 0, -14);
    }

    /* Bottom Left: Visual Presence & Privacy Guard Card (560x246) */
    lv_obj_t *gcard = lv_obj_create(card);
    lv_obj_set_size(gcard, 560, 246);
    lv_obj_set_pos(gcard, 0, 424);
    lv_obj_set_style_radius(gcard, 24, 0);
    lv_obj_set_style_bg_color(gcard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(gcard, 1, 0);
    lv_obj_set_style_border_color(gcard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(gcard, 20, 0);
    lv_obj_remove_flag(gcard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *gt = lv_label_create(gcard);
    lv_label_set_text(gt, "视觉存在感知守护 (ESP-WHO 本地隐私)");
    lv_obj_set_style_text_font(gt, ui_font_24(), 0);
    lv_obj_set_style_text_color(gt, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(gt, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *gd = lv_label_create(gcard);
    lv_obj_set_width(gd, 516);
    lv_label_set_long_mode(gd, LV_LABEL_LONG_WRAP);
    lv_label_set_text(gd, "人来自动亮屏迎宾 · 离座60秒自动锁电脑屏 · 陌生人靠近静默抓拍存卡 · 久坐50分健康提醒");
    lv_obj_set_style_text_font(gd, ui_font_16(), 0);
    lv_obj_set_style_text_color(gd, lv_color_hex(0x64748B), 0);
    lv_obj_align(gd, LV_ALIGN_TOP_LEFT, 0, 38);

    s_guard_note_lbl = lv_label_create(gcard);
    lv_label_set_text(s_guard_note_lbl, "存在感知守护待机中");
    lv_obj_set_style_text_font(s_guard_note_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_guard_note_lbl, lv_color_hex(0x6D28D9), 0);
    lv_obj_align(s_guard_note_lbl, LV_ALIGN_LEFT_MID, 0, 16);

    s_guard_btn = mk_btn(gcard, "开启视觉存在守护", 516, 54, 0xF5F0FF, 0x8B5CF6, 0x6D28D9,
                         ui_font_20(), guard_toggle_cb, NULL, &s_guard_btn_lbl);
    lv_obj_align(s_guard_btn, LV_ALIGN_BOTTOM_MID, 0, 0);

    /* Bottom Right: Focus Pomodoro Coach Card (560x246) */
    lv_obj_t *pcard = lv_obj_create(card);
    lv_obj_set_size(pcard, 560, 246);
    lv_obj_set_pos(pcard, 580, 424);
    lv_obj_set_style_radius(pcard, 24, 0);
    lv_obj_set_style_bg_color(pcard, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(pcard, 1, 0);
    lv_obj_set_style_border_color(pcard, lv_color_hex(0xE4E8F2), 0);
    lv_obj_set_style_pad_all(pcard, 20, 0);
    lv_obj_remove_flag(pcard, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *pt = lv_label_create(pcard);
    lv_label_set_text(pt, "沉浸专注番茄钟 (Focus Coach)");
    lv_obj_set_style_text_font(pt, ui_font_24(), 0);
    lv_obj_set_style_text_color(pt, lv_color_hex(0x1B1F2E), 0);
    lv_obj_align(pt, LV_ALIGN_TOP_LEFT, 0, 0);

    s_pomo_time_lbl = lv_label_create(pcard);
    lv_label_set_text(s_pomo_time_lbl, "25:00");
    lv_obj_set_style_text_font(s_pomo_time_lbl, ui_font_36(), 0);
    lv_obj_set_style_text_color(s_pomo_time_lbl, lv_color_hex(0xEC3B83), 0);
    lv_obj_align(s_pomo_time_lbl, LV_ALIGN_TOP_LEFT, 6, 48);

    s_pomo_note_lbl = lv_label_create(pcard);
    lv_label_set_text(s_pomo_note_lbl, "选择时长一键进入专注状态");
    lv_obj_set_style_text_font(s_pomo_note_lbl, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_pomo_note_lbl, lv_color_hex(0x64748B), 0);
    lv_obj_align(s_pomo_note_lbl, LV_ALIGN_TOP_LEFT, 150, 62);

    lv_obj_t *prow = lv_obj_create(pcard);
    lv_obj_set_size(prow, 516, 56);
    lv_obj_align(prow, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(prow, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(prow, 0, 0);
    lv_obj_set_style_pad_all(prow, 0, 0);
    lv_obj_set_flex_flow(prow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(prow, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(prow, LV_OBJ_FLAG_SCROLLABLE);

    mk_btn(prow, "25分番茄",   122, 52, 0xEC3B83, 0,        0xFFFFFF, ui_font_16(), pomo_btn_cb, (void *)(intptr_t)25, NULL);
    mk_btn(prow, "20分喝水",   122, 52, 0xEEF6FF, 0x3B82F6, 0x1D4ED8, ui_font_16(), add_drink_watcher_cb, NULL, NULL);
    mk_btn(prow, "GPU哨兵",    122, 52, 0xF4F0FF, 0x8B5CF6, 0x6D28D9, ui_font_16(), add_gpu_watcher_cb, NULL, NULL);
    mk_btn(prow, "停止重置",   122, 52, 0xF3F5FA, 0xDCE2EF, 0x5D6578, ui_font_16(), pomo_btn_cb, (void *)(intptr_t)0,  NULL);
}

/* ==================== Build View 3: Proactive Watchdog Alert & Confirm Overlay ==================== */

static void build_alert_overlay(lv_obj_t *scr)
{
    s_alert_modal = lv_obj_create(scr);
    lv_obj_set_size(s_alert_modal, lv_pct(100), lv_pct(100));
    lv_obj_center(s_alert_modal);
    lv_obj_set_style_bg_color(s_alert_modal, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(s_alert_modal, LV_OPA_60, 0);
    lv_obj_set_style_border_width(s_alert_modal, 0, 0);
    lv_obj_set_style_radius(s_alert_modal, 0, 0);
    lv_obj_remove_flag(s_alert_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_alert_modal, LV_OBJ_FLAG_HIDDEN);

    s_alert_card = lv_obj_create(s_alert_modal);
    lv_obj_set_size(s_alert_card, 680, 340);
    lv_obj_center(s_alert_card);
    lv_obj_set_style_radius(s_alert_card, 28, 0);
    lv_obj_set_style_bg_color(s_alert_card, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(s_alert_card, 3, 0);
    lv_obj_set_style_border_color(s_alert_card, lv_color_hex(0xEC3B83), 0);
    lv_obj_set_style_pad_all(s_alert_card, 28, 0);
    lv_obj_remove_flag(s_alert_card, LV_OBJ_FLAG_SCROLLABLE);

    s_alert_title = lv_label_create(s_alert_card);
    lv_label_set_text(s_alert_title, "小P 主动提醒");
    lv_obj_set_style_text_font(s_alert_title, ui_font_28(), 0);
    lv_obj_set_style_text_color(s_alert_title, lv_color_hex(0xEC3B83), 0);
    lv_obj_align(s_alert_title, LV_ALIGN_TOP_LEFT, 0, 0);

    s_alert_body = lv_label_create(s_alert_card);
    lv_obj_set_width(s_alert_body, 620);
    lv_label_set_long_mode(s_alert_body, LV_LABEL_LONG_WRAP);
    lv_label_set_text(s_alert_body, "");
    lv_obj_set_style_text_font(s_alert_body, ui_font_20(), 0);
    lv_obj_set_style_text_color(s_alert_body, lv_color_hex(0x1B1F2E), 0);
    lv_obj_set_style_text_line_space(s_alert_body, 8, 0);
    lv_obj_align(s_alert_body, LV_ALIGN_TOP_LEFT, 0, 56);

    s_alert_ok_btn = mk_btn(s_alert_card, "知道了", 276, 56, 0x16A34A, 0, 0xFFFFFF,
                            ui_font_20(), alert_confirm_cb, NULL, &s_alert_ok_lbl);
    lv_obj_align(s_alert_ok_btn, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    s_alert_no_btn = mk_btn(s_alert_card, "取消不发", 276, 56, 0xFFF1F3, 0xFDA4AF, 0xE11D48,
                            ui_font_20(), alert_cancel_cb, NULL, NULL);
    lv_obj_align(s_alert_no_btn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

/* ==================== Public API ==================== */

void ui_proactive_build(lv_obj_t *scr, void (*close_all_modals_cb)(void))
{
    s_close_others = close_all_modals_cb;
    build_pc_dashboard(scr);
    build_scene_studio(scr);
    build_alert_overlay(scr);
}

void ui_proactive_open_pc_dash(void)
{
    if (s_close_others) s_close_others();
    ui_proactive_close_scenes();
    ui_anim_modal_open(s_pc_dash);
}

void ui_proactive_close_pc_dash(void)  { ui_anim_modal_close(s_pc_dash); }
bool ui_proactive_is_pc_dash_open(void){ return s_pc_dash && !lv_obj_has_flag(s_pc_dash, LV_OBJ_FLAG_HIDDEN); }

void ui_proactive_open_scenes(void)
{
    if (s_close_others) s_close_others();
    ui_proactive_close_pc_dash();
    ui_anim_modal_open(s_scene_modal);
}

void ui_proactive_close_scenes(void)   { ui_anim_modal_close(s_scene_modal); }
bool ui_proactive_is_scenes_open(void) { return s_scene_modal && !lv_obj_has_flag(s_scene_modal, LV_OBJ_FLAG_HIDDEN); }

void ui_proactive_close_all(void)
{
    if (s_pc_dash && !lv_obj_has_flag(s_pc_dash, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_pc_dash, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_scene_modal && !lv_obj_has_flag(s_scene_modal, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_scene_modal, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_proactive_any_open(void)
{
    return ui_proactive_is_pc_dash_open() || ui_proactive_is_scenes_open();
}

void ui_proactive_tick(float p4_temp_c, uint32_t p4_fps)
{
    /* 1. Always check for new Proactive Watchdog / Confirm-to-Send alerts */
    proactive_alert_t al;
    proactive_os_get_alert(&al);
    if (al.seq != s_last_alert_seq) {
        s_last_alert_seq = al.seq;
        if (al.active && s_alert_modal) {
            bool is_confirm = (al.type == PROACTIVE_ALERT_CONFIRM);
            uint32_t col = is_confirm ? 0xEC3B83 : (al.type == PROACTIVE_ALERT_SECURITY ? 0xD97706 : 0x16A34A);
            lv_obj_set_style_border_color(s_alert_card, lv_color_hex(col), 0);
            lv_obj_set_style_text_color(s_alert_title, lv_color_hex(col), 0);
            lv_label_set_text(s_alert_title, al.title);
            lv_label_set_text(s_alert_body, al.message);
            if (is_confirm) {
                lv_label_set_text(s_alert_ok_lbl, "确认立即发送");
                lv_obj_remove_flag(s_alert_no_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_width(s_alert_ok_btn, 290);
                lv_obj_align(s_alert_ok_btn, LV_ALIGN_BOTTOM_LEFT, 0, 0);
            } else {
                lv_label_set_text(s_alert_ok_lbl, "收到，知道了");
                lv_obj_add_flag(s_alert_no_btn, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_width(s_alert_ok_btn, 360);
                lv_obj_align(s_alert_ok_btn, LV_ALIGN_BOTTOM_MID, 0, 0);
            }
            ui_anim_modal_open(s_alert_modal);
        }
    }

    /* 2. Feed AIDA64 PC Telemetry Chart & Gauges whenever fresh data arrives */
    pc_telemetry_t pc;
    proactive_os_get_pc_telemetry(&pc);
    if (pc.update_seq != s_last_pc_seq && s_pc_chart && s_ch_cpu && s_ch_gpu) {
        s_last_pc_seq = pc.update_seq;
        lv_chart_set_next_value(s_pc_chart, s_ch_cpu, pc.cpu_pct);
        lv_chart_set_next_value(s_pc_chart, s_ch_gpu, pc.gpu_pct);
    }

    if (ui_proactive_is_pc_dash_open()) {
        char buf[160];
        if (pc.online) {
            snprintf(buf, sizeof(buf), "%s · 实时同步中", pc.gpu_name[0] ? pc.gpu_name : "Windows PC");
            lv_obj_set_style_text_color(s_pc_sub_lbl, lv_color_hex(0x16A34A), 0);
        } else {
            snprintf(buf, sizeof(buf), "等待电脑 8765 网关推送实时数据...");
            lv_obj_set_style_text_color(s_pc_sub_lbl, lv_color_hex(0x64748B), 0);
        }
        lv_label_set_text(s_pc_sub_lbl, buf);

        lv_arc_set_value(s_arc_cpu, pc.cpu_pct);
        snprintf(buf, sizeof(buf), "%d%%", pc.cpu_pct);
        lv_label_set_text(s_lbl_cpu_val, buf);
        snprintf(buf, sizeof(buf), pc.cpu_temp_c > 0 ? "CPU 负载 | 温度 %d°C" : "Windows CPU 实时占用", pc.cpu_temp_c);
        lv_label_set_text(s_lbl_cpu_sub, buf);

        lv_arc_set_value(s_arc_gpu, pc.gpu_pct);
        snprintf(buf, sizeof(buf), "%d%%", pc.gpu_pct);
        lv_label_set_text(s_lbl_gpu_val, buf);
        int vram_pct = (pc.gpu_vram_total_mb > 0) ? (pc.gpu_vram_used_mb * 100 / pc.gpu_vram_total_mb) : 0;
        lv_bar_set_value(s_bar_vram, vram_pct, LV_ANIM_OFF);
        snprintf(buf, sizeof(buf), "%d°C | 显存 %.1f / %.1f GB",
                 pc.gpu_temp_c, (float)pc.gpu_vram_used_mb / 1024.0f, (float)pc.gpu_vram_total_mb / 1024.0f);
        lv_label_set_text(s_lbl_gpu_sub, buf);

        lv_arc_set_value(s_arc_ram, pc.ram_pct);
        snprintf(buf, sizeof(buf), "%d%%", pc.ram_pct);
        lv_label_set_text(s_lbl_ram_val, buf);
        snprintf(buf, sizeof(buf), "已用 %.1f GB / 共 %.1f GB", (double)pc.ram_used_gb, (double)pc.ram_total_gb);
        lv_label_set_text(s_lbl_ram_sub, buf);

        if (pc.net_down_kbps >= 1024.0f) {
            snprintf(buf, sizeof(buf), "下载: %.2f MB/s", (double)(pc.net_down_kbps / 1024.0f));
        } else {
            snprintf(buf, sizeof(buf), "下载: %.1f KB/s", (double)pc.net_down_kbps);
        }
        lv_label_set_text(s_lbl_net_dn, buf);

        if (pc.net_up_kbps >= 1024.0f) {
            snprintf(buf, sizeof(buf), "上传: %.2f MB/s", (double)(pc.net_up_kbps / 1024.0f));
        } else {
            snprintf(buf, sizeof(buf), "上传: %.1f KB/s", (double)pc.net_up_kbps);
        }
        lv_label_set_text(s_lbl_net_up, buf);

        proactive_presence_t pr;
        proactive_os_get_presence(&pr);
        snprintf(buf, sizeof(buf),
                 "前台: %.26s\n"
                 "长期记忆 %d条 | 活跃哨兵 %d个\n"
                 "小P: %.1f°C · %luFPS | 番茄 %02lu:%02lu",
                 pc.active_app[0] ? pc.active_app : "--",
                 pc.mem_count, pc.watcher_count,
                 (double)p4_temp_c, (unsigned long)p4_fps,
                 (unsigned long)(pr.pomodoro_rem_sec / 60U),
                 (unsigned long)(pr.pomodoro_rem_sec % 60U));
        lv_label_set_text(s_lbl_pc_info, buf);
    }

    /* 3. Sync Scene Studio Presence Guard & Pomodoro when open */
    if (ui_proactive_is_scenes_open()) {
        proactive_presence_t pr;
        proactive_os_get_presence(&pr);

        lv_label_set_text(s_guard_note_lbl, pr.status_note);
        lv_label_set_text(s_guard_btn_lbl, pr.guard_enabled ? "存在感知守护运行中（点击暂停）" : "开启视觉存在感知守护");
        lv_obj_set_style_bg_color(s_guard_btn, lv_color_hex(pr.guard_enabled ? 0x16A34A : 0xF5F0FF), 0);
        lv_obj_set_style_border_color(s_guard_btn, lv_color_hex(pr.guard_enabled ? 0x16A34A : 0x8B5CF6), 0);
        lv_obj_set_style_text_color(s_guard_btn_lbl, lv_color_hex(pr.guard_enabled ? 0xFFFFFF : 0x6D28D9), 0);

        char tbuf[24];
        if (pr.pomodoro_active) {
            snprintf(tbuf, sizeof(tbuf), "%02lu:%02lu",
                     (unsigned long)(pr.pomodoro_rem_sec / 60U),
                     (unsigned long)(pr.pomodoro_rem_sec % 60U));
            lv_label_set_text(s_pomo_time_lbl, tbuf);
            lv_label_set_text(s_pomo_note_lbl, "专注倒计时进行中，加油！");
        } else {
            lv_label_set_text(s_pomo_time_lbl, "25:00");
            lv_label_set_text(s_pomo_note_lbl, "选择时长一键开启专注学习/科研");
        }
    }
}
