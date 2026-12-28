#include "mcp_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "cJSON.h"

#include "ai_brain.h"
#include "audio_engine.h"
#include "offline_sr.h"
#include "camera_engine.h"
#include "face_who.h"
#include "muse_ble_relay.h"
#include "net_manager.h"
#include "proactive_os.h"
#include "rf_radar.h"
#include "web_portal.h"

static const char *TAG = "XIAOZHI_MCP";
static mcp_hw_callbacks_t s_hw = {0};

#define MCP_TOOL_COUNT 20

void mcp_server_init(const mcp_hw_callbacks_t *cbs)
{
    if (cbs) {
        s_hw = *cbs;
    }
    ESP_LOGI(TAG, "Xiaozhi-compatible JSON-RPC 2.0 MCP Server initialized (%d hardware tools)", MCP_TOOL_COUNT);
}

int mcp_server_get_tool_count(void)
{
    return MCP_TOOL_COUNT;
}

/* ==================== Schema Builder Helpers ==================== */

static cJSON *make_tool_schema(const char *name, const char *desc, cJSON *props, const char **req_keys, int req_cnt)
{
    cJSON *tool = cJSON_CreateObject();
    cJSON_AddStringToObject(tool, "name", name);
    cJSON_AddStringToObject(tool, "description", desc);

    cJSON *schema = cJSON_CreateObject();
    cJSON_AddStringToObject(schema, "type", "object");
    cJSON_AddItemToObject(schema, "properties", props ? props : cJSON_CreateObject());
    if (req_keys && req_cnt > 0) {
        cJSON *req = cJSON_CreateArray();
        for (int i = 0; i < req_cnt; i++) {
            cJSON_AddItemToArray(req, cJSON_CreateString(req_keys[i]));
        }
        cJSON_AddItemToObject(schema, "required", req);
    }
    cJSON_AddItemToObject(tool, "inputSchema", schema);
    return tool;
}

static cJSON *prop_int(const char *desc, int min_v, int max_v)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", "integer");
    cJSON_AddStringToObject(p, "description", desc);
    cJSON_AddNumberToObject(p, "minimum", min_v);
    cJSON_AddNumberToObject(p, "maximum", max_v);
    return p;
}

static cJSON *prop_bool(const char *desc)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", "boolean");
    cJSON_AddStringToObject(p, "description", desc);
    return p;
}

static cJSON *prop_str(const char *desc)
{
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", "string");
    cJSON_AddStringToObject(p, "description", desc);
    return p;
}

static cJSON *build_tools_array(void)
{
    cJSON *arr = cJSON_CreateArray();

    /* 1. self.get_device_status */
    cJSON_AddItemToArray(arr, make_tool_schema(
        "self.get_device_status",
        "获取 ESP32-P4 开发板实时完整状态（Wi-Fi/IP/内存、喇叭音量、10.1寸屏幕亮度、摄像头、ESP-WHO人脸识别状态、ESP32-S3 4G雷达状态、AI引擎与挡位）",
        NULL, NULL, 0));

    /* 2. self.screen.set_brightness */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "brightness", prop_int("10.1寸屏背光亮度 (15-100)", 15, 100));
        const char *req[] = {"brightness"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.screen.set_brightness",
            "调节 ESP32-P4 10.1寸 MIPI-DSI 屏幕亮度 (15-100)",
            p, req, 1));
    }

    /* 3. self.screen.set_expression */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "mode", prop_str("表情状态: idle(待机) | listen(聆听) | think(思考) | vision(视觉)"));
        const char *req[] = {"mode"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.screen.set_expression",
            "切换小P / Meta Muse 大屏情绪与工作状态显示",
            p, req, 1));
    }

    /* 4. self.audio_speaker.set_volume */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "volume", prop_int("ES8311 板载8欧喇叭音量 (0-100)", 0, 100));
        const char *req[] = {"volume"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.audio_speaker.set_volume",
            "调节 ESP32-P4 板载 ES8311 8欧2W 扬声器音量 (0-100)",
            p, req, 1));
    }

    /* 5. self.audio_speaker.play_tone */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "tone", prop_str("提示音类型: chime(科幻提示音) | scale(8音阶测试) | stop(停止播放)"));
        const char *req[] = {"tone"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.audio_speaker.play_tone",
            "在板载喇叭上播放科幻提示音、8音阶自检音或停止发声",
            p, req, 1));
    }

    /* 6. self.camera.take_photo */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "play_sfx", prop_bool("拍照时是否播放快门音效，默认 true"));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.camera.take_photo",
            "触发 OV5647 摄像头与硬件 JPEG 编码器抓拍实时照片",
            p, NULL, 0));
    }

    /* 7. self.vision.get_face_status */
    cJSON_AddItemToArray(arr, make_tool_schema(
        "self.vision.get_face_status",
        "查询 ESP-WHO (ESP-DL PIE SIMD) 实时人脸检测与人脸识别结果（人脸数、识别出的主人ID、相似度、已录入人脸数量、推理耗时）",
        NULL, NULL, 0));

    /* 8. self.vision.set_face_ai */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "enable", prop_bool("是否开启实时人脸检测"));
        cJSON_AddItemToObject(p, "recognize", prop_bool("是否同时开启 MobileFaceNet 人脸身份识别，默认 true"));
        const char *req[] = {"enable"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.vision.set_face_ai",
            "开启或关闭 ESP-WHO 板载离线人脸检测与人脸识别引擎",
            p, req, 1));
    }

    /* 9. self.vision.enroll_face */
    cJSON_AddItemToArray(arr, make_tool_schema(
        "self.vision.enroll_face",
        "使用 ESP-WHO MobileFaceNet 录入当前摄像头前的人脸特征到本地 Flash 数据库",
        NULL, NULL, 0));

    /* 10. self.vision.clear_faces */
    cJSON_AddItemToArray(arr, make_tool_schema(
        "self.vision.clear_faces",
        "清空本地 Flash 中所有已录入的 ESP-WHO 人脸身份数据",
        NULL, NULL, 0));

    /* 11. self.ai.set_engine */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "engine", prop_str("可选，切换引擎: xiaop | muse"));
        cJSON_AddItemToObject(p, "target", prop_str("可选，切换控制挡位: pc | phone | auto"));
        cJSON_AddItemToObject(p, "handsfree", prop_bool("可选，开启或关闭免按键声控唤醒"));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.ai.set_engine",
            "切换小P / Meta Muse AI 引擎、电脑/平板/任意控制挡位及声控唤醒开关",
            p, NULL, 0));
    }

    /* 12. self.rf_radar.scan */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "mode", prop_str("扫描模式: wifi | ble | lte_all | lte_b1 | lte_b3 | lte_b40 | lte_b41 | lte_selftest"));
        const char *req[] = {"mode"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.rf_radar.scan",
            "启动 Wi-Fi 6 信道频谱扫描、BLE 5.0 蓝牙雷达扫描或 ESP32-S3 NoModem 4G LTE 基站扫描",
            p, req, 1));
    }

    /* 13. self.audio.set_wakeword */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "word", prop_str("板载 0ms 离线唤醒词: nihaoxiaozhi(你好小智) | jarvis(Jarvis) | hilexin(Hi LeXin)"));
        const char *req[] = {"word"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.audio.set_wakeword",
            "切换 ESP-SR WakeNet9 板载 0ms 离线唤醒词（你好小智 / Jarvis / Hi LeXin）",
            p, req, 1));
    }

    /* 14. self.network.start_dpp_qr */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "enable", prop_bool("true 开启大屏 DPP 扫码配网二维码，false 关闭"));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.network.start_dpp_qr",
            "在 10.1 寸大屏弹出或关闭 Wi-Fi Easy Connect (DPP) 扫码配网二维码",
            p, NULL, 0));
    }

    /* 15. self.camera.set_isp_preset */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "preset", prop_int("ESP32-P4 硬件 ISP 滤镜预设: 0=标准自然, 1=电影通透, 2=夜景降噪, 3=文档锐化", 0, 3));
        const char *req[] = {"preset"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.camera.set_isp_preset",
            "切换 ESP32-P4 硬件 ISP (BF双边降噪 + 硬件锐化 + 色彩对比) 专业画质预设",
            p, req, 1));
    }

    /* 16. self.screen.set_standby */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "enable", prop_bool("true 进入极简低亮度待机时钟屏保，false 唤醒恢复桌面"));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.screen.set_standby",
            "控制 10.1 寸大屏进入或退出 StandBy 极简待机时钟屏保",
            p, NULL, 0));
    }

    /* 17. self.ui.set_dark_mode */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "enable", prop_bool("true 切换深色护眼主题，false 恢复珠光白浅色主题"));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.ui.set_dark_mode",
            "一键切换 10.1 寸桌面夜间深色护眼模式或珠光白浅色模式",
            p, NULL, 0));
    }

    /* 18. self.screen.open_pc_dashboard */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "enable", prop_bool("true 打开 10.1 寸 AIDA64 电脑性能电竞副屏，false 返回桌面"));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.screen.open_pc_dashboard",
            "将 10.1 寸大屏一键切换为电脑 CPU/GPU/内存/网速 AIDA64 电竞性能副屏",
            p, NULL, 0));
    }

    /* 19. self.proactive.set_presence_guard */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "enable", prop_bool("是否开启 ESP-WHO 视觉存在感知（人来亮屏迎宾、人走锁屏防窥）"));
        cJSON_AddItemToObject(p, "pomodoro_min", prop_int("专注番茄钟分钟数（0=停止，25/50=开启倒计时）", 0, 120));
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.proactive.set_presence_guard",
            "控制 ESP-WHO 视觉存在感知防窥守护与专注学习番茄钟",
            p, NULL, 0));
    }

    /* 20. self.proactive.notify */
    {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddItemToObject(p, "title", prop_str("通知标题（如：4090训练完成 / 喝水提醒）"));
        cJSON_AddItemToObject(p, "message", prop_str("大屏主动弹窗正文内容"));
        const char *req[] = {"title", "message"};
        cJSON_AddItemToArray(arr, make_tool_schema(
            "self.proactive.notify",
            "向 10.1 寸大屏主动推送弹窗通知卡片并播放提醒音效",
            p, req, 2));
    }

    return arr;
}

/* ==================== Tool Execution Dispatcher ==================== */

static bool execute_mcp_tool(const char *name, const cJSON *args, char *out_text, size_t out_sz)
{
    if (!name || !out_text || out_sz < 16) return false;

    if (strcmp(name, "self.get_device_status") == 0) {
        net_status_t nst; net_manager_get_status(&nst);
        audio_status_t ast; audio_engine_get_status(&ast);
        camera_status_t cst; camera_engine_get_status(&cst);
        face_who_status_t fst; face_who_get_status(&fst);
        ai_status_t aist; ai_brain_get_status(&aist);
        rf_lte_status_t lte; rf_radar_lte_get_status(&lte);

        float psram_mb = (float)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / (1024.0f * 1024.0f);
        unsigned iram_kb = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
        int bright = s_hw.get_brightness ? s_hw.get_brightness() : 60;
        const char *eng = (ai_brain_get_engine_mode() == AI_ENGINE_MUSE) ? "muse" : "xiaop";
        ai_control_target_t tg = ai_brain_get_control_target();
        const char *tg_s = (tg == AI_TARGET_PC) ? "pc" : (tg == AI_TARGET_PHONE ? "phone" : "auto");

        snprintf(out_text, out_sz,
                 "{\"wifi_ip\":\"%s\",\"wifi_rssi\":%d,\"c6_fw\":\"%s\",\"psram_free_mb\":%.1f,\"iram_free_kb\":%u,"
                 "\"chip_temp_c\":%.1f,\"ui_fps\":%lu,\"brightness\":%d,\"volume\":%d,\"engine\":\"%s\",\"control_target\":\"%s\","
                 "\"handsfree\":%s,\"sr_dsp\":{\"ns\":%s,\"vad\":%s,\"agc\":%s,\"aec\":%s},\"camera_ready\":%s,\"camera_fps\":%.1f,"
                 "\"face_ai_enabled\":%s,\"face_count\":%d,\"face_id\":%d,\"face_enrolled\":%d,"
                 "\"s3_lte_connected\":%s,\"s3_lte_cells\":%d,\"ai_note\":\"%.40s\"}",
                 nst.wifi_ip, (int)nst.wifi_rssi, nst.c6_fw_ver, psram_mb, iram_kb,
                 (double)p4_sys_get_temp_c(), (unsigned long)p4_sys_get_ui_fps(),
                 bright, ast.volume, eng, tg_s,
                 aist.handsfree_enabled ? "true" : "false",
                 ast.sr_ns_ready ? "true" : "false", ast.sr_vad_ready ? "true" : "false",
                 ast.sr_agc_ready ? "true" : "false", ast.sr_aec_ready ? "true" : "false",
                 cst.ready ? "true" : "false", (float)cst.fps_x10 / 10.0f,
                 fst.enabled ? "true" : "false", fst.face_count, fst.last_recognized_id, fst.enrolled_count,
                 lte.usb_connected ? "true" : "false", lte.cell_count, aist.status_note);
        return true;
    }

    if (strcmp(name, "self.screen.set_brightness") == 0) {
        const cJSON *b = args ? cJSON_GetObjectItem(args, "brightness") : NULL;
        if (!cJSON_IsNumber(b)) {
            snprintf(out_text, out_sz, "缺少 brightness 参数 (15-100)");
            return false;
        }
        int val = b->valueint;
        if (val < 15) val = 15;
        if (val > 100) val = 100;
        if (s_hw.set_brightness) s_hw.set_brightness(val);
        snprintf(out_text, out_sz, "已将 10.1 寸屏幕亮度设为 %d%%", val);
        return true;
    }

    if (strcmp(name, "self.screen.set_expression") == 0) {
        const cJSON *m = args ? cJSON_GetObjectItem(args, "mode") : NULL;
        const char *ms = (cJSON_IsString(m) && m->valuestring) ? m->valuestring : "idle";
        int mid = 0;
        if (strcmp(ms, "listen") == 0 || strcmp(ms, "1") == 0) mid = 1;
        else if (strcmp(ms, "think") == 0 || strcmp(ms, "2") == 0) mid = 2;
        else if (strcmp(ms, "vision") == 0 || strcmp(ms, "3") == 0) mid = 3;
        if (s_hw.set_mode) s_hw.set_mode(mid);
        snprintf(out_text, out_sz, "已切换大屏表情状态为 %s (mode=%d)", ms, mid);
        return true;
    }

    if (strcmp(name, "self.audio_speaker.set_volume") == 0) {
        const cJSON *v = args ? cJSON_GetObjectItem(args, "volume") : NULL;
        if (!cJSON_IsNumber(v)) {
            snprintf(out_text, out_sz, "缺少 volume 参数 (0-100)");
            return false;
        }
        int vol = v->valueint;
        if (vol < 0) vol = 0;
        if (vol > 100) vol = 100;
        audio_engine_set_volume(vol);
        snprintf(out_text, out_sz, "已将 ESP32-P4 板载喇叭音量调至 %d%%", vol);
        return true;
    }

    if (strcmp(name, "self.audio_speaker.play_tone") == 0) {
        const cJSON *t = args ? cJSON_GetObjectItem(args, "tone") : NULL;
        const char *ts = (cJSON_IsString(t) && t->valuestring) ? t->valuestring : "chime";
        if (strcmp(ts, "scale") == 0) {
            audio_engine_play_melody();
            snprintf(out_text, out_sz, "正在板载喇叭播放 8 音阶测试音");
        } else if (strcmp(ts, "stop") == 0) {
            audio_engine_stop();
            snprintf(out_text, out_sz, "已停止板载音频播放");
        } else {
            audio_engine_play_chime();
            snprintf(out_text, out_sz, "正在板载喇叭播放科幻提示音");
        }
        return true;
    }

    if (strcmp(name, "self.camera.take_photo") == 0) {
        const cJSON *sfx = args ? cJSON_GetObjectItem(args, "play_sfx") : NULL;
        bool play_sfx = (!sfx || !cJSON_IsBool(sfx)) ? true : cJSON_IsTrue(sfx);
        esp_err_t err = camera_engine_capture_sync(play_sfx, 2500);
        if (err == ESP_OK) {
            camera_status_t cst; camera_engine_get_status(&cst);
            snprintf(out_text, out_sz, "OV5647 拍照成功！共第 %lu 张 (%.1f KB, 硬件JPEG %lu ms)",
                     (unsigned long)cst.photo_count, (float)cst.last_jpg_bytes / 1024.0f,
                     (unsigned long)cst.last_enc_ms);
            return true;
        }
        snprintf(out_text, out_sz, "OV5647 拍照失败 (%s)", esp_err_to_name(err));
        return false;
    }

    if (strcmp(name, "self.vision.get_face_status") == 0) {
        face_who_status_t fst; face_who_get_status(&fst);
        if (!fst.initialized) {
            snprintf(out_text, out_sz, "ESP-WHO 人脸 AI 正在初始化或未启用 (%s)", fst.note);
            return true;
        }
        if (fst.face_count <= 0) {
            snprintf(out_text, out_sz,
                     "ESP-WHO 状态: %s | 当前未检测到人脸 | 已录入人脸库: %d 人 | 推理耗时: %lu ms",
                     fst.enabled ? "运行中" : "已暂停", fst.enrolled_count, (unsigned long)fst.infer_ms);
            return true;
        }
        if (fst.last_recognized_id > 0) {
            snprintf(out_text, out_sz,
                     "ESP-WHO 检测到 %d 张人脸！已识别身份: 主人 ID #%d (相似度 %.0f%%) | 人脸库共 %d 人 | 推理 %lu ms",
                     fst.face_count, fst.last_recognized_id, fst.last_similarity * 100.0f,
                     fst.enrolled_count, (unsigned long)fst.infer_ms);
        } else {
            snprintf(out_text, out_sz,
                     "ESP-WHO 检测到 %d 张人脸（当前为未录入的陌生人，人脸库共 %d 人）| 推理 %lu ms",
                     fst.face_count, fst.enrolled_count, (unsigned long)fst.infer_ms);
        }
        return true;
    }

    if (strcmp(name, "self.vision.set_face_ai") == 0) {
        const cJSON *en = args ? cJSON_GetObjectItem(args, "enable") : NULL;
        const cJSON *rec = args ? cJSON_GetObjectItem(args, "recognize") : NULL;
        bool enable = cJSON_IsBool(en) ? cJSON_IsTrue(en) : true;
        bool recognize = cJSON_IsBool(rec) ? cJSON_IsTrue(rec) : true;
        if (enable) {
            camera_engine_set_streaming(true);
        }
        face_who_set_enabled(enable, recognize);
        snprintf(out_text, out_sz, enable ? "已开启 ESP-WHO 离线人脸检测与身份识别！" : "已关闭 ESP-WHO 人脸检测。");
        return true;
    }

    if (strcmp(name, "self.vision.enroll_face") == 0) {
        camera_engine_set_streaming(true);
        face_who_set_enabled(true, true);
        esp_err_t err = face_who_request_enroll();
        if (err == ESP_OK) {
            snprintf(out_text, out_sz, "已进入 ESP-WHO 人脸录入模式，请正对 OV5647 摄像头 1~2 秒即可自动录入并写入本地 Flash！");
            return true;
        }
        snprintf(out_text, out_sz, "请求录入人脸失败 (%s)", esp_err_to_name(err));
        return false;
    }

    if (strcmp(name, "self.vision.clear_faces") == 0) {
        face_who_clear_all();
        snprintf(out_text, out_sz, "已清空本地 Flash 中的所有 ESP-WHO 人脸特征库。");
        return true;
    }

    if (strcmp(name, "self.ai.set_engine") == 0) {
        const cJSON *eng = args ? cJSON_GetObjectItem(args, "engine") : NULL;
        const cJSON *tgt = args ? cJSON_GetObjectItem(args, "target") : NULL;
        const cJSON *hf  = args ? cJSON_GetObjectItem(args, "handsfree") : NULL;
        if (cJSON_IsString(eng) && eng->valuestring) {
            ai_brain_set_engine_mode(strcmp(eng->valuestring, "muse") == 0 ? AI_ENGINE_MUSE : AI_ENGINE_XIAOP);
        }
        if (cJSON_IsString(tgt) && tgt->valuestring) {
            if (strcmp(tgt->valuestring, "pc") == 0) ai_brain_set_control_target(AI_TARGET_PC);
            else if (strcmp(tgt->valuestring, "phone") == 0) ai_brain_set_control_target(AI_TARGET_PHONE);
            else ai_brain_set_control_target(AI_TARGET_AUTO);
        }
        if (cJSON_IsBool(hf)) {
            ai_brain_set_handsfree(cJSON_IsTrue(hf));
        }
        snprintf(out_text, out_sz, "已更新板端 AI 引擎/挡位/声控设置。");
        return true;
    }

    if (strcmp(name, "self.rf_radar.scan") == 0) {
        const cJSON *m = args ? cJSON_GetObjectItem(args, "mode") : NULL;
        const char *ms = (cJSON_IsString(m) && m->valuestring) ? m->valuestring : "wifi";
        if (strcmp(ms, "wifi") == 0) {
            net_manager_request_scan();
            snprintf(out_text, out_sz, "已启动 ESP32-C6 Wi-Fi 6 信道频谱扫描。");
            return true;
        } else if (strcmp(ms, "ble") == 0) {
            muse_ble_scan_start(4500);
            snprintf(out_text, out_sz, "已启动 BLE 5.0 附近蓝牙设备雷达扫描。");
            return true;
        }
        const char *cmd = "scan";
        if (strcmp(ms, "lte_b1") == 0) cmd = "scan 1";
        else if (strcmp(ms, "lte_b3") == 0) cmd = "scan 3";
        else if (strcmp(ms, "lte_b40") == 0) cmd = "scan 2320 2370";
        else if (strcmp(ms, "lte_b41") == 0) cmd = "scan 2515 2675";
        else if (strcmp(ms, "lte_selftest") == 0) cmd = "selftest";
        esp_err_t err = rf_radar_lte_send_cmd(cmd);
        if (err == ESP_OK) {
            snprintf(out_text, out_sz, "已向 ESP32-S3 NoModem 发送 4G LTE 扫描指令: %s", cmd);
            return true;
        }
        snprintf(out_text, out_sz, "ESP32-S3 4G 扫描未就绪 (%s)", esp_err_to_name(err));
        return false;
    }

    if (strcmp(name, "self.audio.set_wakeword") == 0) {
        const cJSON *w = args ? cJSON_GetObjectItem(args, "word") : NULL;
        const char *ws = (cJSON_IsString(w) && w->valuestring) ? w->valuestring : "nihaoxiaozhi";
        offline_sr_set_wake_word(ws);
        snprintf(out_text, out_sz, "已请求切换板载 0ms 离线唤醒词为: %s", ws);
        return true;
    }

    if (strcmp(name, "self.network.start_dpp_qr") == 0) {
        const cJSON *en = args ? cJSON_GetObjectItem(args, "enable") : NULL;
        bool enable = (!en || !cJSON_IsBool(en)) ? true : cJSON_IsTrue(en);
        if (enable) {
            net_manager_dpp_start();
            snprintf(out_text, out_sz, "已开启 Wi-Fi Easy Connect (DPP) 扫码配网监听，请在 10.1 寸大屏扫码！");
        } else {
            net_manager_dpp_stop();
            snprintf(out_text, out_sz, "已关闭 Wi-Fi DPP 扫码配网。");
        }
        return true;
    }

    if (strcmp(name, "self.camera.set_isp_preset") == 0) {
        const cJSON *pr = args ? cJSON_GetObjectItem(args, "preset") : NULL;
        int p = cJSON_IsNumber(pr) ? pr->valueint : 0;
        if (p < 0 || p > 3) p = 0;
        camera_engine_set_isp_preset(p);
        snprintf(out_text, out_sz, "已切换 ESP32-P4 硬件 ISP 滤镜预设为: [%d] %s",
                 p, camera_engine_get_isp_preset_name(p));
        return true;
    }

    if (strcmp(name, "self.screen.set_standby") == 0) {
        const cJSON *en = args ? cJSON_GetObjectItem(args, "enable") : NULL;
        bool enable = (!en || !cJSON_IsBool(en)) ? true : cJSON_IsTrue(en);
        if (s_hw.set_standby) s_hw.set_standby(enable);
        snprintf(out_text, out_sz, enable ? "已切换大屏进入极简待机时钟屏保。" : "已唤醒 10.1 寸大屏桌面。");
        return true;
    }

    if (strcmp(name, "self.ui.set_dark_mode") == 0) {
        const cJSON *en = args ? cJSON_GetObjectItem(args, "enable") : NULL;
        bool enable = (!en || !cJSON_IsBool(en)) ? true : cJSON_IsTrue(en);
        if (s_hw.set_dark_mode) s_hw.set_dark_mode(enable);
        snprintf(out_text, out_sz, enable ? "已开启夜间深色护眼模式。" : "已恢复珠光白浅色桌面。");
        return true;
    }

    if (strcmp(name, "self.screen.open_pc_dashboard") == 0) {
        const cJSON *en = args ? cJSON_GetObjectItem(args, "enable") : NULL;
        bool enable = (!en || !cJSON_IsBool(en)) ? true : cJSON_IsTrue(en);
        proactive_os_request_pc_dashboard(enable);
        snprintf(out_text, out_sz, enable ? "已将 10.1 寸屏幕切换为 AIDA64 电脑性能副屏。" : "已退出电脑性能副屏。");
        return true;
    }

    if (strcmp(name, "self.proactive.set_presence_guard") == 0) {
        const cJSON *en = args ? cJSON_GetObjectItem(args, "enable") : NULL;
        const cJSON *pm = args ? cJSON_GetObjectItem(args, "pomodoro_min") : NULL;
        if (cJSON_IsBool(en)) proactive_os_set_guard(cJSON_IsTrue(en));
        if (cJSON_IsNumber(pm)) proactive_os_start_pomodoro(pm->valueint);
        snprintf(out_text, out_sz, "已更新视觉存在感知守护 / 专注番茄钟状态。");
        return true;
    }

    if (strcmp(name, "self.proactive.notify") == 0) {
        const cJSON *tt = args ? cJSON_GetObjectItem(args, "title") : NULL;
        const cJSON *ms = args ? cJSON_GetObjectItem(args, "message") : NULL;
        const char *title = (cJSON_IsString(tt) && tt->valuestring) ? tt->valuestring : "小P 主动提醒";
        const char *msg   = (cJSON_IsString(ms) && ms->valuestring) ? ms->valuestring : "";
        proactive_os_push_alert(PROACTIVE_ALERT_INFO, title, msg, "");
        snprintf(out_text, out_sz, "已在大屏弹出主动通知: %s", title);
        return true;
    }

    snprintf(out_text, out_sz, "Unknown MCP tool: %s", name);
    return false;
}

/* ==================== JSON-RPC 2.0 Entrypoint ==================== */

char *mcp_server_handle_json(const char *req_json)
{
    if (!req_json || !req_json[0]) return NULL;

    cJSON *outer = cJSON_Parse(req_json);
    if (!outer) {
        return strdup("{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"Parse error\"}}");
    }

    /* Support BOTH raw JSON-RPC 2.0 AND Xiaozhi envelope {"type":"mcp","session_id":"...","payload":{...}} */
    bool wrapped = false;
    const char *session_id = "";
    cJSON *rpc = outer;
    cJSON *type_j = cJSON_GetObjectItem(outer, "type");
    cJSON *payload_j = cJSON_GetObjectItem(outer, "payload");
    if (cJSON_IsString(type_j) && strcmp(type_j->valuestring, "mcp") == 0 && cJSON_IsObject(payload_j)) {
        wrapped = true;
        rpc = payload_j;
        cJSON *sid = cJSON_GetObjectItem(outer, "session_id");
        if (cJSON_IsString(sid) && sid->valuestring) session_id = sid->valuestring;
    }

    cJSON *id_j = cJSON_GetObjectItem(rpc, "id");
    cJSON *method_j = cJSON_GetObjectItem(rpc, "method");
    cJSON *params_j = cJSON_GetObjectItem(rpc, "params");

    cJSON *resp = cJSON_CreateObject();
    cJSON_AddStringToObject(resp, "jsonrpc", "2.0");
    if (id_j) {
        cJSON_AddItemToObject(resp, "id", cJSON_Duplicate(id_j, true));
    } else {
        cJSON_AddNullToObject(resp, "id");
    }

    const char *method = (cJSON_IsString(method_j) && method_j->valuestring) ? method_j->valuestring : "";

    if (strcmp(method, "initialize") == 0) {
        cJSON *res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "protocolVersion", "2024-11-05");
        cJSON *caps = cJSON_CreateObject();
        cJSON_AddItemToObject(caps, "tools", cJSON_CreateObject());
        cJSON_AddItemToObject(res, "capabilities", caps);
        cJSON *info = cJSON_CreateObject();
        cJSON_AddStringToObject(info, "name", "P4-Jarvis-Xiaozhi-MCP");
        cJSON_AddStringToObject(info, "version", "1.0.0");
        cJSON_AddItemToObject(res, "serverInfo", info);
        cJSON_AddItemToObject(resp, "result", res);
    } else if (strcmp(method, "notifications/initialized") == 0 || strcmp(method, "ping") == 0) {
        cJSON_AddItemToObject(resp, "result", cJSON_CreateObject());
    } else if (strcmp(method, "tools/list") == 0) {
        cJSON *res = cJSON_CreateObject();
        cJSON_AddItemToObject(res, "tools", build_tools_array());
        cJSON_AddItemToObject(resp, "result", res);
    } else if (strcmp(method, "tools/call") == 0) {
        const cJSON *tname_j = params_j ? cJSON_GetObjectItem(params_j, "name") : NULL;
        const cJSON *targs_j = params_j ? cJSON_GetObjectItem(params_j, "arguments") : NULL;
        const char *tname = (cJSON_IsString(tname_j) && tname_j->valuestring) ? tname_j->valuestring : "";

        char result_text[512] = {0};
        bool ok = execute_mcp_tool(tname, targs_j, result_text, sizeof(result_text));
        ESP_LOGI(TAG, "MCP tools/call '%s' -> %s: %.96s", tname, ok ? "OK" : "ERR", result_text);

        cJSON *res = cJSON_CreateObject();
        cJSON *content = cJSON_CreateArray();
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "type", "text");
        cJSON_AddStringToObject(item, "text", result_text);
        cJSON_AddItemToArray(content, item);
        cJSON_AddItemToObject(res, "content", content);
        cJSON_AddBoolToObject(res, "isError", !ok);
        cJSON_AddItemToObject(resp, "result", res);
    } else {
        cJSON *err = cJSON_CreateObject();
        cJSON_AddNumberToObject(err, "code", -32601);
        cJSON_AddStringToObject(err, "message", "Method not found");
        cJSON_AddItemToObject(resp, "error", err);
    }

    char *out_str = NULL;
    if (wrapped) {
        cJSON *env = cJSON_CreateObject();
        cJSON_AddStringToObject(env, "session_id", session_id);
        cJSON_AddStringToObject(env, "type", "mcp");
        cJSON_AddItemToObject(env, "payload", resp);
        out_str = cJSON_PrintUnformatted(env);
        cJSON_Delete(env);
    } else {
        out_str = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
    }

    cJSON_Delete(outer);
    return out_str;
}

char *mcp_server_get_tools_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "protocol", "xiaozhi-mcp-jsonrpc-2.0");
    cJSON_AddStringToObject(root, "endpoint", "/mcp");
    cJSON_AddNumberToObject(root, "count", MCP_TOOL_COUNT);
    cJSON_AddItemToObject(root, "tools", build_tools_array());
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}
