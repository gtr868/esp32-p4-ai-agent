#include "face_who.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <list>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_timer.h"

#include "audio_engine.h"
#include "ai_brain.h"
#include "camera_engine.h"
#include "human_face_detect.hpp"
#include "human_face_recognition.hpp"

static const char *TAG = "FACE_WHO";

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static EXT_RAM_BSS_ATTR face_who_status_t s_st;
static volatile bool s_want_enable = false;
static volatile bool s_want_rec = true;
static volatile bool s_enroll_req = false;
static volatile bool s_del_last_req = false;
static volatile bool s_clear_req = false;
static bool s_spiffs_mounted = false;

static void ensure_spiffs_mounted(void)
{
    if (s_spiffs_mounted) return;
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 5,
        .format_if_mount_failed = true,
    };
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret == ESP_OK || ret == ESP_ERR_INVALID_STATE) {
        s_spiffs_mounted = true;
        ESP_LOGI(TAG, "SPIFFS /spiffs mounted OK for ESP-WHO face database");
    } else {
        ESP_LOGW(TAG, "SPIFFS mount failed (%s) — face DB persistence unavailable", esp_err_to_name(ret));
    }
}

static void face_who_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "=== ESP-WHO Face AI Worker Ready on Core %d (Lazy-Load PSRAM) ===", xPortGetCoreID());

    HumanFaceDetect *detector = nullptr;
    HumanFaceRecognizer *recognizer = nullptr;
    uint8_t *work_buf = nullptr;
    uint32_t last_cam_seq = 0;

    portENTER_CRITICAL(&s_mux);
    s_st.initialized = true;
    s_st.enabled = false;
    s_st.recognize_enabled = true;
    snprintf(s_st.note, sizeof(s_st.note), "ESP-WHO 就绪（点击【人脸AI】开启实时检测与识别）");
    s_st.update_seq++;
    portEXIT_CRITICAL(&s_mux);

    while (1) {
        bool en = s_want_enable;
        bool rec_en = s_want_rec;

        if (!en) {
            if (s_st.enabled || s_st.face_count > 0) {
                portENTER_CRITICAL(&s_mux);
                s_st.enabled = false;
                s_st.face_count = 0;
                s_st.last_recognized_id = 0;
                s_st.last_similarity = 0.0f;
                snprintf(s_st.note, sizeof(s_st.note), "ESP-WHO 已休眠（打开人脸AI即启）");
                s_st.update_seq++;
                portEXIT_CRITICAL(&s_mux);
            }
            /* Handle clear/delete requests even when paused if recognizer already loaded */
            if (s_clear_req && recognizer) {
                s_clear_req = false;
                recognizer->clear_all_feats();
                portENTER_CRITICAL(&s_mux);
                s_st.enrolled_count = recognizer->get_num_feats();
                snprintf(s_st.note, sizeof(s_st.note), "已清空本地 Flash 人脸库");
                s_st.update_seq++;
                portEXIT_CRITICAL(&s_mux);
            }
            vTaskDelay(pdMS_TO_TICKS(150));
            continue;
        }

        /* Lazy-initialize ESP-WHO INT8 PIE SIMD models + PSRAM scratch frame on first enable */
        if (!work_buf) {
            work_buf = (uint8_t *)heap_caps_aligned_calloc(128, 1, CAM_FRAME_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!work_buf) {
                portENTER_CRITICAL(&s_mux);
                snprintf(s_st.note, sizeof(s_st.note), "PSRAM 内存不足，无法启动人脸AI");
                s_st.update_seq++;
                portEXIT_CRITICAL(&s_mux);
                s_want_enable = false;
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
        }
        if (!detector) {
            portENTER_CRITICAL(&s_mux);
            snprintf(s_st.note, sizeof(s_st.note), "正在加载 ESP-WHO 人脸检测与识别模型...");
            s_st.update_seq++;
            portEXIT_CRITICAL(&s_mux);

            ESP_LOGI(TAG, "Loading ESP-WHO MSR+MNP face detector & MobileFaceNet recognizer...");
            detector = new HumanFaceDetect(HumanFaceDetect::MSRMNP_S8_V1, false);
            if (s_spiffs_mounted) {
                recognizer = new HumanFaceRecognizer("/spiffs/face.db", HumanFaceFeat::MFN_S8_V1, false);
            }
            int db_cnt = recognizer ? recognizer->get_num_feats() : 0;
            ESP_LOGI(TAG, "ESP-WHO models loaded OK! Enrolled faces in Flash: %d", db_cnt);

            portENTER_CRITICAL(&s_mux);
            s_st.enabled = true;
            s_st.recognize_enabled = rec_en;
            s_st.enrolled_count = db_cnt;
            snprintf(s_st.note, sizeof(s_st.note), "ESP-WHO 已激活（已录入 %d 人）", db_cnt);
            s_st.update_seq++;
            portEXIT_CRITICAL(&s_mux);
        }

        /* Handle DB management actions */
        if (s_clear_req && recognizer) {
            s_clear_req = false;
            recognizer->clear_all_feats();
            portENTER_CRITICAL(&s_mux);
            s_st.enrolled_count = recognizer->get_num_feats();
            s_st.last_recognized_id = 0;
            s_st.last_similarity = 0.0f;
            snprintf(s_st.note, sizeof(s_st.note), "已清空全部已录入人脸！");
            s_st.update_seq++;
            portEXIT_CRITICAL(&s_mux);
        }
        if (s_del_last_req && recognizer) {
            s_del_last_req = false;
            recognizer->delete_last_feat();
            int db_cnt = recognizer->get_num_feats();
            portENTER_CRITICAL(&s_mux);
            s_st.enrolled_count = db_cnt;
            snprintf(s_st.note, sizeof(s_st.note), "已删除最近录入的人脸（剩余 %d 人）", db_cnt);
            s_st.update_seq++;
            portEXIT_CRITICAL(&s_mux);
        }

        /* Copy latest OV5647 800x640 RGB565 frame cleanly */
        if (!camera_engine_copy_frame_rgb565(work_buf, &last_cam_seq)) {
            vTaskDelay(pdMS_TO_TICKS(60));
            continue;
        }

        dl::image::img_t img = {
            .data = work_buf,
            .width = CAM_IMG_WIDTH,
            .height = CAM_IMG_HEIGHT,
            .pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565LE,
        };

        int64_t t0 = esp_timer_get_time();
        auto &detect_res = detector->run(img);

        int best_rec_id = 0;
        float best_sim = 0.0f;
        bool just_enrolled = false;
        int db_cnt = recognizer ? recognizer->get_num_feats() : 0;

        if (!detect_res.empty() && recognizer) {
            if (s_enroll_req) {
                s_enroll_req = false;
                esp_err_t er = recognizer->enroll(img, detect_res);
                db_cnt = recognizer->get_num_feats();
                if (er == ESP_OK) {
                    just_enrolled = true;
                    best_rec_id = db_cnt;
                    best_sim = 1.0f;
                    audio_engine_play_chime();
                    ESP_LOGI(TAG, "ESP-WHO Enrolled new face ID #%d into /spiffs/face.db!", db_cnt);
                }
            } else if (rec_en && db_cnt > 0) {
                auto rec_res = recognizer->recognize(img, detect_res);
                if (!rec_res.empty()) {
                    best_rec_id = (int)rec_res[0].id;
                    best_sim = rec_res[0].similarity;
                }
            }
        }

        uint32_t infer_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000LL);

        /* ESP-WHO Auto Face Greeting Trigger (60s cooldown per session) */
        static int64_t s_last_greet_us = 0;
        bool trigger_greet = false;
        if (!just_enrolled && best_rec_id > 0 && best_sim >= 0.56f) {
            int64_t now_us = esp_timer_get_time();
            if (s_last_greet_us == 0 || (now_us - s_last_greet_us) >= 60000000LL) {
                s_last_greet_us = now_us;
                trigger_greet = true;
                audio_engine_play_ai_ready();
                char gmsg[96];
                snprintf(gmsg, sizeof(gmsg), "ESP-WHO 迎宾: 欢迎回来，主人 ID#%d (相似度 %.0f%%)",
                         best_rec_id, best_sim * 100.0f);
                ai_brain_set_live_stage(gmsg, 0);
                ESP_LOGI(TAG, "%s", gmsg);
            }
        }

        /* Find largest face index so recognized ID attaches to the primary face */
        int largest_idx = -1;
        int largest_area = -1;
        int idx_iter = 0;
        for (const auto &r : detect_res) {
            if (idx_iter >= FACE_WHO_MAX_FACES) break;
            int area = r.box_area();
            if (area > largest_area) {
                largest_area = area;
                largest_idx = idx_iter;
            }
            idx_iter++;
        }

        portENTER_CRITICAL(&s_mux);
        s_st.enabled = true;
        s_st.recognize_enabled = rec_en;
        s_st.enroll_pending = s_enroll_req;
        s_st.enrolled_count = db_cnt;
        s_st.infer_ms = infer_ms;
        s_st.total_inferences++;
        s_st.avg_infer_ms = (s_st.avg_infer_ms == 0)
                                ? infer_ms
                                : ((s_st.avg_infer_ms * 7U + infer_ms) / 8U);
        s_st.last_recognized_id = best_rec_id;
        s_st.last_similarity = best_sim;
        if (trigger_greet) {
            s_st.greet_seq++;
            s_st.greet_face_id = best_rec_id;
            s_st.greet_similarity = best_sim;
        }

        int fc = 0;
        for (const auto &r : detect_res) {
            if (fc >= FACE_WHO_MAX_FACES) break;
            face_who_box_t &b = s_st.faces[fc];
            memset(&b, 0, sizeof(b));
            if (r.box.size() >= 4) {
                b.x1 = (int16_t)std::clamp(r.box[0], 0, CAM_IMG_WIDTH - 1);
                b.y1 = (int16_t)std::clamp(r.box[1], 0, CAM_IMG_HEIGHT - 1);
                b.x2 = (int16_t)std::clamp(r.box[2], 0, CAM_IMG_WIDTH - 1);
                b.y2 = (int16_t)std::clamp(r.box[3], 0, CAM_IMG_HEIGHT - 1);
            }
            for (int k = 0; k < 10 && k < (int)r.keypoint.size(); k++) {
                b.kpt[k] = (int16_t)r.keypoint[k];
            }
            b.score = r.score;
            if (fc == largest_idx && best_rec_id > 0) {
                b.recognized_id = best_rec_id;
                b.similarity = best_sim;
            }
            fc++;
        }
        s_st.face_count = fc;

        if (just_enrolled) {
            snprintf(s_st.note, sizeof(s_st.note), "录入成功！已存为主人 ID#%d（库共 %d 人）", db_cnt, db_cnt);
        } else if (s_enroll_req) {
            snprintf(s_st.note, sizeof(s_st.note), "等待录入：请正对镜头露出清晰人脸...");
        } else if (fc == 0) {
            snprintf(s_st.note, sizeof(s_st.note), "ESP-WHO 实时检测中 | 0 人脸 (%lums)", (unsigned long)infer_ms);
        } else if (best_rec_id > 0) {
            snprintf(s_st.note, sizeof(s_st.note), "识别成功：主人 ID#%d (%.0f%%) | %lums",
                     best_rec_id, best_sim * 100.0f, (unsigned long)infer_ms);
        } else {
            snprintf(s_st.note, sizeof(s_st.note), "检测到 %d 张人脸（%s）| %lums",
                     fc, db_cnt > 0 ? "陌生人" : "未录入", (unsigned long)infer_ms);
        }
        s_st.update_seq++;
        portEXIT_CRITICAL(&s_mux);

        vTaskDelay(pdMS_TO_TICKS(60));
    }
}

extern "C" {

esp_err_t face_who_start(void)
{
    static bool s_started = false;
    if (s_started) return ESP_OK;

    /* Mount SPIFFS on main task (internal stack) before spawning PSRAM AI worker */
    ensure_spiffs_mounted();

    /* Use internal SRAM stack (8KB) so SPIFFS /spiffs/face.db flash writes remain 100% cache-safe
     * even while ESP-SR 'model' partition holds an active flash_mmap mapping! */
    BaseType_t ok = xTaskCreatePinnedToCore(face_who_worker_task, "face_who", 8192, NULL, 3, NULL, 1);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCoreWithCaps(
            face_who_worker_task, "face_who", 12288, NULL, 3, NULL, 1, MALLOC_CAP_SPIRAM);
    }
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    return ESP_OK;
}

void face_who_set_enabled(bool enable, bool enable_recognize)
{
    s_want_rec = enable_recognize;
    s_want_enable = enable;
    if (!enable) {
        s_enroll_req = false;
    }
}

esp_err_t face_who_request_enroll(void)
{
    if (!s_spiffs_mounted) {
        return ESP_ERR_INVALID_STATE;
    }
    s_want_enable = true;
    s_want_rec = true;
    s_enroll_req = true;
    portENTER_CRITICAL(&s_mux);
    s_st.enroll_pending = true;
    snprintf(s_st.note, sizeof(s_st.note), "等待录入：请正对摄像头露出完整人脸...");
    s_st.update_seq++;
    portEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

esp_err_t face_who_delete_last(void)
{
    s_del_last_req = true;
    return ESP_OK;
}

esp_err_t face_who_clear_all(void)
{
    s_clear_req = true;
    return ESP_OK;
}

void face_who_get_status(face_who_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_st;
    portEXIT_CRITICAL(&s_mux);
}

} // extern "C"
