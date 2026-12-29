<div align="center">

# ESP32-P4 AI Agent · P4-Jarvis（小P 智行中控）

**基于 ESP32-P4 (10.1" 触摸大屏) + 标准 MCP 硬件服务端 + 自主操控 AI Agent + 自微调 7B LoRA (SFT + DPO) 的全栈桌面智能中控系统**

[English](README.md) | **简体中文**

[![CI](https://github.com/gtr868/esp32-p4-ai-agent/actions/workflows/ci.yml/badge.svg)](https://github.com/gtr868/esp32-p4-ai-agent/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/tag/gtr868/esp32-p4-ai-agent?style=flat-square&label=Release&color=6366F1)](https://github.com/gtr868/esp32-p4-ai-agent/releases)
![MCU](https://img.shields.io/badge/MCU-ESP32--P4%20(RISC--V%20400MHz)-E7352C?style=flat-square&logo=espressif&logoColor=white)
![MCP](https://img.shields.io/badge/Protocol-MCP%20Hardware%20Server-8B5CF6?style=flat-square)
![Demo](https://img.shields.io/badge/Try%20Now-Zero--Hardware%20--demo-10B981?style=flat-square)
![LLM](https://img.shields.io/badge/Local%20LLM-Qwen2.5--7B%20LoRA%20(SFT%2BDPO)-7B61FF?style=flat-square)
![License](https://img.shields.io/badge/License-MIT-1C8A4E?style=flat-square)

<br/>
<br/>

<img src="docs/images/ui_home.png" alt="ESP32-P4 10.1-inch LVGL Smart Home UI" width="86%">

</div>

---

## 核心差异化亮点

不同于停留在“云端语音聊天”的普通嵌入式 Demo，**ESP32-P4 AI Agent (P4-Jarvis OS)** 打通了从裸机硬件到端侧大模型的完整全栈闭环：

1. **免硬件 30 秒极速体验（`--demo` 虚拟开发板模式）**：只需运行 `python pc_ai_gateway/server.py --open-ui --demo`，内置的 **虚拟 ESP32-P4 模拟器（`demo_board.py`）** 立刻上线，在浏览器里零成本体验 Web 控制台、投屏与 MCP 工具。
2. **双层 MCP 硬件架构（板端原生 C + 电脑端 Python）**：固件内原生实现 **小智兼容 JSON-RPC 2.0 MCP Server**（`main/mcp_server.c`，`/api/mcp`），同时提供电脑端 stdio MCP Server（`pc_ai_gateway/mcp_server.py`），让 Claude Desktop / Cursor / Antigravity 直接操控摄像头、大屏与喇叭。
3. **平板级 iOS 液态玻璃 OS（`ui_tablet_os.c` / `ui_proactive_views.c` / `ui_theme.c`）**：支持上下滑两页液态玻璃控制中心、日/夜主题切换、StandBy 待机时钟、**ESP32-P4 2D PPA 硬件加速**、**ThorVG + Lottie** 矢量语音光环、**LVGL 9.6 TinyTTF** 矢量中文，以及 **Wi-Fi DPP 扫码免密配网**。
4. **主动智能 Proactive OS（`proactive_os.c` + `pc_ai_gateway/proactive_os.py`）**：实时 **AIDA64 电脑硬件监控副屏**（1–2 Hz 推送 CPU / 内存 / RTX GPU 显存温度 / 网速）、**视觉在席守护**（人脸识别主人欢迎播报 + 离席自动 `Win+L` 锁屏 + 陌生人告警）、四端 Stream Deck 场景宏、番茄钟与 SQLite 长期记忆库。
5. **端侧离线视觉与语音 AI（`face_who.cpp` + `offline_sr.c`）**：集成官方 **ESP-WHO / ESP-DL PIE SIMD** 人脸 5 点关键点检测 + MobileFaceNet 人脸识别（`/spiffs/face.db`），以及 **ESP-SR WakeNet9 + MultiNet7** 0ms 离线唤醒与本地中文指令控制。
6. **端到端自微调 7B 本地大模型（LoRA SFT + DPO）**：完整开源知识蒸馏脚本、SFT/DPO 数据集、LLaMA-Factory 配置、Loss 曲线与 Ollama `Modelfile`，消费级 8GB 显存笔记本 **~50 tok/s 离线零费用运行**。

---

## 实机与界面展示（v2.0 帧缓冲高清直出图集）

| 10.1 寸平板 OS 桌面（8大应用启动台 + 滑动声控） | iOS 18 液态玻璃控制中心（上下滑关闭 + 实时遥测） |
| :---: | :---: |
| ![10.1寸平板OS桌面](docs/images/ui_home.png) | ![iOS 18液态玻璃控制中心](docs/images/ui_control_center.png) |
| **AIDA64 电脑性能副屏（CPU/RTX 4060/网速）** | **FreeRTOS 双核负载、栈高水位线与崩溃黑匣子** |
| ![AIDA64电脑性能副屏](docs/images/ui_aida64.png) | ![FreeRTOS双核系统遥测](docs/images/ui_sys_profiler.png) |
| **Proactive OS 主动中枢网页端（四端场景 + 长期记忆）** | **ESP32-S3 4G LTE 被动射频雷达实验室** |
| ![Proactive OS网页中枢](docs/images/ui_proactive_web.png) | ![4G LTE射频雷达](docs/images/ui_rf_radar.png) |

---

## 分层系统架构

<div align="center">
  <img src="docs/images/architecture.svg" alt="ESP32-P4 AI Agent 分层系统架构" width="100%">
</div>

---

## 30 秒免硬件体验（`--demo` 模拟器模式）

即使手头没有 ESP32-P4 开发板，也可以立刻跑起来体验完整控制台：

```bash
git clone https://github.com/gtr868/esp32-p4-ai-agent.git
cd esp32-p4-ai-agent/pc_ai_gateway

pip install -r requirements.txt
copy config.example.json config.json

# 启动 Web 控制台 + 内置虚拟 ESP32-P4 开发板
python server.py --open-ui --demo
```

---

## 通过 MCP 协议让 Claude / Cursor 直接控制你的 ESP32-P4

`pc_ai_gateway/mcp_server.py` 零额外重型依赖，将 ESP32-P4 硬件能力封装为标准 MCP 工具。将以下配置加入 **Claude Desktop / Cursor / Antigravity** 的 MCP 配置文件即可直接对话操控硬件：

```json
{
  "mcpServers": {
    "esp32-p4-hardware": {
      "command": "python",
      "args": [
        "/path/to/esp32-p4-ai-agent/pc_ai_gateway/mcp_server.py",
        "--board-ip",
        "192.168.1.100"
      ]
    }
  }
}
```

> 将 `--board-ip 192.168.1.100` 替换为 `--demo`，即可在无真机环境下测试全部 6 个 MCP 硬件工具。

| MCP 工具名 | 硬件能力 | 返回形式 |
| :--- | :--- | :--- |
| `p4_get_status` | 读取 PSRAM 余量、Wi-Fi 6 / 以太网 IP、屏幕亮度、音量、摄像头帧率与 AI 状态 | JSON 实时遥测 |
| `p4_capture_photo` | 触发 OV5647 MIPI-CSI 硬件 ISP 实时拍照，让大模型直接“看见”物理世界 | 原生 MCP `image/jpeg` |
| `p4_capture_screen` | 抓取 10.1 寸 LVGL 触摸屏当前实时画面 | 原生 MCP `image/jpeg` |
| `p4_show_message` | 推送中英文消息到大屏，切换表情模式（`0–3`）或调节背光亮度（`15–100`） | 屏幕状态回执 |
| `p4_play_audio` | 控制 ES8311 播放提示音/音阶、调节喇叭音量（`0–100`）或麦增益（`24/30/36 dB`） | 音频状态回执 |
| `p4_speak_tts` | 合成语音并将 16kHz WAV 音频流直推至开发板 8Ω 2W 喇叭播报 | 播报结果回执 |

---

## 实测性能指标（真机实测）

| 关键维度 | 实测表现 | 说明 |
| :--- | :--- | :--- |
| **全链路流式语音首声延迟 (TTFA)** | **537 – 659 ms** | 单次 Chunked Binary TLV 流式边生边播（从 3.5s 串行请求直降 5×+）：ASR `123–134 ms` + LLM 首字 `175–198 ms` + 首句 TTS `15–29 ms` |
| **本地唤醒词快筛** | **~100 ms** | 离线 `sherpa-onnx` / 端侧 ESP-SR WakeNet9 + 0 ms 预缓存问候语音 |
| **本地 `xiaop-7b` 推理速度** | **~50 tokens/s** | RTX 4060 Laptop (8GB) + Ollama 运行 `Q4_K_M`（4.7 GB），0 API 费用 |
| **摄像头硬件 ISP 取景** | **~34.6 fps** (800×640) | OV5647 2-Lane MIPI-CSI → PSRAM 三缓冲 → 硬件 ISP，JPEG 编码约 13 ms |
| **板端底层实时遥测** | **32 个 FreeRTOS 任务** | 双核 CPU 负载、任务栈高水位线 (HWM)、SRAM 碎片率与崩溃黑匣子（`sys_profiler.c`） |

---

## 模型微调效果（LoRA SFT + DPO）

使用 [`lora_finetune_kit/`](lora_finetune_kit/) 在 **Qwen2.5-7B-Instruct** 上完成两阶段 **SFT（监督微调）+ DPO（直接偏好优化）** 训练并量化为 `Q4_K_M`：

| SFT 监督微调 Loss 曲线 | DPO 偏好对齐 Loss 曲线 |
| :---: | :---: |
| ![SFT Training Loss](lora_finetune_kit/sft_training_loss.png) | ![DPO Training Loss](lora_finetune_kit/dpo_training_loss.png) |

| 对比项 | 原始底座模型（Qwen2.5-7B-Instruct） | **自微调 `xiaop-7b`（SFT + DPO）** |
| :--- | :--- | :--- |
| **身份认知** | 自称“通义千问 / 大语言模型”，不了解硬件平台 | 精准认知自己运行在 ESP32-P4 10.1" 开发板与本地 GPU 上 |
| **语音播报适配** | 常输出大段 Markdown 列表与符号，TTS 朗读冗长生硬 | 稳定控制在 **1–3 句自然口语中文**，零 Markdown 符号，语音播报顺滑 |
| **工具调用与交互** | 偶发废话铺垫或偏离桌面管家角色 | 风格亲切利落，直接响应点歌、控屏、查天气与嵌入式问答 |

---

## 硬件兼容清单与烧录指南

| 模块 / 组件 | 规格与核心接口 | 状态 |
| :--- | :--- | :---: |
| **Waveshare ESP32-P4-WIFI6-DEV-KIT** | 400MHz 双核 RISC-V + ESP32-C6 Wi-Fi 6 + 32MB PSRAM + 16MB Flash | 已完整支持 |
| **10.1 寸 MIPI-DSI 触摸屏** | 2-Lane MIPI-DSI 电容触控 | 已完整支持 |
| **OV5647 MIPI-CSI 摄像头** | 2-Lane MIPI-CSI，SCCB I2C `0x36` | 已完整支持 |
| **音频系统** | 板载 ES8311 + 功放使能 `GPIO53` + 8Ω 2W 小喇叭 | 已完整支持 |
| **有线以太网** | 板载 IP101GRI RMII PHY（`MDC=31`, `MDIO=52`, `RST=51`, `CLK=50`） | 已完整支持 |
| **TF / SD 卡** | SDMMC 4-bit Slot 0 @ 20MHz（`LDO4`），与 Wi-Fi SDIO 完美共存 | 已完整支持 |
| **ESP32-S3 射频雷达伴侣** | 插至 USB Host 口，运行上游 NoModem `cell_scan` 被动扫描 | 可选扩展 |

> 完整引脚定义、16MB Flash 分区表与排错 FAQ 见 **[docs/HARDWARE_GUIDE.md](docs/HARDWARE_GUIDE.md)**。

### 方式 A：免编译一键烧录（推荐）
前往 [GitHub Releases](https://github.com/gtr868/esp32-p4-ai-agent/releases) 下载合并固件 `esp32-p4-ai-agent-v1.0.0-merged.bin`，或启用仓库内置的 [ESP Web Tools 浏览器在线刷机页](docs/flash/index.html)（在 Settings → Pages 开启 `docs/` 目录即可在 Chrome/Edge 中点击按钮直接刷机）：

```bash
pip install esptool
esptool.py --chip esp32p4 -p COM8 -b 460800 write_flash 0x0 esp32-p4-ai-agent-v1.0.0-merged.bin
```

### 方式 B：从源码编译（ESP-IDF v5.5.5+ / v6.1）

```bash
idf.py set-target esp32p4
idf.py build
idf.py -p COM8 flash monitor
```

### 启动 PC 网关 / 原生 Windows 桌面客户端（推荐）

```bash
cd pc_ai_gateway
pip install -r requirements.txt
copy config.example.json config.json
python check_env.py          # 一键体检依赖、配置、Ollama 与开发板连通性
```

* **原生 Windows 桌面软件（无黑框、无浏览器地址栏、系统托盘常驻）**：
  * 直接双击 **`pc_ai_gateway/小P智行中控.exe`**（或运行 `python desktop_app.py`，也支持加 `--demo` 免硬件试玩），基于 Edge WebView2 + 系统托盘 + 单实例唤醒，自动静默拉起 Ollama 与 AI 网关，点击关闭自动最小化到托盘后台守护 ESP32-P4；
  * 右键运行 **`create_desktop_shortcut.ps1`** 可一键生成桌面快捷方式（自动绑定本机路径与定制图标）；
  * 启动器源码 100% 开源（`desktop_app.py` + `desktop_launcher.cs`），运行 **`build_desktop_exe.bat`** 即可用 Windows 自带 `.NET csc.exe` 一键重新编译 `小P智行中控.exe`。
* **浏览器 / 跨平台启动**：
  ```bash
  python server.py --open-ui   # 启动网关 (:8765) 并打开 Web 控制台
  ```

---

## 演进路线图（v1.x → v2.x）

- [x] **v1.0**：ESP32-P4 10.1" 浅色 LVGL 中控、OV5647 硬件 ISP、ES8311 全双工语音、PC Agent 网关、Qwen2.5-7B LoRA (SFT+DPO) 与预编译合并固件
- [x] **v1.1**：标准 **MCP 硬件服务端**（`mcp_server.py`）、**免硬件 `--demo` 模拟器**（`demo_board.py`）、浏览器在线刷机页与 CI 自动化单元测试
- [x] **v2.0**：iOS 18 液态玻璃平板 OS（`ui_tablet_os.c`，上滑关闭 + 物理滑块声控）、2D PPA + ThorVG Lottie + TinyTTF、**单次流式边生边播（首声 TTFA 537–659 ms）**、**FreeRTOS 双核 Profiler 与崩溃黑匣子（`sys_profiler.c`）**、主动智能 Proactive OS & AIDA64 副屏、端侧 ESP-WHO 人脸识别、ESP-SR WakeNet9+MultiNet7、板端原生 20 工具 MCP 及 ESP32-S3 4G 雷达实测闭环
- [ ] **v2.1**：4.3" / 7" / 10.1" 多分辨率板卡配置 + Web 控制台一键 OTA 升级

---

## 参与贡献、安全与致谢

* 欢迎提交 Issue / PR，详见 [CONTRIBUTING.md](CONTRIBUTING.md)、[SECURITY.md](SECURITY.md) 与 [CHANGELOG.md](CHANGELOG.md)。
* 感谢 [Espressif ESP-IDF](https://github.com/espressif/esp-idf)、[LVGL](https://github.com/lvgl/lvgl)、[LLaMA-Factory](https://github.com/hiyouga/LLaMA-Factory)、[llama.cpp](https://github.com/ggml-org/llama.cpp)、[Ollama](https://ollama.com/)、[sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) 与 [ESP Web Tools](https://esphome.github.io/esp-web-tools/)。
* 可选外部伴侣固件参考：NoModem（AGPL-3.0，独立烧录于 ESP32-S3 节点，本仓库不包含其源码）。请遵守当地无线电管理法规，仅使用只收不发的被动扫描（`cell_scan`）模式。

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。
