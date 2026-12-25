#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t x;
    int32_t y;
    bool left_btn;
    bool right_btn;
    bool middle_btn;
    int32_t wheel_delta;
    bool mouse_connected;
    bool kbd_connected;
    int usb_dev_count;
} usb_hid_state_t;

/**
 * @brief Start USB 2.0 HS Host + Hub + Universal HID (Wired/2.4G Wireless Mouse & Keyboard).
 */
esp_err_t usb_hid_input_start(int32_t screen_w, int32_t screen_h);

/**
 * @brief Thread-safe read of current mouse state (consumes wheel_delta).
 */
void usb_hid_get_mouse_state(usb_hid_state_t *out);

/**
 * @brief Pop one decoded ASCII/control character from USB Keyboard ring buffer.
 */
bool usb_hid_pop_key(char *out_char);

#ifdef __cplusplus
}
#endif
