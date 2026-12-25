#include "usb_hid_input.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "usb/usb_host.h"
#include "usb/hid_host.h"
#include "usb/hid_usage_mouse.h"
#include "usb/hid_usage_keyboard.h"
#include "hal/usb_dwc_ll.h"

static const char *TAG = "USB_HID";

typedef enum {
    IFACE_ROLE_NONE = 0,
    IFACE_ROLE_MOUSE_BOOT,
    IFACE_ROLE_MOUSE_REPORT,
    IFACE_ROLE_KEYBOARD_BOOT,
} iface_role_t;

typedef struct {
    bool valid;
    uint8_t report_id; /* 0 = no report ID prefix */
    uint16_t btn_bit_off;
    uint8_t btn_bits;
    uint16_t x_bit_off;
    uint8_t x_bits;
    uint16_t y_bit_off;
    uint8_t y_bits;
    uint16_t wheel_bit_off;
    uint8_t wheel_bits;
} mouse_report_layout_t;

#define MAX_OPEN_IFACES 8
typedef struct {
    bool in_use;
    hid_host_device_handle_t handle;
    iface_role_t role;
    mouse_report_layout_t layout;
    bool logged_first_pkt;
} open_iface_t;

typedef struct {
    hid_host_device_handle_t dev_handle;
    hid_host_driver_event_t event;
} hid_evt_msg_t;

static QueueHandle_t s_hid_evt_queue = NULL;
static portMUX_TYPE s_state_mux = portMUX_INITIALIZER_UNLOCKED;

static int32_t s_max_x = 1279;
static int32_t s_max_y = 799;

static usb_hid_state_t s_state = {
    .x = 640,
    .y = 400,
};

static open_iface_t s_ifaces[MAX_OPEN_IFACES] = {0};
static int s_mouse_count = 0;
static int s_kbd_count = 0;

/* Tiny ring buffer for USB keyboard characters */
#define KBD_RING_SIZE 32
static char s_kbd_ring[KBD_RING_SIZE];
static uint8_t s_kbd_head = 0;
static uint8_t s_kbd_tail = 0;
static uint8_t s_prev_keys[HID_KEYBOARD_KEY_MAX] = {0};

/* ==================== Bitfield Extraction Helpers ==================== */

static uint32_t extract_bits_u(const uint8_t *buf, size_t buf_len, uint16_t bit_off, uint8_t bit_cnt)
{
    if (bit_cnt == 0 || bit_cnt > 32) return 0;
    uint32_t val = 0;
    for (uint8_t i = 0; i < bit_cnt; i++) {
        uint16_t pos = bit_off + i;
        uint16_t byte_idx = pos >> 3;
        if (byte_idx >= buf_len) break;
        if (buf[byte_idx] & (1U << (pos & 7))) {
            val |= (1U << i);
        }
    }
    return val;
}

static int32_t extract_bits_s(const uint8_t *buf, size_t buf_len, uint16_t bit_off, uint8_t bit_cnt)
{
    if (bit_cnt == 0 || bit_cnt > 32) return 0;
    uint32_t u = extract_bits_u(buf, buf_len, bit_off, bit_cnt);
    if (bit_cnt < 32 && (u & (1U << (bit_cnt - 1)))) {
        u |= (~0U << bit_cnt);
    }
    return (int32_t)u;
}

/* ==================== Universal HID Report Descriptor Parser (Mouse) ==================== */

static bool parse_mouse_report_descriptor(const uint8_t *desc, size_t len, mouse_report_layout_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!desc || len < 8) return false;

    uint32_t usage_page = 0;
    uint32_t report_size = 0;
    uint32_t report_count = 0;
    uint8_t report_id = 0;

    uint32_t local_usages[16];
    int local_usage_cnt = 0;
    uint32_t usage_min = 0, usage_max = 0;
    bool has_usage_range = false;

    /* Track bit offset per report ID (0..31 covers virtually all mice/dongles) */
    uint16_t bit_pos[32] = {0};
    int coll_depth = 0;
    int mouse_coll_depth = -1;
    bool found_mouse_xy = false;

    size_t i = 0;
    while (i < len) {
        uint8_t b0 = desc[i++];
        if (b0 == 0xFE) {
            /* Long item */
            if (i >= len) break;
            uint8_t dsz = desc[i];
            i += 2 + dsz;
            continue;
        }
        uint8_t sz = b0 & 0x03;
        if (sz == 3) sz = 4;
        uint8_t type = (b0 >> 2) & 0x03;
        uint8_t tag  = (b0 >> 4) & 0x0F;

        if (i + sz > len) break;
        uint32_t val = 0;
        for (uint8_t k = 0; k < sz; k++) {
            val |= ((uint32_t)desc[i + k]) << (8 * k);
        }
        i += sz;

        if (type == 1) {
            /* Global */
            switch (tag) {
            case 0: usage_page = val; break;
            case 7: report_size = val; break;
            case 8: report_id = (uint8_t)val; break;
            case 9: report_count = val; break;
            default: break;
            }
        } else if (type == 2) {
            /* Local */
            switch (tag) {
            case 0:
                if (local_usage_cnt < 16) local_usages[local_usage_cnt++] = val;
                break;
            case 1: usage_min = val; has_usage_range = true; break;
            case 2: usage_max = val; has_usage_range = true; break;
            default: break;
            }
        } else if (type == 0) {
            /* Main */
            if (tag == 10) {
                /* Collection */
                coll_depth++;
                if (mouse_coll_depth < 0 && usage_page == 0x01 &&
                    local_usage_cnt > 0 && local_usages[0] == 0x02) {
                    mouse_coll_depth = coll_depth;
                }
            } else if (tag == 12) {
                /* End Collection */
                if (coll_depth == mouse_coll_depth) {
                    mouse_coll_depth = -1;
                }
                if (coll_depth > 0) coll_depth--;
            } else if (tag == 8) {
                /* Input item */
                uint8_t rid_slot = (report_id < 32) ? report_id : 0;
                uint16_t cur_bit = bit_pos[rid_slot];
                bool is_const = (val & 0x01) != 0;

                if (mouse_coll_depth >= 0 && !is_const && report_size > 0 && report_count > 0) {
                    if (usage_page == 0x09 && out->btn_bits == 0) {
                        /* Buttons */
                        out->btn_bit_off = cur_bit;
                        out->btn_bits = (uint8_t)((report_count > 8) ? 8 : report_count);
                        out->report_id = report_id;
                    } else if (usage_page == 0x01) {
                        /* Generic Desktop: X (0x30), Y (0x31), Wheel (0x38) */
                        for (uint32_t k = 0; k < report_count; k++) {
                            uint32_t u = 0;
                            if (local_usage_cnt > 0) {
                                u = local_usages[k < (uint32_t)local_usage_cnt ? k : (uint32_t)(local_usage_cnt - 1)];
                            } else if (has_usage_range) {
                                u = usage_min + k;
                                if (u > usage_max) u = usage_max;
                            }
                            uint16_t field_bit = (uint16_t)(cur_bit + k * report_size);
                            if (u == 0x30 && out->x_bits == 0) {
                                out->x_bit_off = field_bit;
                                out->x_bits = (uint8_t)report_size;
                                out->report_id = report_id;
                                found_mouse_xy = true;
                            } else if (u == 0x31 && out->y_bits == 0) {
                                out->y_bit_off = field_bit;
                                out->y_bits = (uint8_t)report_size;
                            } else if (u == 0x38 && out->wheel_bits == 0) {
                                out->wheel_bit_off = field_bit;
                                out->wheel_bits = (uint8_t)report_size;
                            }
                        }
                    }
                }
                bit_pos[rid_slot] = (uint16_t)(cur_bit + report_size * report_count);
            }
            /* Local items reset after every Main item */
            local_usage_cnt = 0;
            has_usage_range = false;
            usage_min = 0;
            usage_max = 0;
        }
    }

    out->valid = (found_mouse_xy && out->x_bits > 0 && out->y_bits > 0);
    return out->valid;
}

/* ==================== Keyboard & Mouse Report Handlers ==================== */

static void kbd_push_char(char c)
{
    portENTER_CRITICAL(&s_state_mux);
    uint8_t next = (uint8_t)((s_kbd_head + 1) % KBD_RING_SIZE);
    if (next != s_kbd_tail) {
        s_kbd_ring[s_kbd_head] = c;
        s_kbd_head = next;
    }
    portEXIT_CRITICAL(&s_state_mux);
}

static char hid_keycode_to_ascii(uint8_t code, bool shift)
{
    if (code >= HID_KEY_A && code <= HID_KEY_Z) {
        return (char)((shift ? 'A' : 'a') + (code - HID_KEY_A));
    }
    static const char num_normal[10] = {'1','2','3','4','5','6','7','8','9','0'};
    static const char num_shift[10]  = {'!','@','#','$','%','^','&','*','(',')'};
    if (code >= HID_KEY_1 && code <= HID_KEY_0) {
        int idx = code - HID_KEY_1;
        return shift ? num_shift[idx] : num_normal[idx];
    }
    switch (code) {
    case HID_KEY_ENTER:
    case HID_KEY_KEYPAD_ENTER: return '\n';
    case HID_KEY_DEL:          return '\b';
    case HID_KEY_ESC:          return 0x1B;
    case HID_KEY_SPACE:        return ' ';
    case HID_KEY_MINUS:        return shift ? '_' : '-';
    case HID_KEY_EQUAL:        return shift ? '+' : '=';
    case HID_KEY_OPEN_BRACKET: return shift ? '{' : '[';
    case HID_KEY_CLOSE_BRACKET:return shift ? '}' : ']';
    case HID_KEY_BACK_SLASH:   return shift ? '|' : '\\';
    case HID_KEY_COLON:        return shift ? ':' : ';';
    case HID_KEY_QUOTE:        return shift ? '"' : '\'';
    case HID_KEY_TILDE:        return shift ? '~' : '`';
    case HID_KEY_LESS:         return shift ? '<' : ',';
    case HID_KEY_GREATER:      return shift ? '>' : '.';
    case HID_KEY_SLASH:        return shift ? '?' : '/';
    default:                   return 0;
    }
}

static void apply_mouse_delta(uint8_t buttons, int32_t dx, int32_t dy, int32_t wheel)
{
    /* Mild acceleration for comfortable 10.1" 1280x800 navigation */
    int32_t adx = (dx < 0) ? -dx : dx;
    int32_t ady = (dy < 0) ? -dy : dy;
    if (adx > 10)      dx = (dx * 2);
    else if (adx > 3)  dx = (dx * 3) / 2;
    if (ady > 10)      dy = (dy * 2);
    else if (ady > 3)  dy = (dy * 3) / 2;

    portENTER_CRITICAL(&s_state_mux);
    int32_t nx = s_state.x + dx;
    int32_t ny = s_state.y + dy;
    if (nx < 0) nx = 0;
    if (nx > s_max_x) nx = s_max_x;
    if (ny < 0) ny = 0;
    if (ny > s_max_y) ny = s_max_y;

    s_state.x = nx;
    s_state.y = ny;
    s_state.left_btn   = (buttons & 0x01) != 0;
    s_state.right_btn  = (buttons & 0x02) != 0;
    s_state.middle_btn = (buttons & 0x04) != 0;
    s_state.wheel_delta += wheel;
    portEXIT_CRITICAL(&s_state_mux);
}

static void handle_mouse_packet(open_iface_t *slot, const uint8_t *data, size_t len)
{
    if (len < 3) return;

    if (!slot->logged_first_pkt) {
        slot->logged_first_pkt = true;
        ESP_LOGI(TAG, "First Mouse Packet (role=%d, len=%u): %02X %02X %02X %02X %02X %02X",
                 (int)slot->role, (unsigned)len,
                 data[0], data[1], data[2],
                 len > 3 ? data[3] : 0,
                 len > 4 ? data[4] : 0,
                 len > 5 ? data[5] : 0);
    }

    if (slot->role == IFACE_ROLE_MOUSE_REPORT && slot->layout.valid) {
        const uint8_t *payload = data;
        size_t plen = len;
        if (slot->layout.report_id != 0) {
            if (data[0] != slot->layout.report_id) {
                return; /* Not the mouse report ID on this composite wireless dongle */
            }
            payload = data + 1;
            plen = len - 1;
        }
        uint8_t buttons = (uint8_t)extract_bits_u(payload, plen, slot->layout.btn_bit_off, slot->layout.btn_bits);
        int32_t dx = extract_bits_s(payload, plen, slot->layout.x_bit_off, slot->layout.x_bits);
        int32_t dy = extract_bits_s(payload, plen, slot->layout.y_bit_off, slot->layout.y_bits);
        int32_t wheel = extract_bits_s(payload, plen, slot->layout.wheel_bit_off, slot->layout.wheel_bits);
        apply_mouse_delta(buttons, dx, dy, wheel);
    } else {
        /* Standard HID Boot Mouse report: [buttons, dx, dy, optional wheel] */
        uint8_t buttons = data[0];
        int32_t dx = (int8_t)data[1];
        int32_t dy = (int8_t)data[2];
        int32_t wheel = (len >= 4) ? (int8_t)data[3] : 0;
        apply_mouse_delta(buttons, dx, dy, wheel);
    }
}

static void handle_keyboard_packet(const uint8_t *data, size_t len)
{
    if (len < sizeof(hid_keyboard_input_report_boot_t)) return;
    const hid_keyboard_input_report_boot_t *rep = (const hid_keyboard_input_report_boot_t *)data;
    bool shift = (rep->modifier.left_shift || rep->modifier.right_shift);

    for (int i = 0; i < HID_KEYBOARD_KEY_MAX; i++) {
        uint8_t k = rep->key[i];
        if (k <= HID_KEY_ERROR_UNDEFINED) continue;
        bool was_down = false;
        for (int j = 0; j < HID_KEYBOARD_KEY_MAX; j++) {
            if (s_prev_keys[j] == k) {
                was_down = true;
                break;
            }
        }
        if (!was_down) {
            char ch = hid_keycode_to_ascii(k, shift);
            if (ch != 0) kbd_push_char(ch);
        }
    }
    memcpy(s_prev_keys, rep->key, sizeof(s_prev_keys));
}

static open_iface_t *find_iface_slot(hid_host_device_handle_t handle)
{
    for (int i = 0; i < MAX_OPEN_IFACES; i++) {
        if (s_ifaces[i].in_use && s_ifaces[i].handle == handle) {
            return &s_ifaces[i];
        }
    }
    return NULL;
}

static open_iface_t *alloc_iface_slot(hid_host_device_handle_t handle)
{
    for (int i = 0; i < MAX_OPEN_IFACES; i++) {
        if (!s_ifaces[i].in_use) {
            memset(&s_ifaces[i], 0, sizeof(s_ifaces[i]));
            s_ifaces[i].in_use = true;
            s_ifaces[i].handle = handle;
            return &s_ifaces[i];
        }
    }
    return NULL;
}

static void hid_interface_cb(hid_host_device_handle_t dev_handle,
                             const hid_host_interface_event_t event,
                             void *arg)
{
    (void)arg;
    open_iface_t *slot = find_iface_slot(dev_handle);

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
        uint8_t data[64] = {0};
        size_t len = 0;
        if (slot && hid_host_device_get_raw_input_report_data(dev_handle, data, sizeof(data), &len) == ESP_OK) {
            if (slot->role == IFACE_ROLE_MOUSE_BOOT || slot->role == IFACE_ROLE_MOUSE_REPORT) {
                handle_mouse_packet(slot, data, len);
            } else if (slot->role == IFACE_ROLE_KEYBOARD_BOOT) {
                handle_keyboard_packet(data, len);
            }
        }
        break;
    }

    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "USB HID Interface Disconnected");
        if (slot) {
            portENTER_CRITICAL(&s_state_mux);
            if (slot->role == IFACE_ROLE_MOUSE_BOOT || slot->role == IFACE_ROLE_MOUSE_REPORT) {
                if (s_mouse_count > 0) s_mouse_count--;
                s_state.mouse_connected = (s_mouse_count > 0);
                s_state.left_btn = false;
                s_state.right_btn = false;
                s_state.middle_btn = false;
            } else if (slot->role == IFACE_ROLE_KEYBOARD_BOOT) {
                if (s_kbd_count > 0) s_kbd_count--;
                s_state.kbd_connected = (s_kbd_count > 0);
                memset(s_prev_keys, 0, sizeof(s_prev_keys));
            }
            portEXIT_CRITICAL(&s_state_mux);
            slot->in_use = false;
        }
        hid_host_device_close(dev_handle);
        break;

    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "USB HID Transfer error");
        break;

    default:
        break;
    }
}

static void hid_driver_cb(hid_host_device_handle_t dev_handle,
                          const hid_host_driver_event_t event,
                          void *arg)
{
    (void)arg;
    if (!s_hid_evt_queue) return;
    hid_evt_msg_t msg = { .dev_handle = dev_handle, .event = event };
    xQueueSend(s_hid_evt_queue, &msg, 0);
}

static void usb_host_lib_task(void *arg)
{
    (void)arg;
    int last_devs = -1;
    while (1) {
        uint32_t event_flags = 0;
        usb_host_lib_handle_events(pdMS_TO_TICKS(1000), &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
        usb_host_lib_info_t info = {0};
        if (usb_host_lib_info(&info) == ESP_OK) {
            portENTER_CRITICAL(&s_state_mux);
            s_state.usb_dev_count = info.num_devices;
            portEXIT_CRITICAL(&s_state_mux);
            if (info.num_devices != last_devs) {
                last_devs = info.num_devices;
                ESP_LOGI(TAG, "USB Bus Devices Enumerated: %d", info.num_devices);
            }
        }
    }
}

static void hid_app_task(void *arg)
{
    (void)arg;
    hid_evt_msg_t msg;

    while (1) {
        if (xQueueReceive(s_hid_evt_queue, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (msg.event != HID_HOST_DRIVER_EVENT_CONNECTED) {
            continue;
        }

        hid_host_dev_params_t params = {0};
        if (hid_host_device_get_params(msg.dev_handle, &params) != ESP_OK) {
            continue;
        }

        const hid_host_device_config_t dev_cfg = {
            .callback = hid_interface_cb,
            .callback_arg = NULL,
        };
        if (hid_host_device_open(msg.dev_handle, &dev_cfg) != ESP_OK) {
            ESP_LOGE(TAG, "hid_host_device_open failed (addr=%u iface=%u)", params.addr, params.iface_num);
            continue;
        }

        hid_host_dev_info_t dev_info = {0};
        hid_host_get_device_info(msg.dev_handle, &dev_info);
        ESP_LOGI(TAG, "USB HID Found: VID=0x%04X PID=0x%04X addr=%u iface=%u sub=%u proto=%u",
                 dev_info.VID, dev_info.PID, params.addr, params.iface_num, params.sub_class, params.proto);

        /* Always inspect the HID Report Descriptor so 2.4GHz wireless dongles work seamlessly! */
        size_t rdesc_len = 0;
        uint8_t *rdesc = hid_host_get_report_descriptor(msg.dev_handle, &rdesc_len);
        mouse_report_layout_t layout = {0};
        bool has_mouse_desc = (rdesc && rdesc_len > 0) && parse_mouse_report_descriptor(rdesc, rdesc_len, &layout);

        iface_role_t role = IFACE_ROLE_NONE;
        if (has_mouse_desc) {
            /* Report protocol works with 8/12/16-bit X/Y + wheel + Report IDs on all wireless mice */
            role = IFACE_ROLE_MOUSE_REPORT;
            ESP_LOGI(TAG, "  -> Parsed Mouse Report Descriptor: id=%u btn@%u(%ub) x@%u(%ub) y@%u(%ub) whl@%u(%ub)",
                     layout.report_id, layout.btn_bit_off, layout.btn_bits,
                     layout.x_bit_off, layout.x_bits,
                     layout.y_bit_off, layout.y_bits,
                     layout.wheel_bit_off, layout.wheel_bits);
        } else if (params.proto == HID_PROTOCOL_MOUSE) {
            role = IFACE_ROLE_MOUSE_BOOT;
            if (params.sub_class == HID_SUBCLASS_BOOT_INTERFACE) {
                hid_class_request_set_protocol(msg.dev_handle, HID_REPORT_PROTOCOL_BOOT);
            }
            ESP_LOGI(TAG, "  -> Using Boot Mouse Protocol");
        } else if (params.proto == HID_PROTOCOL_KEYBOARD) {
            role = IFACE_ROLE_KEYBOARD_BOOT;
            if (params.sub_class == HID_SUBCLASS_BOOT_INTERFACE) {
                hid_class_request_set_protocol(msg.dev_handle, HID_REPORT_PROTOCOL_BOOT);
                hid_class_request_set_idle(msg.dev_handle, 0, 0);
            }
            ESP_LOGI(TAG, "  -> Using Boot Keyboard Protocol");
        } else {
            ESP_LOGI(TAG, "  -> Skipping non-mouse/keyboard interface (rdesc_len=%u)", (unsigned)rdesc_len);
            hid_host_device_close(msg.dev_handle);
            continue;
        }

        open_iface_t *slot = alloc_iface_slot(msg.dev_handle);
        if (!slot) {
            hid_host_device_close(msg.dev_handle);
            continue;
        }
        slot->role = role;
        slot->layout = layout;

        if (hid_host_device_start(msg.dev_handle) != ESP_OK) {
            ESP_LOGE(TAG, "hid_host_device_start failed");
            slot->in_use = false;
            hid_host_device_close(msg.dev_handle);
            continue;
        }

        int cur_mice = 0;
        portENTER_CRITICAL(&s_state_mux);
        if (role == IFACE_ROLE_MOUSE_BOOT || role == IFACE_ROLE_MOUSE_REPORT) {
            s_mouse_count++;
            cur_mice = s_mouse_count;
            s_state.mouse_connected = true;
        } else if (role == IFACE_ROLE_KEYBOARD_BOOT) {
            s_kbd_count++;
            s_state.kbd_connected = true;
        }
        portEXIT_CRITICAL(&s_state_mux);

        if (role == IFACE_ROLE_MOUSE_BOOT || role == IFACE_ROLE_MOUSE_REPORT) {
            ESP_LOGI(TAG, "  ==> USB MOUSE ACTIVE! (total mice=%d)", cur_mice);
        } else if (role == IFACE_ROLE_KEYBOARD_BOOT) {
            ESP_LOGI(TAG, "  ==> USB KEYBOARD ACTIVE!");
        }
    }
}

esp_err_t usb_hid_input_start(int32_t screen_w, int32_t screen_h)
{
    if (screen_w > 0) s_max_x = screen_w - 1;
    if (screen_h > 0) s_max_y = screen_h - 1;

    portENTER_CRITICAL(&s_state_mux);
    s_state.x = s_max_x / 2;
    s_state.y = s_max_y / 2;
    portEXIT_CRITICAL(&s_state_mux);

    s_hid_evt_queue = xQueueCreate(16, sizeof(hid_evt_msg_t));
    if (!s_hid_evt_queue) return ESP_ERR_NO_MEM;

    /* CRITICAL for Waveshare ESP32-P4-WIFI6-DEV-KIT onboard CH334 USB Hub (Ports 2/3/4):
     * ESP-IDF USB Host Hub driver does not implement HS->LS/FS Transaction Translator (TT) yet.
     * In ESP-IDF v6.1.1, host_cfg.fsls_only returns ESP_ERR_NOT_SUPPORTED, so we install with
     * root_port_unpowered=true, set DWC2 hardware bit HCFG.fslssupp=1 directly via LL API,
     * then power on the root port! That enumerates CH334 at Full-Speed (12 Mbps), allowing
     * BOTH Low-Speed wired mice AND USB Mass Storage hard drives to work simultaneously! */
    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .root_port_unpowered = true,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    esp_err_t err = usb_host_install(&host_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install failed: %s", esp_err_to_name(err));
        return err;
    }

    usb_dwc_ll_hcfg_set_fsls_supp_only(USB_DWC_LL_GET_HW(0));
    ESP_LOGI(TAG, "Forced DWC2 OTG0 HCFG.fslssupp=1 (Full/Low-Speed Hub Mode for Mouse + HDD)");

    xTaskCreatePinnedToCore(usb_host_lib_task, "usb_lib", 4096, NULL, 6, NULL, 0);
    if (xTaskCreatePinnedToCoreWithCaps(hid_app_task, "hid_app", 5120, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        xTaskCreatePinnedToCore(hid_app_task, "hid_app", 5120, NULL, 5, NULL, 0);
    }

    const hid_host_driver_config_t hid_cfg = {
        .create_background_task = true,
        .task_priority = 6,
        .stack_size = 4096,
        .core_id = 0,
        .callback = hid_driver_cb,
        .callback_arg = NULL,
    };
    err = hid_host_install(&hid_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "hid_host_install failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Power on root port AFTER HID driver is registered (usb_msc_storage_start also picks up connected MSC devices) */
    err = usb_host_lib_set_root_port_power(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "usb_host_lib_set_root_port_power failed: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "USB 2.0 Host + CH334 Hub + Universal Wired/2.4G Wireless Mouse Ready!");
    return ESP_OK;
}

void usb_hid_get_mouse_state(usb_hid_state_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_state_mux);
    *out = s_state;
    s_state.wheel_delta = 0;
    portEXIT_CRITICAL(&s_state_mux);
}

bool usb_hid_pop_key(char *out_char)
{
    if (!out_char) return false;
    bool got = false;
    portENTER_CRITICAL(&s_state_mux);
    if (s_kbd_tail != s_kbd_head) {
        *out_char = s_kbd_ring[s_kbd_tail];
        s_kbd_tail = (uint8_t)((s_kbd_tail + 1) % KBD_RING_SIZE);
        got = true;
    }
    portEXIT_CRITICAL(&s_state_mux);
    return got;
}
