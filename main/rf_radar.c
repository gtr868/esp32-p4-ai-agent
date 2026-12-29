#include "rf_radar.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "usb/usb_host.h"
#include "usb/usb_types_ch9.h"
#include "usb/usb_helpers.h"

static const char *TAG = "RF_RADAR";

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static rf_lte_status_t s_lte = {
    .status_note = "等待插上刷好 NoModem 的 ESP32-S3（USB 2/3/4 口），或点【演示预览】",
};

static usb_host_client_handle_t s_client_hdl = NULL;
static usb_device_handle_t s_dev_hdl = NULL;
static uint8_t s_dev_addr = 0;
static int s_comm_iface = -1;
static int s_data_iface = -1;
static uint8_t s_ep_in = 0;
static uint8_t s_ep_out = 0;
static uint16_t s_ep_in_mps = 64;
static usb_transfer_t *s_rx_xfer = NULL;
static usb_transfer_t *s_tx_xfer = NULL;
static usb_transfer_t *s_ctrl_xfer = NULL;
static SemaphoreHandle_t s_tx_sem = NULL;
static volatile bool s_tx_busy = false;
static volatile bool s_dev_gone_flag = false;
static volatile bool s_rx_need_rearm = false;
static volatile bool s_auto_probe_pending = false;
static volatile uint8_t s_new_dev_addr = 0;

static char s_rx_line[256];
static size_t s_rx_line_len = 0;

static const char *decode_cn_carrier(const char *plmn)
{
    if (!plmn || !plmn[0]) return "未知运营商";
    if (strncmp(plmn, "460/00", 6) == 0 || strncmp(plmn, "460/02", 6) == 0 ||
        strncmp(plmn, "460/04", 6) == 0 || strncmp(plmn, "460/07", 6) == 0 ||
        strncmp(plmn, "460/08", 6) == 0) {
        return "中国移动";
    }
    if (strncmp(plmn, "460/01", 6) == 0 || strncmp(plmn, "460/06", 6) == 0 ||
        strncmp(plmn, "460/09", 6) == 0) {
        return "中国联通";
    }
    if (strncmp(plmn, "460/03", 6) == 0 || strncmp(plmn, "460/05", 6) == 0 ||
        strncmp(plmn, "460/11", 6) == 0) {
        return "中国电信";
    }
    if (strncmp(plmn, "460/15", 6) == 0) {
        return "中国广电";
    }
    if (strncmp(plmn, "001/01", 6) == 0) {
        return "测试网络";
    }
    return plmn;
}

static void append_raw_log_locked(const char *line)
{
    if (!line || !line[0]) return;
    size_t cur = strlen(s_lte.raw_log);
    size_t add = strlen(line) + 1;
    if (cur + add >= RF_LOG_MAX_LEN - 2) {
        /* Shift out older half */
        char *nl = strchr(s_lte.raw_log + RF_LOG_MAX_LEN / 2, '\n');
        if (nl && nl[1]) {
            memmove(s_lte.raw_log, nl + 1, strlen(nl + 1) + 1);
        } else {
            s_lte.raw_log[0] = '\0';
        }
        cur = strlen(s_lte.raw_log);
    }
    snprintf(s_lte.raw_log + cur, RF_LOG_MAX_LEN - cur, "%s\n", line);
}

/* Parse a NoModem cell_scan table line, e.g.:
 *   2140.0    1   37  FDD   10 MHz      2                  -47.8       9.6  PLMN 460/00 TAC 4321 cell 26113
 */
static void parse_nomodem_line(const char *raw)
{
    if (!raw) return;
    while (*raw == ' ' || *raw == '\t' || *raw == '\r') raw++;
    if (!raw[0]) return;

    /* Strip ANSI escape sequences if any */
    char clean[256];
    size_t j = 0;
    for (size_t i = 0; raw[i] && j + 1 < sizeof(clean); i++) {
        if (raw[i] == 0x1B && raw[i + 1] == '[') {
            i += 2;
            while (raw[i] && !isalpha((unsigned char)raw[i])) i++;
            continue;
        }
        if ((unsigned char)raw[i] >= 0x20 && raw[i] != '\r') {
            clean[j++] = raw[i];
        }
    }
    clean[j] = '\0';
    if (!clean[0]) return;

    /* Filter harmless ESP32-S3 out-of-band PHY PLL calibration spam so real scan output stays visible */
    if (strstr(clean, "pll_cal exceeds") != NULL || strstr(clean, "phy: error:") != NULL) {
        return;
    }

    portENTER_CRITICAL(&s_mux);
    append_raw_log_locked(clean);

    if (strncmp(clean, "scan:", 5) == 0) {
        if (strstr(clean, "points") != NULL) {
            /* Scan summary line: "scan: 351 points (...), N cells, 28 s" */
            s_lte.scanning = false;
            snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                     "扫描完成: %.76s (共 %d 基站)", clean + 6, s_lte.cell_count);
        } else if (strstr(clean, "stopped") != NULL) {
            s_lte.scanning = false;
            snprintf(s_lte.status_note, sizeof(s_lte.status_note), "已停止扫描 (%.60s)", clean + 6);
        } else {
            snprintf(s_lte.status_note, sizeof(s_lte.status_note), "真机扫描中: %.72s", clean + 5);
        }
    }
    if (strncmp(clean, "diag burst:", 11) == 0) {
        snprintf(s_lte.status_note, sizeof(s_lte.status_note), "实测射频底噪: %.72s", clean + 12);
    }
    if (strstr(clean, "lte>") != NULL) {
        s_lte.scanning = false;
        if (s_lte.usb_connected && strstr(s_lte.status_note, "扫描完成") == NULL &&
            strstr(s_lte.status_note, "自检") == NULL &&
            strstr(s_lte.status_note, "实测射频") == NULL) {
            snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                     "ESP32-S3 NoModem 已就绪 (已捕获 %d 基站 | 收 %luB)",
                     s_lte.cell_count, (unsigned long)s_lte.rx_bytes);
        }
    }
    if (strstr(clean, "selftest:") != NULL || strstr(clean, "PASS") != NULL || strstr(clean, "FAIL") != NULL) {
        snprintf(s_lte.status_note, sizeof(s_lte.status_note), "NoModem 自检: %.72s", clean);
        s_lte.scanning = false;
    }

    float freq = 0.0f, rssi = 0.0f, snr = 0.0f;
    int band = 0, pci = 0, bw = 0, ports = 0;
    char dup[8] = {0};
    int matched = sscanf(clean, "%f %d %d %7s %d MHz %d %f %f",
                         &freq, &band, &pci, dup, &bw, &ports, &rssi, &snr);
    if (matched >= 8 && freq > 400.0f && freq < 6000.0f && band > 0 && band < 100 &&
        (strcmp(dup, "FDD") == 0 || strcmp(dup, "TDD") == 0)) {
        rf_lte_cell_t cell;
        memset(&cell, 0, sizeof(cell));
        cell.freq_mhz = freq;
        cell.band = (uint8_t)band;
        cell.pci = (uint16_t)pci;
        snprintf(cell.duplex, sizeof(cell.duplex), "%s", dup);
        cell.bw_mhz = (uint8_t)bw;
        cell.rssi_db = rssi;
        cell.snr_db = snr;
        snprintf(cell.plmn, sizeof(cell.plmn), "--");
        snprintf(cell.carrier, sizeof(cell.carrier), "广播小区");

        const char *p_plmn = strstr(clean, "PLMN ");
        if (p_plmn) {
            char plmn_buf[16] = {0};
            if (sscanf(p_plmn + 5, "%11s", plmn_buf) == 1) {
                snprintf(cell.plmn, sizeof(cell.plmn), "%s", plmn_buf);
                snprintf(cell.carrier, sizeof(cell.carrier), "%s", decode_cn_carrier(plmn_buf));
            }
        }
        const char *p_tac = strstr(clean, "TAC ");
        if (p_tac) {
            unsigned long tac_v = 0;
            if (sscanf(p_tac + 4, "%lu", &tac_v) == 1) cell.tac = (uint32_t)tac_v;
        }
        const char *p_cid = strstr(clean, "cell ");
        if (p_cid) {
            unsigned long cid_v = 0;
            if (sscanf(p_cid + 5, "%lu", &cid_v) == 1) cell.cell_id = (uint32_t)cid_v;
        }

        s_lte.demo_mode = false;
        int idx = -1;
        for (int i = 0; i < s_lte.cell_count; i++) {
            if (s_lte.cells[i].band == cell.band && s_lte.cells[i].pci == cell.pci) {
                idx = i;
                break;
            }
        }
        if (idx < 0 && s_lte.cell_count < RF_MAX_LTE_CELLS) {
            idx = s_lte.cell_count++;
        }
        if (idx >= 0) {
            s_lte.cells[idx] = cell;
        }
        snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                 "真机扫描中: 已捕获 %d 个 4G 基站 (Band %u PCI %u)",
                 s_lte.cell_count, cell.band, cell.pci);
    }
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);
}

static bool handle_cdc_rx(const uint8_t *data, size_t data_len, void *user_ctx)
{
    (void)user_ctx;
    for (size_t i = 0; i < data_len; i++) {
        char c = (char)data[i];
        if (c == '\n') {
            s_rx_line[s_rx_line_len] = '\0';
            parse_nomodem_line(s_rx_line);
            s_rx_line_len = 0;
        } else if (c != '\r' && s_rx_line_len + 1 < sizeof(s_rx_line)) {
            s_rx_line[s_rx_line_len++] = c;
            /* Catch interactive prompt "lte> " that has no trailing newline */
            if (s_rx_line_len >= 4 && strncmp(s_rx_line + s_rx_line_len - 4, "lte>", 4) == 0) {
                s_rx_line[s_rx_line_len] = '\0';
                parse_nomodem_line(s_rx_line);
                s_rx_line_len = 0;
            }
        }
    }
    return true;
}

static void rx_xfer_cb(usb_transfer_t *xfer)
{
    if (!xfer) return;
    if (xfer->status == USB_TRANSFER_STATUS_COMPLETED && xfer->actual_num_bytes > 0) {
        portENTER_CRITICAL(&s_mux);
        s_lte.rx_bytes += (uint32_t)xfer->actual_num_bytes;
        portEXIT_CRITICAL(&s_mux);
        handle_cdc_rx(xfer->data_buffer, (size_t)xfer->actual_num_bytes, NULL);
    }
    if (!s_dev_hdl || s_dev_gone_flag) return;
    if (xfer->status == USB_TRANSFER_STATUS_COMPLETED || xfer->status == USB_TRANSFER_STATUS_TIMED_OUT) {
        if (usb_host_transfer_submit(xfer) != ESP_OK) {
            s_rx_need_rearm = true;
        }
    } else if (xfer->status != USB_TRANSFER_STATUS_CANCELED &&
               xfer->status != USB_TRANSFER_STATUS_NO_DEVICE) {
        ESP_LOGW(TAG, "USB-CDC RX transfer status=%d -> scheduling re-arm", (int)xfer->status);
        s_rx_need_rearm = true;
    }
}

static void tx_xfer_cb(usb_transfer_t *xfer)
{
    if (xfer && xfer->status == USB_TRANSFER_STATUS_COMPLETED) {
        portENTER_CRITICAL(&s_mux);
        s_lte.tx_bytes += (uint32_t)xfer->actual_num_bytes;
        portEXIT_CRITICAL(&s_mux);
    } else if (xfer) {
        ESP_LOGW(TAG, "USB-CDC TX transfer failed status=%d", (int)xfer->status);
    }
    s_tx_busy = false;
    if (s_tx_sem) {
        xSemaphoreGive(s_tx_sem);
    }
}

static void ctrl_xfer_cb(usb_transfer_t *xfer)
{
    (void)xfer;
}

static void usb_client_event_cb(const usb_host_client_event_msg_t *event_msg, void *arg)
{
    (void)arg;
    if (!event_msg) return;
    if (event_msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (!s_dev_hdl) {
            s_new_dev_addr = event_msg->new_dev.address;
        }
    } else if (event_msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        if (s_dev_hdl && event_msg->dev_gone.dev_hdl == s_dev_hdl) {
            s_dev_gone_flag = true;
        }
    }
}

static void close_cdc_device(void)
{
    if (!s_dev_hdl) return;
    ESP_LOGI(TAG, "ESP32-S3 NoModem USB-CDC disconnected");
    if (s_data_iface >= 0) {
        usb_host_interface_release(s_client_hdl, s_dev_hdl, (uint8_t)s_data_iface);
    }
    if (s_comm_iface >= 0 && s_comm_iface != s_data_iface) {
        usb_host_interface_release(s_client_hdl, s_dev_hdl, (uint8_t)s_comm_iface);
    }
    if (s_rx_xfer)   { usb_host_transfer_free(s_rx_xfer);   s_rx_xfer = NULL; }
    if (s_tx_xfer)   { usb_host_transfer_free(s_tx_xfer);   s_tx_xfer = NULL; }
    if (s_ctrl_xfer) { usb_host_transfer_free(s_ctrl_xfer); s_ctrl_xfer = NULL; }
    usb_host_device_close(s_client_hdl, s_dev_hdl);
    s_dev_hdl = NULL;
    s_dev_addr = 0;
    s_comm_iface = -1;
    s_data_iface = -1;
    s_ep_in = 0;
    s_ep_out = 0;
    s_dev_gone_flag = false;

    portENTER_CRITICAL(&s_mux);
    s_lte.usb_connected = false;
    s_lte.wrong_port_warn = false;
    s_lte.scanning = false;
    s_lte.usb_vid = 0;
    s_lte.usb_pid = 0;
    s_lte.rx_bytes = 0;
    s_lte.tx_bytes = 0;
    snprintf(s_lte.status_note, sizeof(s_lte.status_note),
             "ESP32-S3 已拔出（插入刷好 NoModem 的 S3 左边 USB 口自动重连）");
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);
    s_rx_need_rearm = false;
    s_auto_probe_pending = false;
}

static void try_open_cdc_device(uint8_t dev_addr)
{
    usb_device_handle_t dev = NULL;
    if (usb_host_device_open(s_client_hdl, dev_addr, &dev) != ESP_OK || !dev) {
        return;
    }

    const usb_device_desc_t *dd = NULL;
    const usb_config_desc_t *cfg = NULL;
    if (usb_host_get_device_descriptor(dev, &dd) != ESP_OK || !dd ||
        usb_host_get_active_config_descriptor(dev, &cfg) != ESP_OK || !cfg) {
        usb_host_device_close(s_client_hdl, dev);
        return;
    }

    /* Walk descriptors to find CDC-ACM Comm (0x02) & CDC Data (0x0A) bulk IN/OUT endpoints */
    int comm_if = -1;
    int data_if = -1;
    uint8_t ep_in = 0, ep_out = 0;
    uint16_t ep_in_mps = 64;

    int offset = 0;
    const usb_standard_desc_t *desc = (const usb_standard_desc_t *)cfg;
    int cur_if = -1;
    uint8_t cur_cls = 0;
    while (desc != NULL) {
        if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *intf = (const usb_intf_desc_t *)desc;
            cur_if = intf->bInterfaceNumber;
            cur_cls = intf->bInterfaceClass;
            if (cur_cls == USB_CLASS_COMM && comm_if < 0) {
                comm_if = cur_if;
            }
        } else if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT && cur_cls == USB_CLASS_CDC_DATA) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)desc;
            if ((ep->bmAttributes & USB_BM_ATTRIBUTES_XFERTYPE_MASK) == USB_BM_ATTRIBUTES_XFER_BULK) {
                if (ep->bEndpointAddress & USB_B_ENDPOINT_ADDRESS_EP_DIR_MASK) {
                    ep_in = ep->bEndpointAddress;
                    ep_in_mps = ep->wMaxPacketSize ? ep->wMaxPacketSize : 64;
                } else {
                    ep_out = ep->bEndpointAddress;
                }
                if (ep_in && ep_out && data_if < 0) {
                    data_if = cur_if;
                }
            }
        }
        desc = usb_parse_next_descriptor(desc, cfg->wTotalLength, &offset);
    }

    if (data_if < 0 || !ep_in || !ep_out) {
        /* Not a CDC-ACM device (e.g. HID mouse or MSC drive) -> release immediately */
        usb_host_device_close(s_client_hdl, dev);
        return;
    }

    if (usb_host_interface_claim(s_client_hdl, dev, (uint8_t)data_if, 0) != ESP_OK) {
        usb_host_device_close(s_client_hdl, dev);
        return;
    }
    if (comm_if >= 0 && comm_if != data_if) {
        if (usb_host_interface_claim(s_client_hdl, dev, (uint8_t)comm_if, 0) != ESP_OK) {
            comm_if = -1;
        }
    }

    s_dev_hdl = dev;
    s_dev_addr = dev_addr;
    s_comm_iface = comm_if;
    s_data_iface = data_if;
    s_ep_in = ep_in;
    s_ep_out = ep_out;
    s_ep_in_mps = ep_in_mps;
    s_dev_gone_flag = false;
    s_rx_line_len = 0;

    /* Assert DTR=1, RTS=1 (0x0003) via CDC SET_CONTROL_LINE_STATE.
     * On ESP32-S3 native USB-Serial-JTAG (303A:1001), DTR=1|RTS=0 pulls IO0 LOW,
     * whereas DTR=1|RTS=1 keeps BOTH IO0=1 & EN=1 (normal run + active terminal)! */
    if (comm_if >= 0 && usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + 8, 0, &s_ctrl_xfer) == ESP_OK) {
        usb_setup_packet_t *req = (usb_setup_packet_t *)s_ctrl_xfer->data_buffer;
        req->bmRequestType = 0x21; /* Host-to-dev, Class, Interface */
        req->bRequest = 0x22;      /* SET_CONTROL_LINE_STATE */
        req->wValue = 0x0003;      /* DTR=1 | RTS=1 (safe run mode) */
        req->wIndex = (uint16_t)comm_if;
        req->wLength = 0;
        s_ctrl_xfer->device_handle = s_dev_hdl;
        s_ctrl_xfer->bEndpointAddress = 0;
        s_ctrl_xfer->callback = ctrl_xfer_cb;
        s_ctrl_xfer->num_bytes = sizeof(usb_setup_packet_t);
        usb_host_transfer_submit_control(s_client_hdl, s_ctrl_xfer);
    }

    /* Allocate Bulk OUT TX transfer & Bulk IN continuous RX transfer (4x MPS = 256B for burst lines) */
    usb_host_transfer_alloc(128, 0, &s_tx_xfer);
    if (s_tx_xfer) {
        s_tx_xfer->device_handle = s_dev_hdl;
        s_tx_xfer->bEndpointAddress = s_ep_out;
        s_tx_xfer->callback = tx_xfer_cb;
    }

    size_t rx_buf_sz = (size_t)s_ep_in_mps * 4U;
    if (rx_buf_sz < 64) rx_buf_sz = 64;
    if (usb_host_transfer_alloc(rx_buf_sz, 0, &s_rx_xfer) == ESP_OK && s_rx_xfer) {
        s_rx_xfer->device_handle = s_dev_hdl;
        s_rx_xfer->bEndpointAddress = s_ep_in;
        s_rx_xfer->callback = rx_xfer_cb;
        s_rx_xfer->num_bytes = (int)rx_buf_sz;
        esp_err_t rx_err = usb_host_transfer_submit(s_rx_xfer);
        if (rx_err != ESP_OK) {
            ESP_LOGW(TAG, "Initial USB-CDC RX submit failed: %s", esp_err_to_name(rx_err));
            s_rx_need_rearm = true;
        }
    }

    bool is_esp_native = (dd->idVendor == 0x303A);
    portENTER_CRITICAL(&s_mux);
    s_lte.usb_connected = true;
    s_lte.wrong_port_warn = !is_esp_native;
    s_lte.demo_mode = false;
    s_lte.usb_vid = dd->idVendor;
    s_lte.usb_pid = dd->idProduct;
    s_lte.rx_bytes = 0;
    s_lte.tx_bytes = 0;
    s_lte.cell_count = 0;
    s_lte.raw_log[0] = '\0';
    if (is_esp_native) {
        snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                 "已直连 ESP32-S3 原生 USB (%04X:%04X)，正在自动射频自检...",
                 dd->idVendor, dd->idProduct);
        append_raw_log_locked("lte> [已连接 ESP32-S3 原生 USB] 正在自动发送 selftest 验证通信...");
        s_auto_probe_pending = true;
    } else {
        snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                 "插错口啦! 检测到串口芯片 %04X:%04X，请改插到 S3 左边【USB】口!",
                 dd->idVendor, dd->idProduct);
        append_raw_log_locked("[提示] 当前插在 ESP32-S3 的 UART/COM 口，NoModem 控制台只走原生 USB 口(303A)!");
        append_raw_log_locked("[操作] 请把 Type-C 线换插到 ESP32-S3 左边标着 USB 的口即可秒出数据!");
        s_auto_probe_pending = false;
    }
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);

    ESP_LOGI(TAG, "Opened USB-CDC (%04X:%04X, native_s3=%d) IN=0x%02X(mps=%u) OUT=0x%02X",
             dd->idVendor, dd->idProduct, (int)is_esp_native, ep_in, (unsigned)ep_in_mps, ep_out);
}

static void cdc_host_task(void *arg)
{
    (void)arg;
    /* Wait briefly for usb_hid_input_start() to finish usb_host_install() */
    vTaskDelay(pdMS_TO_TICKS(800));

    const usb_host_client_config_t client_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 8,
        .async = {
            .client_event_callback = usb_client_event_cb,
            .callback_arg = NULL,
        },
    };
    if (usb_host_client_register(&client_cfg, &s_client_hdl) != ESP_OK) {
        ESP_LOGW(TAG, "usb_host_client_register failed for RF Radar");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "RF Radar native USB-CDC Host client ready (plug ESP32-S3 NoModem into USB 2/3/4)");
    while (1) {
        usb_host_client_handle_events(s_client_hdl, pdMS_TO_TICKS(100));
        if (s_dev_gone_flag) {
            close_cdc_device();
        }
        if (s_new_dev_addr != 0 && !s_dev_hdl) {
            uint8_t addr = s_new_dev_addr;
            s_new_dev_addr = 0;
            try_open_cdc_device(addr);
        }
        if (s_rx_need_rearm && s_dev_hdl && s_rx_xfer && !s_dev_gone_flag) {
            s_rx_need_rearm = false;
            vTaskDelay(pdMS_TO_TICKS(120));
            if (s_dev_hdl && s_rx_xfer && !s_dev_gone_flag) {
                usb_host_endpoint_halt(s_dev_hdl, s_ep_in);
                usb_host_endpoint_flush(s_dev_hdl, s_ep_in);
                usb_host_endpoint_clear(s_dev_hdl, s_ep_in);
                usb_host_transfer_submit(s_rx_xfer);
            }
        }
        if (s_auto_probe_pending && s_dev_hdl && !s_dev_gone_flag) {
            s_auto_probe_pending = false;
            vTaskDelay(pdMS_TO_TICKS(600));
            if (s_dev_hdl && !s_dev_gone_flag) {
                rf_radar_lte_send_cmd("selftest");
            }
        }
    }
}

static esp_err_t cdc_tx_raw(const char *bytes, size_t len)
{
    if (!s_dev_hdl || !s_tx_xfer || !bytes || len == 0 || len > 120) return ESP_ERR_INVALID_STATE;
    if (s_tx_busy) {
        xSemaphoreTake(s_tx_sem, pdMS_TO_TICKS(350));
        if (s_tx_busy) return ESP_ERR_TIMEOUT;
    }
    memcpy(s_tx_xfer->data_buffer, bytes, len);
    s_tx_xfer->num_bytes = (int)len;
    xSemaphoreTake(s_tx_sem, 0);
    s_tx_busy = true;
    esp_err_t err = usb_host_transfer_submit(s_tx_xfer);
    if (err == ESP_OK) {
        xSemaphoreTake(s_tx_sem, pdMS_TO_TICKS(400));
    } else {
        s_tx_busy = false;
    }
    return err;
}

esp_err_t rf_radar_start(void)
{
    static bool s_started = false;
    if (s_started) return ESP_OK;
    s_tx_sem = xSemaphoreCreateBinary();
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(cdc_host_task, "rf_cdc_host", 4096, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM);
    if (ok != pdPASS) {
        xTaskCreatePinnedToCore(cdc_host_task, "rf_cdc_host", 3072, NULL, 4, NULL, 0);
    }
    s_started = true;
    return ESP_OK;
}

esp_err_t rf_radar_lte_stop_scan(void)
{
    if (!s_dev_hdl || !s_tx_xfer) return ESP_ERR_INVALID_STATE;
    const char ctrl_c[2] = { 0x03, '\n' };
    esp_err_t err = cdc_tx_raw(ctrl_c, 2);
    portENTER_CRITICAL(&s_mux);
    s_lte.scanning = false;
    append_raw_log_locked("lte> [Ctrl-C] 已发送停止扫描指令");
    snprintf(s_lte.status_note, sizeof(s_lte.status_note), "已发送停止指令，等待 ESP32-S3 返回提示符...");
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);
    return err;
}

esp_err_t rf_radar_lte_send_cmd(const char *cmd)
{
    if (!cmd || !cmd[0]) return ESP_ERR_INVALID_ARG;
    if (!s_dev_hdl || !s_tx_xfer) {
        portENTER_CRITICAL(&s_mux);
        snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                 "未检测到 ESP32-S3，请先插上刷好 NoModem 的 S3 左边 USB 口（或点【演示预览】）");
        s_lte.update_seq++;
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_lte.wrong_port_warn) {
        portENTER_CRITICAL(&s_mux);
        snprintf(s_lte.status_note, sizeof(s_lte.status_note),
                 "当前插在串口芯片(%04X:%04X)口，请换插到 ESP32-S3 左边【USB】口!",
                 s_lte.usb_vid, s_lte.usb_pid);
        s_lte.update_seq++;
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_INVALID_STATE;
    }

    /* If a previous scan is still running on NoModem's single-threaded shell, abort it cleanly with Ctrl-C first! */
    if (s_lte.scanning) {
        const char ctrl_c = 0x03;
        (void)cdc_tx_raw(&ctrl_c, 1);
        vTaskDelay(pdMS_TO_TICKS(120));
    }

    char buf[96];
    int n = snprintf(buf, sizeof(buf), "%s\r\n", cmd);
    if (n <= 0 || n >= 120) return ESP_ERR_INVALID_ARG;

    bool is_scan = (strncmp(cmd, "scan", 4) == 0);
    portENTER_CRITICAL(&s_mux);
    s_lte.demo_mode = false;
    s_lte.scanning = is_scan;
    if (is_scan) {
        s_lte.cell_count = 0;
    }
    char echo_ln[120];
    snprintf(echo_ln, sizeof(echo_ln), "lte> %s  (已下发到 S3)", cmd);
    append_raw_log_locked(echo_ln);
    snprintf(s_lte.status_note, sizeof(s_lte.status_note),
             is_scan ? "正在扫描 [%s] (约20~40秒，可点【停止扫描】随时中断)..."
                     : "正在执行 [%s] (约1~2秒出结果)...", cmd);
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);

    esp_err_t err = cdc_tx_raw(buf, (size_t)n);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_mux);
        s_lte.scanning = false;
        snprintf(s_lte.status_note, sizeof(s_lte.status_note), "USB 串口发送失败 (%s)", esp_err_to_name(err));
        s_lte.update_seq++;
        portEXIT_CRITICAL(&s_mux);
    }
    return err;
}

void rf_radar_lte_load_demo(void)
{
    static const rf_lte_cell_t demo_cells[] = {
        { 2585.0f, 41, 128, "TDD", 20, -49.2f, 14.8f, "460/00", "中国移动", 17421, 5120412 },
        { 1850.0f,  3, 214, "FDD", 20, -56.4f, 11.2f, "460/01", "中国联通", 19032, 3389104 },
        { 2120.0f,  1,  89, "FDD", 15, -61.8f,  8.7f, "460/11", "中国电信", 22105, 6821409 },
        { 2350.0f, 40, 305, "TDD", 20, -64.5f,  7.4f, "460/00", "中国移动", 17421, 5120415 },
        { 1870.0f,  3, 412, "FDD", 10, -72.1f,  4.9f, "460/11", "中国电信", 22105, 6821411 },
    };
    portENTER_CRITICAL(&s_mux);
    s_lte.demo_mode = true;
    s_lte.scanning = false;
    s_lte.cell_count = (int)(sizeof(demo_cells) / sizeof(demo_cells[0]));
    memcpy(s_lte.cells, demo_cells, sizeof(demo_cells));
    snprintf(s_lte.status_note, sizeof(s_lte.status_note),
             "【演示预览】已模拟 5 个 4G 基站；插上刷好 NoModem 的 ESP32-S3 自动切真机扫描！");
    snprintf(s_lte.raw_log, sizeof(s_lte.raw_log),
             "lte> scan (Demo Preview - Plug ESP32-S3 NoModem for real RF)\n"
             "2585.0  41  128  TDD  20MHz  -49.2dB  SNR 14.8  PLMN 460/00 (中国移动)\n"
             "1850.0   3  214  FDD  20MHz  -56.4dB  SNR 11.2  PLMN 460/01 (中国联通)\n"
             "2120.0   1   89  FDD  15MHz  -61.8dB  SNR  8.7  PLMN 460/11 (中国电信)");
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);
}

void rf_radar_lte_clear(void)
{
    portENTER_CRITICAL(&s_mux);
    s_lte.cell_count = 0;
    s_lte.demo_mode = false;
    s_lte.raw_log[0] = '\0';
    snprintf(s_lte.status_note, sizeof(s_lte.status_note),
             s_lte.usb_connected ? "已清空，点击频段按钮发起 NoModem 扫描"
                                 : "等待插上 ESP32-S3 (NoModem)，或点【演示预览】");
    s_lte.update_seq++;
    portEXIT_CRITICAL(&s_mux);
}

void rf_radar_lte_get_status(rf_lte_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_lte;
    portEXIT_CRITICAL(&s_mux);
}
