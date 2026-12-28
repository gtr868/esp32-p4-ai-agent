#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FACE_WHO_MAX_FACES  4

typedef struct {
    int16_t x1;
    int16_t y1;
    int16_t x2;
    int16_t y2;
    int16_t kpt[10];      /* 5-point facial landmarks: (lx,ly, rx,ry, nx,ny, mlx,mly, mrx,mry) in 800x640 coords */
    float score;          /* Detection confidence 0..1 */
    int recognized_id;    /* >0 if matched an enrolled face ID, 0 if unknown/stranger */
    float similarity;     /* Cosine similarity 0..1 when recognized_id > 0 */
} face_who_box_t;

typedef struct {
    bool initialized;
    bool enabled;
    bool recognize_enabled;
    bool enroll_pending;
    int face_count;
    int enrolled_count;
    int last_recognized_id;
    float last_similarity;
    uint32_t infer_ms;
    uint32_t avg_infer_ms;
    uint32_t total_inferences;
    uint32_t greet_seq;
    int greet_face_id;
    float greet_similarity;
    uint32_t update_seq;
    face_who_box_t faces[FACE_WHO_MAX_FACES];
    char note[96];
} face_who_status_t;

/**
 * @brief Start ESP-WHO (ESP-DL INT8 PIE SIMD) Face Detection + Face Recognition worker task in PSRAM.
 *        Uses official espressif/human_face_detect (MSR+MNP) & espressif/human_face_recognition (MobileFaceNet).
 */
esp_err_t face_who_start(void);

/**
 * @brief Enable or disable real-time face detection & recognition on live OV5647 frames.
 */
void face_who_set_enabled(bool enable, bool enable_recognize);

/**
 * @brief Request one-shot enrollment of the next clearly detected face into local Flash DB.
 */
esp_err_t face_who_request_enroll(void);

/**
 * @brief Delete the most recently enrolled face ID from Flash DB.
 */
esp_err_t face_who_delete_last(void);

/**
 * @brief Clear all enrolled face IDs from Flash DB.
 */
esp_err_t face_who_clear_all(void);

/**
 * @brief Thread-safe snapshot of latest ESP-WHO face detection & recognition results.
 */
void face_who_get_status(face_who_status_t *out);

#ifdef __cplusplus
}
#endif
