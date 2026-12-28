# 硬件接线、固件架构与常见问题排错指南（Hardware & Troubleshooting Guide）

本文档整理了 **ESP32-P4 AI Agent (P4-Jarvis)** 基于 **Waveshare ESP32-P4-WIFI6-DEV-KIT** 的硬件接口定义、Flash 分区布局、一键免编译烧录步骤及常见排错方案。

---

## 一、 核心硬件接口与板载引脚分配

| 子系统 | 芯片 / 器件 | 总线与引脚配置 | 工程实现亮点 |
| :--- | :--- | :--- | :--- |
| **主控与无线** | ESP32-P4 + 板载 ESP32-C6 | 400MHz 双核 RISC-V + 32MB PSRAM；ESP32-C6 通过 SDIO Slot 1 (ESP-Hosted) 提供 Wi-Fi 6 / BLE | 无线与算力解耦，Wi-Fi 吞吐稳定 |
| **10.1 寸触摸屏** | 10.1" MIPI-DSI 电容屏 | 板载 MIPI-DSI 2-Lane 接口 + I2C 触摸 | 内置 20px / 28px 中文字库，LVGL 浅色智行风多页 UI |
| **摄像头模组** | OV5647（SCCB I2C `0x36`） | 板载 MIPI-CSI 2-Lane 接口（`RAW8 800×640 @ 50fps`） | 32MB PSRAM **三缓冲（128B 缓存行对齐）** + 硬件 ISP (AWB/CCM) + 硬件 JPEG DMA 编码（~13ms/张） |
| **音频输入输出** | ES8311 + 8Ω 2W 喇叭 | I2S 标准全双工（16kHz 单声道，20ms/帧），功放使能 `GPIO53` | 含 DC 偏置消除 RMS 电平计、0.35s 防啸叫回声缓冲与语音打断（Barge-in） |
| **有线以太网** | IP101GRI RMII PHY | `MDC=GPIO31`, `MDIO=GPIO52`, `PHY_RST=GPIO51`, `RMII_CLK=GPIO50` | 与 Wi-Fi 6 双网冗余，插网线自动切有线并同步 SNTP |
| **TF / SD 存储** | 板载 MicroSD 卡槽 | SDMMC 4-bit **Slot 0 @ 20MHz**（片内 `LDO4` 供电） | 降频至 20MHz 与 ESP32-C6 Wi-Fi SDIO Slot 1 完美共存不冲突 |
| **USB Host 外设** | USB 2 / 3 / 4 接口 | 板载 USB Host Hub | 支持热插拔 USB 键鼠（HID）、U 盘（MSC）以及 **ESP32-S3 4G 被动射频雷达**（USB CDC-ACM） |

---

## 二、 16MB Flash 分区表设计（`partitions.csv`）

| 分区名 | 类型 | 起始偏移 | 大小 | 用途说明 |
| :--- | :--- | :--- | :--- | :--- |
| `bootloader` | 系统引导 | `0x2000` | — | ESP32-P4 二级引导程序（DIO / 80MHz / 16MB） |
| `partition-table` | 分区表 | `0x8000` | `0x1000` | 分区表二进制描述 |
| `nvs` | `data/nvs` | `0x9000` | 24 KB (`0x6000`) | 掉电保存 Wi-Fi 凭据、AI 引擎配置与系统参数 |
| `phy_init` | `data/phy` | `0xf000` | 4 KB (`0x1000`) | 射频校准参数 |
| `factory` | `app/factory` | `0x10000` | **6 MB** (`0x600000`) | 主固件（容纳 LVGL 9.6、Proactive OS、ESP-WHO、MCP 与中文字库） |
| `storage` | `data/spiffs` | `0x610000` | **4 MB** (`0x400000`) | `/spiffs/zh.ttf` 矢量中文字库与 `/spiffs/face.db` 本地人脸特征库 |
| `model` | `data/spiffs` | `0xA10000` | **5.875 MB** (`0x5E0000`) | ESP-SR WakeNet9 + MultiNet7 离线语音识别模型分区（`srmodels.bin`） |

---

## 三、 免编译一键烧录（使用 GitHub Releases 合并固件）

如果你不想在本地配置 ESP-IDF 编译环境，可以直接前往本仓库的 **Releases** 页面下载 `esp32-p4-ai-agent-v1.0.0-merged.bin`，然后用 Python 安装 `esptool` 一行刷机：

```bash
pip install esptool
esptool.py --chip esp32p4 -p COM8 -b 460800 write_flash 0x0 esp32-p4-ai-agent-v1.0.0-merged.bin
```
*(将 `COM8` 替换为设备管理器中开发板的实际串口号；Linux/macOS 通常为 `/dev/ttyACM0` 或 `/dev/cu.usbmodem*`。)*

---

## 四、 常见问题排查（FAQ）

### 1. 烧录提示 `Access is denied` / `COM8 拒绝访问`
* **原因**：其他终端的 `idf.py monitor` 或串口调试助手正占用该 COM 口。
* **解决**：关闭占用的串口监视器窗口，或重新插拔 Type-C 数据线即可恢复。

### 2. 开发板连不上 PC AI 网关（`ESP_ERR_HTTP_CONNECT`）
1. 先在电脑端运行自检脚本：
   ```bash
   python pc_ai_gateway/check_env.py
   ```
2. 确认电脑与 ESP32-P4 在**同一个局域网 / 手机热点**下；
3. 检查 **Windows 防火墙** 是否放行了入站端口 **`TCP 8765`**；
4. 如果电脑开启了代理工具的 TUN/虚拟网卡模式（如 `198.18.x.x`），网关已内置 `_is_good_lan_ip()` 自动过滤虚拟网段，但仍建议在 `config.json` 中核对 `board_ip` 与屏幕顶部显示一致。

### 3. 启动本地 `xiaop-7b` 时提示连不上 Ollama
* 确认 Ollama 正在后台运行（`ollama serve`），且已通过 `ollama create xiaop-7b -f lora_finetune_kit/Modelfile` 导入模型；
* 在浏览器或终端访问 `http://127.0.0.1:11434/api/tags`，确认列表里包含 `xiaop-7b`。

### 4. 插入 ESP32-S3 后射频雷达无扫描输出
* 请确认 ESP32-S3 插在 ESP32-P4 开发板的 **USB Host 口（USB 2/3/4）**，且使用的是支持数据传输的 Type-C 线（插在 ESP32-S3 原生 **USB** 口而非仅供电/UART 口）；
* 首次使用前，可在 10.1 寸射频雷达界面点击 **【演示预览】** 验证 UI 解析链路是否正常。
