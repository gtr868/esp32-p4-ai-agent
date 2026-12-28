#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief UI action callback bridge for Xiaozhi MCP Server (implemented in main.c / web_portal.c).
 */
typedef struct {
    void (*set_brightness)(int pct);
    void (*set_mode)(int mode);
    int  (*get_brightness)(void);
    int  (*get_mode)(void);
    void (*set_standby)(bool enable);
    void (*set_dark_mode)(bool enable);
} mcp_hw_callbacks_t;

/**
 * @brief Initialize Xiaozhi-compatible JSON-RPC 2.0 MCP Server with P4-Jarvis hardware callbacks.
 */
void mcp_server_init(const mcp_hw_callbacks_t *cbs);

/**
 * @brief Handle a raw JSON-RPC 2.0 or Xiaozhi-enveloped (`{"type":"mcp","payload":{...}}`) request.
 *        Returns heap-allocated JSON response string (caller must free()), or NULL on OOM.
 */
char *mcp_server_handle_json(const char *req_json);

/**
 * @brief Return a heap-allocated JSON summary of all registered MCP tools for GET /api/mcp/tools.
 *        Caller must free().
 */
char *mcp_server_get_tools_json(void);

/**
 * @brief Return count of registered MCP hardware tools.
 */
int mcp_server_get_tool_count(void);

#ifdef __cplusplus
}
#endif
