<div align="center">

# P4-Jarvis · ESP32-P4 AI Agent（小P 智行中控）

**基于 ESP32-P4 (10.1" 触摸大屏) + 多模态 AI Agent + 自微调 7B LoRA 的全栈桌面智能中控系统**

**简体中文** | [English](README_EN.md)

[![CI](https://github.com/lou8989898989-sys/esp32-p4-ai-agent/actions/workflows/ci.yml/badge.svg)](https://github.com/lou8989898989-sys/esp32-p4-ai-agent/actions/workflows/ci.yml)
![MCU](https://img.shields.io/badge/MCU-ESP32--P4%20(RISC--V%20400MHz)-E7352C?style=flat-square&logo=espressif&logoColor=white)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5%20%2F%20v6.1-00979D?style=flat-square)
![Python](https://img.shields.io/badge/PC%20Gateway-Python%203.9%2B-3776AB?style=flat-square&logo=python&logoColor=white)
![LLM](https://img.shields.io/badge/Local%20LLM-Qwen2.5--7B%20LoRA%20(SFT%2BDPO)-7B61FF?style=flat-square)
![License](https://img.shields.io/badge/License-MIT-green?style=flat-square)

<br/>
<br/>

<img src="docs/images/ui_home.png" alt="ESP32-P4 10.1-inch LVGL Smart Home UI" width="86%">

</div>

---

## 实机与界面展示（全新浅色智行风 UI）

| 10.1 寸大屏智控首页 (LVGL) | PC 端 AI Agent Web 控制台 |
| :---: | :---: |
| ![10.1寸大屏智控首页](docs/images/ui_home.png) | ![PC端AI Agent控制台](docs/images/ui_web_console.png) |
| **多步自主操控 Agent（视觉看屏 + 工具调用）** | **10.1 寸真机实拍 · 4G 射频雷达实验室** |
| ![自主操控Agent演示](docs/images/ui_agent_tools.jpg) | ![4G射频雷达实拍](docs/images/hardware_rf_radar.jpg) |

---

## 项目简介

**ESP32-P4 AI Agent（P4-Jarvis / 小P 智行中控）** 是一个软硬结合、端云协同的开源桌面级多模态 AI 中控系统。
硬件端基于 **Waveshare ESP32-P4-WIFI6-DEV-KIT**（双核 400MHz RISC-V + 板载 ESP32-C6 Wi-Fi 6 + 32MB PSRAM），外接 **10.1 寸 MIPI-DSI 触摸屏**、**OV5647 MIPI-CSI 摄像头** 与 **音频功放喇叭**；软件端搭配 **PC 本地 AI Agent 网关** 及 **自微调 7B 本地大模型（`xiaop-7b`）**，实现低延迟语音唤醒对话、视觉拍图识物、多引擎切换、电脑与平板/手机自主 GUI 操控、实时投屏镜像以及可选的 ESP32-S3 4G 射频雷达联动。

### 核心特性

* **ESP32-P4 全功能嵌入式固件（C / ESP-IDF / LVGL）**
  * **10.1 寸浅色智行风 LVGL 界面**：内置中文字库、自定义桌面伙伴形象、实时智能体工作状态播报与多页触控中控台。
  * **多模态音视频引擎**：MIPI-CSI（OV5647 + 硬件 ISP）实时预览与拍照识物（`camera_engine.c`），ES8311 全双工拾音与 8Ω 2W TTS 播报（`audio_engine.c`）。
  * **双网络与内嵌门户**：支持 Wi-Fi 6（ESP-Hosted）与 RMII 有线以太网、SNTP 自动校时、NVS 掉电配置持久化（`net_manager.c`），内置板端 Web 门户（`web_portal.c`）。
  * **丰富外设扩展**：实时 10.1 寸局域网屏幕镜像（`screen_mirror.c`）、USB Host HID 键鼠 / MSC U盘 / SD 卡存储、BLE 中继以及 ESP32-S3 4G 被动射频雷达界面（`rf_radar.c`）。
* **PC 多引擎 AI Agent 中转网关（Python）**
  * **三引擎自由切换**：支持本地离线 **Ollama (`xiaop-7b`)**、云端 OpenAI 兼容接口（如 **DeepSeek** / 阿里百炼等）以及 **Meta Muse** 云端桥接（`muse_bridge.py`）。
  * **极速语音交互链路**：离线中文唤醒词快筛（`sherpa-onnx`）、18 秒免唤醒连续对话窗口、常驻热启动 TTS（`speech_worker.py`）与 HTTPS Keep-Alive 长连接池。
  * **跨端自主操控 Agent**：支持 Windows 桌面视觉理解与多步 GUI 自主操作（`tools_agent.py`）、Android (ADB) / HarmonyOS (HDC) 无线操控（`android_agent.py`）与在线/本地音乐点歌台（`music_engine.py`）。
* **低成本 LoRA SFT + DPO 微调套件（`lora_finetune_kit/`）**
  * 完整提供知识蒸馏扩增脚本、SFT/DPO 数据集、LLaMA-Factory 配置文件、Ollama `Modelfile` 及 AutoDL 微调实战教程，单张 RTX 4090 不到 ¥5 元即可完成微调，并在 8GB 显存笔记本（如 RTX 4060）上 0 成本离线运行。

---

## 系统架构

```mermaid
flowchart LR
    subgraph Hardware["ESP32-P4 硬件终端 (ESP-IDF + LVGL)"]
        UI["10.1 寸 MIPI-DSI 触控屏"]
        CAM["OV5647 MIPI-CSI 摄像头"]
        AUD["麦克风 / 8Ω 喇叭"]
        NET["ESP32-C6 Wi-Fi 6 / RMII 以太网"]
        S3["可选: ESP32-S3 射频雷达节点"]
        UI <--> NET
        CAM --> NET
        AUD <--> NET
        S3 -.->|UART / USB| NET
    end

    subgraph Gateway["PC AI Agent 中转网关 (Python :8765)"]
        SRV["server.py + Web 控制台"]
        STT["本地唤醒 / 语音识别 (local_stt.py)"]
        TTS["热启动 TTS (speech_worker.py)"]
        AGT["自主控制 Agent (tools_agent / android_agent)"]
        MUS["音乐点歌台 (music_engine.py)"]
        SRV <--> STT
        SRV <--> TTS
        SRV <--> AGT
        SRV <--> MUS
    end

    subgraph Brains["多引擎 AI 大脑"]
        OLLAMA["本地 Ollama: xiaop-7b (LoRA SFT+DPO)"]
        CLOUD["云端 OpenAI 兼容 LLM (DeepSeek 等)"]
        MUSE["可选: Meta Muse Bridge"]
    end

    subgraph Targets["受控目标设备"]
        WIN["Windows PC 桌面应用"]
        MOB["Android / HarmonyOS 平板手机"]
    end

    NET <==>|HTTP / WebSocket| SRV
    SRV <--> OLLAMA
    SRV <--> CLOUD
    SRV <--> MUSE
    AGT --> WIN
    AGT --> MOB
```

---

## 实测性能指标

| 关键维度 | 实测表现 | 说明 |
| :--- | :--- | :--- |
| **本地唤醒词快筛** | ~100 ms | 离线 `sherpa-onnx` 中文语音快筛 + 0 ms 预缓存问候语音 |
| **热启动语音合成 (TTS)** | 15 – 50 ms | 常驻子进程 `speech_worker.py`，较冷启动提速约 **40×** |
| **本地 `xiaop-7b` 推理速度** | ~50 tokens/s | RTX 4060 Laptop (8GB) + Ollama 运行 `Q4_K_M`（4.7 GB），完全离线 0 费用 |
| **摄像头硬件 ISP 取景** | ~34.6 fps (800×640) | OV5647 MIPI-CSI 2-Lane → ESP32-P4 硬件 ISP，单张 JPEG 编码约 13 ms |
| **板端内存余量** | ~16.5 MB 空闲 PSRAM | 10.1" LVGL + Wi-Fi 6 + 音视频 + 摄像头全开状态下稳定运行 |

---

## 模型微调效果（LoRA SFT + DPO）

使用 `lora_finetune_kit/` 在 **Qwen2.5-7B-Instruct** 上完成两阶段 **SFT（监督微调）+ DPO（直接偏好优化）** 训练，最终量化为 `Q4_K_M` 部署至本地 Ollama：

| SFT 监督微调 Loss 曲线 | DPO 偏好对齐 Loss 曲线 |
| :---: | :---: |
| ![SFT Training Loss](lora_finetune_kit/sft_training_loss.png) | ![DPO Training Loss](lora_finetune_kit/dpo_training_loss.png) |

### 微调前后交互风格对比

| 对比项 | 原始底座模型（Qwen2.5-7B-Instruct） | **自微调 `xiaop-7b`（SFT + DPO）** |
| :--- | :--- | :--- |
| **身份认知** | 自称“通义千问 / 大语言模型”，不了解硬件平台 | 精准认知自己运行在 ESP32-P4 10.1" 开发板与本地 GPU 上 |
| **语音播报适配** | 常输出大段 Markdown 列表与符号，TTS 朗读冗长生硬 | 稳定控制在 **1–3 句自然口语中文**，零 Markdown 符号，语音播报顺滑 |
| **工具调用与交互** | 偶发废话铺垫或偏离桌面管家角色 | 风格亲切利落，直接响应点歌、控屏、查天气与嵌入式问答 |

---

## 硬件清单与关键接口

| 模块 / 组件 | 推荐型号与核心接口参数 | 必需 / 可选 |
| :--- | :--- | :---: |
| 主控开发板 | Waveshare **ESP32-P4-WIFI6-DEV-KIT**（双核 400MHz RISC-V + ESP32-C6 Wi-Fi 6 + 32MB PSRAM） | 必需 |
| 显示屏 | 10.1 寸 MIPI-DSI 电容触摸屏（2-Lane DSI） | 必需 |
| 摄像头 | OV5647 MIPI-CSI 摄像头模块（2-Lane CSI，I2C 地址 `0x36`） | 必需 |
| 音频输出 | 板载 ES8311 编解码 + 功放使能 `GPIO53` + 8Ω 2W 小喇叭 | 必需 |
| 有线以太网 | 板载 IP101GRI RMII PHY（MDC `GPIO31` / MDIO `GPIO52` / RST `GPIO51` / CLK `GPIO50`） | 板载自带 |
| PC AI 网关主机 | Windows 10/11 PC（本地运行 `xiaop-7b` 建议 8GB+ 显存 GPU） | 必需 |
| 射频雷达伴侣节点 | 任意 ESP32-S3 开发板（插至开发板 USB Host 口，刷入上游 NoModem `cell_scan`） | 可选 |

> 完整引脚定义、16MB Flash 分区表、免编译一键烧录与常见排错见 **[硬件接线与排错指南 (docs/HARDWARE_GUIDE.md)](docs/HARDWARE_GUIDE.md)**。

---

## 仓库目录结构

```text
esp32-p4-ai-agent/
├── .github/                    # GitHub Actions CI 自动检查与 Issue 模板
├── CMakeLists.txt              # ESP-IDF 顶层构建配置
├── partitions.csv              # ESP32-P4 Flash 分区表
├── sdkconfig.defaults          # ESP-IDF 默认配置
├── dependencies.lock           # ESP Component Registry 依赖锁定
├── docs/images/                # 实机与界面展示高清图集
├── main/                       # ESP32-P4 固件核心源码 (C)
│   ├── main.c                  # LVGL 主界面与系统调度入口
│   ├── ai_brain.c/.h           # 多模态 AI 客户端、流式解析与引擎切换
│   ├── audio_engine.c/.h       # 录音与音频/TTS 播放引擎
│   ├── camera_engine.c/.h      # MIPI-CSI 摄像头驱动与图像编码
│   ├── net_manager.c/.h        # Wi-Fi 6 / 以太网 / SNTP / NVS 网络管理
│   ├── web_portal.c/.h         # 板端内嵌 HTTP 配置门户
│   ├── screen_mirror.c/.h      # 局域网实时屏幕镜像服务
│   ├── rf_radar.c/.h           # ESP32-S3 4G 射频雷达协议解析与界面联动
│   ├── muse_ble_relay.c/.h     # BLE 中继模块
│   ├── usb_hid_input.c/.h      # USB Host HID 键鼠支持
│   ├── usb_msc_storage.c/.h    # USB Host U盘存储支持
│   ├── sd_storage.c/.h         # SD 卡读写管理
│   └── font_zh_*.c / mascot_*  # 内置中文字库与视觉素材
├── pc_ai_gateway/              # PC 端多引擎 AI Agent 网关 (Python)
│   ├── server.py               # 核心 HTTP/WebSocket 网关服务 (:8765)
│   ├── index.html              # 浅色智行风 Web 控制台 & 音乐点歌台前端
│   ├── tools_agent.py          # Windows PC 视觉操控与工具调用引擎
│   ├── android_agent.py        # Android (ADB) / HarmonyOS (HDC) 设备控制
│   ├── local_stt.py            # 离线中文唤醒词与语音识别 (sherpa-onnx)
│   ├── speech_worker.py        # 常驻热启动 TTS 播报进程
│   ├── music_engine.py         # 音乐搜索与双端音频路由引擎
│   ├── muse_bridge.py          # 可选 Meta Muse 云端桥接适配层
│   ├── p4_mirror.py            # PC 端 10.1 寸开发板实时投屏查看器
│   ├── config.example.json     # 脱敏配置文件模板（复制为 config.json 使用）
│   └── requirements.txt        # Python 依赖清单
└── lora_finetune_kit/          # 小P 7B 模型 LoRA SFT + DPO 微调套件
    ├── AutoDL_微调小P完整教程.md
    ├── expand_dataset.py       # 知识蒸馏数据扩增脚本
    ├── xiaop_dataset*.json     # SFT 问答微调数据集
    ├── xiaop_dpo.json          # DPO 偏好对齐数据集
    ├── train/dpo/merge_*.yaml  # LLaMA-Factory 训练与合并配置
    ├── Modelfile               # Ollama 本地导入配置
    └── *_training_loss.png     # 实测 SFT / DPO Loss 曲线图
```

---

## 快速开始

### 1. 编译与烧录 ESP32-P4 固件

请先安装 **ESP-IDF v5.5.5+ / v6.1** 开发环境，然后执行：

```bash
git clone https://github.com/lou8989898989-sys/esp32-p4-ai-agent.git
cd esp32-p4-ai-agent

idf.py set-target esp32p4
idf.py build
idf.py -p COM8 flash monitor   # 将 COM8 替换为你的实际串口号
```

烧录启动后，在 10.1 寸屏幕的「网络设置」页连接 Wi-Fi（或插入网线），记录开发板获取到的局域网 IP。

### 2. 配置并启动 PC AI Agent 网关

```bash
cd pc_ai_gateway

# 1. 安装 Python 依赖
pip install -r requirements.txt

# 2. 复制配置文件模板并填入你的 API Key 与开发板 IP
copy config.example.json config.json

# 3. 运行一键环境自检（检查依赖、配置、Ollama 与开发板连通性）
python check_env.py
```

编辑 `pc_ai_gateway/config.json`：
* `cloud_chat_url` / `cloud_model` / `cloud_api_key`：支持任意 OpenAI 兼容接口（DeepSeek、通义千问、硅基流动或本机 Ollama `http://127.0.0.1:11434/v1/chat/completions`）。
* `board_ip`：填入 ESP32-P4 开发板的局域网 IP。

启动网关（自动打开浏览器控制台 `http://127.0.0.1:8765`）：

```bash
python server.py --open-ui
# 或者 Windows 直接双击运行 start_xiaop.bat
```

如需在电脑上实时镜像查看 10.1 寸开发板画面：

```bash
python p4_mirror.py --ip <你的开发板IP>
```

### 3. （可选）微调并离线部署专属 `xiaop-7b` 模型

参考完整图文步骤：[lora_finetune_kit/AutoDL_微调小P完整教程.md](lora_finetune_kit/AutoDL_微调小P完整教程.md)。
完成量化得到 `xiaop-7b-q4_k_m.gguf` 后，放入 `lora_finetune_kit/` 目录并导入本机 Ollama：

```bash
cd lora_finetune_kit
ollama create xiaop-7b -f Modelfile
```

### 4. （可选）联动 ESP32-S3 4G 被动射频雷达

本固件中的 `main/rf_radar.c` 支持通过串口/USB 接收运行开源项目 **NoModem**（`cell_scan` 被动扫描模式，AGPL-3.0 协议）的 ESP32-S3 开发板数据，并在 10.1 寸大屏上实时可视化附近 4G 基站频段与信号强度。

> 请遵守当地无线电管理法规，仅使用只收不发的被动扫描（`cell_scan`）模式进行学习与测试。

---

## 安全与隐私说明

* 所有敏感凭证（`config.json`、`muse_pairing.json`、`muse_identity.json`）、本地摄像头抓拍图片（`captures/`）、离线语音/大模型权重文件均已通过 `.gitignore` 与 CI 安全门禁严格隔离，**切勿将个人 API Key 或真实设备配对令牌提交到公开仓库**。

---

## 参与贡献与致谢

欢迎通过 [Issues](https://github.com/lou8989898989-sys/esp32-p4-ai-agent/issues) 或 Pull Request 参与改进，详见 [CONTRIBUTING.md](CONTRIBUTING.md)。

* [Espressif ESP-IDF](https://github.com/espressif/esp-idf) & [Waveshare ESP32-P4 Platform](https://www.waveshare.net/wiki/ESP32-P4-WIFI6-DEV-KIT)
* [LVGL](https://github.com/lvgl/lvgl) 嵌入式图形库
* [LLaMA-Factory](https://github.com/hiyouga/LLaMA-Factory) / [llama.cpp](https://github.com/ggml-org/llama.cpp) / [Ollama](https://ollama.com/)
* [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) 离线语音识别
* 可选外部伴侣固件参考：NoModem（AGPL-3.0，独立烧录于 ESP32-S3 伴侣节点，本仓库不包含其源码）

---

## 开源协议

本项目主体代码基于 [MIT License](LICENSE) 开源。
