#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int  (*get_mode)(void);
    int  (*get_brightness)(void);
    void (*on_set_mode)(int mode);
    void (*on_set_brightness)(int brightness);
    void (*on_set_message)(const char *msg);
} web_portal_callbacks_t;

/**
 * @brief Start the embedded HTTP Web Console on port 80 (binds to all active interfaces: Wi-Fi & ETH).
 */
esp_err_t web_portal_start(const web_portal_callbacks_t *cbs);

/**
 * @brief Stop the embedded HTTP Web Console.
 */
void web_portal_stop(void);

#ifdef __cplusplus
}
#endif
