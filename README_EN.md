<div align="center">

# ESP32-P4 AI Agent (P4-Jarvis)

**A Full-Stack Multimodal Desktop AI Companion on ESP32-P4 (10.1" LVGL Touchscreen) + PC Autonomous Agent Gateway + Fine-Tuned Local 7B LoRA (SFT + DPO)**

[简体中文](README.md) | **English**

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

## Live UI & Hardware Showcase

| 10.1" LVGL Smart Home Dashboard | PC AI Agent Web Console (Bi-Directional Sync) |
| :---: | :---: |
| ![10.1-inch LVGL Home UI](docs/images/ui_home.png) | ![PC Web Console](docs/images/ui_web_console.png) |
| **Multi-Step Autonomous PC Control Agent** | **10.1" Hardware Photo · 4G LTE Passive RF Radar** |
| ![Autonomous Agent Demo](docs/images/ui_agent_tools.jpg) | ![4G RF Radar Hardware](docs/images/hardware_rf_radar.jpg) |

---

## Overview

**ESP32-P4 AI Agent (P4-Jarvis)** is an open-source, hardware-software co-designed multimodal desktop AI hub.
On the hardware side, it runs on the **Waveshare ESP32-P4-WIFI6-DEV-KIT** (Dual-Core 400MHz RISC-V + onboard ESP32-C6 Wi-Fi 6 + 32MB PSRAM) driving a **10.1" MIPI-DSI touchscreen**, an **OV5647 MIPI-CSI camera** with hardware ISP, and full-duplex audio via **ES8311**. On the host side, a lightweight **Python AI Agent Gateway** bridges the board with local offline LLMs (**Ollama `xiaop-7b`**, LoRA SFT + DPO fine-tuned), cloud OpenAI-compatible models (**DeepSeek**, etc.), and optional **Meta Muse**, enabling low-latency voice interaction, vision Q&A, autonomous Windows/Android/HarmonyOS GUI control, live screen mirroring, and an optional ESP32-S3 passive 4G LTE RF radar view.

### Key Highlights

* **Full-Featured ESP32-P4 Firmware (C / ESP-IDF / LVGL)**
  * **10.1" Light Smart-Hub UI**: Built-in CJK fonts, custom animated companion mascot, real-time agent status telemetry, and touch navigation.
  * **Multimodal Vision & Audio**: MIPI-CSI OV5647 hardware-ISP live preview & snapshot vision Q&A (`camera_engine.c`), plus ES8311 recording and 8Ω 2W TTS audio playback (`audio_engine.c`).
  * **Dual Networking & Embedded Portal**: Wi-Fi 6 via ESP-Hosted (ESP32-C6) + RMII Ethernet (IP101GRI), SNTP time sync, NVS persistence (`net_manager.c`), and an onboard HTTP configuration portal (`web_portal.c`).
  * **Rich Peripheral Stack**: LAN live screen mirroring (`screen_mirror.c`), USB Host HID (keyboard/mouse) & MSC (USB drives), SD card storage, BLE relay, and ESP32-S3 passive RF radar dashboard (`rf_radar.c`).
* **Multi-Engine PC AI Agent Gateway (Python)**
  * **Hot-Swappable AI Engines**: Seamlessly switch between offline **Ollama (`xiaop-7b`)**, cloud OpenAI-compatible APIs (**DeepSeek** / DashScope / SiliconFlow), and optional **Meta Muse** (`muse_bridge.py`).
  * **Low-Latency Voice Pipeline**: Offline fast wake-word filtering (`sherpa-onnx`), 18s continuous wake-free conversation window, warm-process TTS worker (`speech_worker.py`), and persistent HTTPS Keep-Alive pooling.
  * **Cross-Device Autonomous Control**: Visual multi-step Windows desktop GUI automation (`tools_agent.py`), wireless Android (ADB) / HarmonyOS (HDC) tablet/phone control (`android_agent.py`), and dual-output music streaming (`music_engine.py`).
* **Reproducible LoRA SFT + DPO Fine-Tuning Kit (`lora_finetune_kit/`)**
  * Includes knowledge-distillation dataset expansion scripts, SFT & DPO datasets, LLaMA-Factory YAML configs, Ollama `Modelfile`, and a complete end-to-end training & `Q4_K_M` GGUF quantization guide (< \$1 USD cloud GPU cost, runs 100% offline on an 8GB laptop GPU).

---

## System Architecture

```mermaid
flowchart LR
    subgraph Hardware["ESP32-P4 Hardware Terminal (ESP-IDF + LVGL)"]
        UI["10.1-inch MIPI-DSI Touchscreen"]
        CAM["OV5647 MIPI-CSI Camera"]
        AUD["Microphone / 8Ω Speaker"]
        NET["ESP32-C6 Wi-Fi 6 / RMII Ethernet"]
        S3["Optional: ESP32-S3 RF Radar Node"]
        UI <--> NET
        CAM --> NET
        AUD <--> NET
        S3 -.->|UART / USB| NET
    end

    subgraph Gateway["PC AI Agent Gateway (Python :8765)"]
        SRV["server.py + Web Console"]
        STT["Offline Wake-Word / STT (local_stt.py)"]
        TTS["Warm TTS Worker (speech_worker.py)"]
        AGT["Autonomous Agent (tools_agent / android_agent)"]
        MUS["Music Engine (music_engine.py)"]
        SRV <--> STT
        SRV <--> TTS
        SRV <--> AGT
        SRV <--> MUS
    end

    subgraph Brains["Multi-Engine AI Brains"]
        OLLAMA["Local Ollama: xiaop-7b (LoRA SFT+DPO)"]
        CLOUD["Cloud OpenAI-Compatible LLM (DeepSeek, etc.)"]
        MUSE["Optional: Meta Muse Bridge"]
    end

    subgraph Targets["Controlled Devices"]
        WIN["Windows PC Desktop Apps"]
        MOB["Android / HarmonyOS Tablet & Phone"]
    end

    NET <==>|HTTP / WebSocket| SRV
    SRV <--> OLLAMA
    SRV <--> CLOUD
    SRV <--> MUSE
    AGT --> WIN
    AGT --> MOB
```

---

## Measured Performance Benchmarks

| Metric | Measured Result | Notes |
| :--- | :--- | :--- |
| **Offline Wake-Word Screening** | ~100 ms | Local `sherpa-onnx` fast screening + 0 ms pre-cached wake greeting |
| **Warm-Process TTS Latency** | 15 – 50 ms | Persistent `speech_worker.py` (~**40×** faster than cold start) |
| **Local `xiaop-7b` Throughput** | ~50 tokens/s | RTX 4060 Laptop (8GB) via Ollama (`Q4_K_M`, 4.7 GB), \$0 API cost |
| **Camera Hardware ISP Preview** | ~34.6 fps (800×640) | OV5647 2-Lane MIPI-CSI → ESP32-P4 HW ISP; JPEG encode ~13 ms |
| **Runtime PSRAM Headroom** | ~16.5 MB free | Out of 32 MB PSRAM with 10.1" LVGL + Wi-Fi 6 + Camera + Audio active |

---

## LoRA SFT + DPO Fine-Tuning Results

Two-stage **SFT + DPO** LoRA fine-tuning on **Qwen2.5-7B-Instruct** using `lora_finetune_kit/`, quantized to `Q4_K_M` for zero-cost offline execution via Ollama:

| SFT Training Loss | DPO Preference Alignment Loss |
| :---: | :---: |
| ![SFT Training Loss](lora_finetune_kit/sft_training_loss.png) | ![DPO Training Loss](lora_finetune_kit/dpo_training_loss.png) |

---

## Hardware BOM & Key Interfaces

| Component | Specification / Pinout | Status |
| :--- | :--- | :---: |
| Main Board | Waveshare **ESP32-P4-WIFI6-DEV-KIT** (400MHz Dual RISC-V + ESP32-C6 Wi-Fi 6 + 32MB PSRAM) | Required |
| Display | 10.1" MIPI-DSI Capacitive Touchscreen (2-Lane DSI) | Required |
| Camera | OV5647 MIPI-CSI Module (2-Lane CSI, I2C `0x36`) | Required |
| Audio | Onboard ES8311 Codec + Amp Enable `GPIO53` + 8Ω 2W Speaker | Required |
| Ethernet PHY | Onboard IP101GRI RMII (MDC `GPIO31`, MDIO `GPIO52`, RST `GPIO51`, CLK `GPIO50`) | Onboard |
| Host Gateway PC | Windows 10/11 PC (8GB+ GPU recommended for local `xiaop-7b`) | Required |
| Companion RF Node | Any ESP32-S3 board plugged into USB Host port (flashed with upstream NoModem `cell_scan`) | Optional |

> For detailed pinout, 16MB Flash layout, zero-compile flashing, and troubleshooting FAQ, see **[docs/HARDWARE_GUIDE.md](docs/HARDWARE_GUIDE.md)** and **[CHANGELOG.md](CHANGELOG.md)**.

---

## Quick Start

### 1. Build & Flash ESP32-P4 Firmware

Requires **ESP-IDF v5.5.5+ / v6.1**:

```bash
git clone https://github.com/lou8989898989-sys/esp32-p4-ai-agent.git
cd esp32-p4-ai-agent

idf.py set-target esp32p4
idf.py build
idf.py -p COM8 flash monitor   # Replace COM8 with your serial port
```

Connect the board to Wi-Fi (or Ethernet) from the 10.1" screen and note its LAN IP address.

### 2. Configure & Launch PC AI Gateway

```bash
cd pc_ai_gateway
pip install -r requirements.txt
copy config.example.json config.json
python check_env.py
```

Fill in your OpenAI-compatible API endpoint / Ollama URL and `board_ip` inside `pc_ai_gateway/config.json`, then launch:

```bash
python server.py --open-ui
```

To mirror the 10.1" ESP32-P4 screen live on your PC:

```bash
python p4_mirror.py --ip <BOARD_IP>
```

### 3. (Optional) Deploy Local `xiaop-7b` via Ollama

See [lora_finetune_kit/AutoDL_微调小P完整教程.md](lora_finetune_kit/AutoDL_微调小P完整教程.md) for full SFT + DPO fine-tuning & GGUF quantization steps. Once `xiaop-7b-q4_k_m.gguf` is placed in `lora_finetune_kit/`:

```bash
cd lora_finetune_kit
ollama create xiaop-7b -f Modelfile
```

### 4. (Optional) ESP32-S3 Passive 4G LTE RF Radar

`main/rf_radar.c` visualizes passive LTE cell scan telemetry received over USB/UART from an ESP32-S3 running the upstream **NoModem** (`cell_scan`, AGPL-3.0) project. Always comply with local radio regulations and use receive-only `cell_scan` mode.

---

## Contributing & Acknowledgements

Contributions, hardware board reports, and PRs are welcome! See [CONTRIBUTING.md](CONTRIBUTING.md).

* [Espressif ESP-IDF](https://github.com/espressif/esp-idf) & [Waveshare ESP32-P4 Platform](https://www.waveshare.net/wiki/ESP32-P4-WIFI6-DEV-KIT)
* [LVGL](https://github.com/lvgl/lvgl)
* [LLaMA-Factory](https://github.com/hiyouga/LLaMA-Factory) / [llama.cpp](https://github.com/ggml-org/llama.cpp) / [Ollama](https://ollama.com/)
* [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx)
* Optional companion firmware reference: NoModem (AGPL-3.0, flashed separately onto ESP32-S3; source code not bundled in this repository)

## License

Licensed under the [MIT License](LICENSE).
