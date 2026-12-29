<div align="center">

# ESP32-P4 AI Agent (P4-Jarvis)

**Full-Stack Multimodal Desktop AI Companion on ESP32-P4 (10.1" LVGL Touchscreen) + Standard MCP Hardware Server + Autonomous PC/Tablet Agent + Local 7B LoRA (SFT + DPO)**

**English** | [简体中文](README_CN.md)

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

## Why ESP32-P4 AI Agent?

Most embedded AI demos stop at cloud voice chat. **ESP32-P4 AI Agent (P4-Jarvis OS)** delivers a complete, reproducible hardware-to-LLM stack with six standout differentiators:

1. **Try It in 30 Seconds — Zero Hardware Required (`--demo`)**: Launch `python pc_ai_gateway/server.py --open-ui --demo` to run the built-in **Virtual ESP32-P4 Simulator** (`demo_board.py`) and explore the Web Console, Screen Mirror, and MCP tools immediately.
2. **Dual-Layer MCP Architecture (On-Device C + Host Python)**: Features both a native **on-device Xiaozhi-compatible JSON-RPC 2.0 MCP Server** (`main/mcp_server.c`, `/api/mcp`) and a **host stdio MCP Server** (`pc_ai_gateway/mcp_server.py`) so Claude Desktop, Cursor, or Antigravity can control the camera, screen, and speaker directly.
3. **Tablet-Grade iOS Liquid Glass OS (`ui_tablet_os.c`, `ui_proactive_views.c`, `ui_theme.c`)**: Swipe-up/down 2-page Liquid Glass Control Center, Day/Night themes, StandBy ambient clock, **ESP32-P4 2D PPA acceleration**, **ThorVG + Lottie** vector voice halo, **LVGL 9.6 TinyTTF** vector Chinese fonts, and **Wi-Fi DPP QR** zero-password onboarding.
4. **Proactive AI OS (`proactive_os.c` + `pc_ai_gateway/proactive_os.py`)**: Real-time **AIDA64 PC hardware telemetry sub-screen** (CPU / RAM / NVIDIA GPU / VRAM / Net pushed at 1–2 Hz), **Visual Presence Guard** (face-recognized welcome briefing + `Win+L` auto-lock when leaving desk), 4-device Stream Deck macros, Pomodoro timer, and SQLite long-term memory.
5. **On-Device Edge AI Vision & Offline Voice (`face_who.cpp` + `offline_sr.c`)**: Official **ESP-WHO / ESP-DL PIE SIMD** face detection (5-point landmarks) & MobileFaceNet face recognition (`/spiffs/face.db`), plus **ESP-SR WakeNet9 + MultiNet7** 0 ms local wake words and offline Chinese commands.
6. **End-to-End Local 7B LoRA (SFT + DPO) Pipeline**: Complete knowledge-distillation scripts, SFT/DPO datasets, LLaMA-Factory configs, training loss curves, and Ollama `Modelfile` running `xiaop-7b` offline at **~50 tokens/s** on an 8GB laptop GPU (**\$0 API cost**).

---

## Live UI & Hardware Showcase (v2.0 Direct Framebuffer Captures)

| 10.1" Tablet OS Desktop (8-App Launcher + Slide-to-Voice) | iOS 18 Liquid Glass Control Center (Swipe Up/Down) |
| :---: | :---: |
| ![10.1-inch Tablet OS Home](docs/images/ui_home.png) | ![iOS 18 Liquid Glass Control Center](docs/images/ui_control_center.png) |
| **AIDA64 PC Performance Sub-Screen (Live RTX Telemetry)** | **FreeRTOS Dual-Core Profiler, Stack HWM & Crash Blackbox** |
| ![AIDA64 Sub-Screen](docs/images/ui_aida64.png) | ![FreeRTOS Dual-Core Profiler](docs/images/ui_sys_profiler.png) |
| **Proactive OS Web Console (4-Device Macros + Memory)** | **ESP32-S3 USB Host 4G LTE Passive RF Radar Lab** |
| ![Proactive OS Web Console](docs/images/ui_proactive_web.png) | ![4G LTE RF Radar](docs/images/ui_rf_radar.png) |

---

## Layered System Architecture

<div align="center">
  <img src="docs/images/architecture.svg" alt="ESP32-P4 AI Agent Layered Architecture" width="100%">
</div>

---

## Try in 30 Seconds (Zero Hardware Mode)

You don't need an ESP32-P4 board to test the PC AI Agent Gateway or MCP Server:

```bash
git clone https://github.com/gtr868/esp32-p4-ai-agent.git
cd esp32-p4-ai-agent/pc_ai_gateway

pip install -r requirements.txt
copy config.example.json config.json

# Launch Web Console + Virtual ESP32-P4 Simulator
python server.py --open-ui --demo
```

Open `http://127.0.0.1:8765` to explore the live dashboard backed by `demo_board.py`.

---

## Connect Any AI Client via MCP (`mcp_server.py`)

Expose your physical (or virtual `--demo`) ESP32-P4 as a standard **Model Context Protocol (MCP)** server with zero extra MCP SDK dependencies.

Add this block to your **Claude Desktop / Cursor / Antigravity** MCP configuration:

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

> Replace `--board-ip 192.168.1.100` with `--demo` to test all 6 MCP tools against the virtual ESP32-P4 simulator.

| MCP Tool | Hardware Capability | Output |
| :--- | :--- | :--- |
| `p4_get_status` | Read PSRAM, Wi-Fi 6/Ethernet IP, brightness, audio, camera FPS & AI state | JSON telemetry |
| `p4_capture_photo` | Trigger OV5647 MIPI-CSI hardware-ISP camera capture | Native MCP `image/jpeg` block |
| `p4_capture_screen` | Capture live 10.1" LVGL touchscreen mirror | Native MCP `image/jpeg` block |
| `p4_show_message` | Display text, switch expression mode (`0–3`), or adjust backlight (`15–100`) | Screen update confirmation |
| `p4_play_audio` | Play chime/melody, stop audio, adjust volume (`0–100`) or mic gain (`24/30/36 dB`) | Audio status confirmation |
| `p4_speak_tts` | Synthesize speech and stream 16kHz WAV directly to the 8Ω 2W board speaker | Playback confirmation |

---

## Measured Performance Benchmarks (Hardware-Verified)

| Metric | Measured Result | Engineering Details |
| :--- | :--- | :--- |
| **End-to-End Streaming Voice TTFA** | **537 – 659 ms** | Single-request Chunked Binary TLV streaming pipeline (down from ~3.5 s serial HTTP): ASR `123–134 ms` + LLM TTFT `175–198 ms` + First-Sentence TTS `15–29 ms` |
| **Offline Wake-Word Screening** | **~100 ms** | Local `sherpa-onnx` / on-device ESP-SR WakeNet9 + 0 ms pre-cached wake greeting |
| **Local `xiaop-7b` Throughput** | **~50 tokens/s** | RTX 4060 Laptop (8GB) via Ollama (`Q4_K_M`, 4.7 GB), \$0 API cost |
| **Camera Hardware ISP Preview** | **~34.6 fps** (800×640) | OV5647 2-Lane MIPI-CSI → PSRAM triple-buffer → HW ISP; JPEG encode ~13 ms |
| **On-Device Dual-Core Telemetry** | **32 FreeRTOS Tasks** | Live Core 0 / Core 1 CPU load, per-task Stack HWM, internal SRAM fragmentation & Crash Blackbox (`sys_profiler.c`) |

---

## LoRA SFT + DPO Fine-Tuning Results

Two-stage **SFT + DPO** LoRA fine-tuning on **Qwen2.5-7B-Instruct** using [`lora_finetune_kit/`](lora_finetune_kit/), quantized to `Q4_K_M` for zero-cost offline execution via Ollama:

| SFT Training Loss | DPO Preference Alignment Loss |
| :---: | :---: |
| ![SFT Training Loss](lora_finetune_kit/sft_training_loss.png) | ![DPO Training Loss](lora_finetune_kit/dpo_training_loss.png) |

| Dimension | Base Model (Qwen2.5-7B-Instruct) | Fine-Tuned `xiaop-7b` (SFT + DPO) |
| :--- | :--- | :--- |
| **Device Persona** | Generic cloud assistant unaware of hardware | Aware of running on ESP32-P4 10.1" hardware & local GPU |
| **Spoken TTS Output** | Verbose Markdown bullet lists awkward for TTS | Concise **1–3 natural spoken sentences**, zero Markdown symbols |
| **Agent Interaction** | Occasional preamble or off-persona replies | Crisp responses tuned for desktop control, music, and embedded Q&A |

---

## Hardware Compatibility & Flashing

| Component | Specification / Pinout | Status |
| :--- | :--- | :---: |
| **Waveshare ESP32-P4-WIFI6-DEV-KIT** | 400MHz Dual RISC-V + ESP32-C6 Wi-Fi 6 + 32MB PSRAM + 16MB Flash | Supported (Primary) |
| **10.1" MIPI-DSI Display** | 2-Lane MIPI-DSI Capacitive Touchscreen | Supported |
| **OV5647 MIPI-CSI Camera** | 2-Lane MIPI-CSI, SCCB I2C `0x36` | Supported |
| **Audio Subsystem** | Onboard ES8311 Codec + Amp Enable `GPIO53` + 8Ω 2W Speaker | Supported |
| **RMII Ethernet PHY** | Onboard IP101GRI (`MDC=31`, `MDIO=52`, `RST=51`, `CLK=50`) | Supported |
| **TF / SD Card** | SDMMC 4-bit Slot 0 @ 20MHz (`LDO4`), coexists with Wi-Fi SDIO Slot 1 | Supported |
| **Companion ESP32-S3 RF Node** | Optional ESP32-S3 on USB Host running upstream NoModem `cell_scan` | Optional |

> Full pinout, 16MB Flash partition table, and troubleshooting FAQ: **[docs/HARDWARE_GUIDE.md](docs/HARDWARE_GUIDE.md)**

### Option A: One-Click Flashing (Prebuilt Binary, No ESP-IDF Needed)

Download `esp32-p4-ai-agent-v1.0.0-merged.bin` from [GitHub Releases](https://github.com/gtr868/esp32-p4-ai-agent/releases) or use the [ESP Web Tools Web Flasher](docs/flash/index.html) (enable GitHub Pages on `docs/` for one-click Chrome/Edge flashing):

```bash
pip install esptool
esptool.py --chip esp32p4 -p COM8 -b 460800 write_flash 0x0 esp32-p4-ai-agent-v1.0.0-merged.bin
```

### Option B: Build from Source (ESP-IDF v5.5.5+ / v6.1)

```bash
idf.py set-target esp32p4
idf.py build
idf.py -p COM8 flash monitor
```

### Launch PC Gateway, Native Windows Desktop App & Environment Doctor

```bash
cd pc_ai_gateway
pip install -r requirements.txt
copy config.example.json config.json
python check_env.py          # Verify dependencies, config, Ollama & board LAN reachability
```

* **Native Windows Desktop Client (Recommended on Windows)**:
  * Double-click **`pc_ai_gateway/小P智行中控.exe`** (or run `python desktop_app.py`, supports `--demo` without hardware) — native Edge WebView2 window with zero browser chrome, auto-starts Ollama + Gateway silently, minimizes to the Windows System Tray with quick-action menu, and supports single-instance wake.
  * Run `powershell -ExecutionPolicy Bypass -File create_desktop_shortcut.ps1` to generate a Desktop shortcut automatically.
  * Source code is 100% open (`desktop_app.py` + `desktop_launcher.cs`); run `build_desktop_exe.bat` anytime to recompile `小P智行中控.exe` using Windows' built-in `.NET csc.exe`.
* **Browser / Cross-Platform Mode**:
  ```bash
  python server.py --open-ui   # Start gateway (:8765) & open Web Console in browser
  ```

---

## Repository Structure

```text
esp32-p4-ai-agent/
├── .github/                    # GitHub Actions CI (syntax, unit tests, secret guard) & templates
├── CMakeLists.txt              # ESP-IDF top-level build config
├── partitions.csv              # 16MB Flash partition table (6MB factory app + 4MB SPIFFS)
├── sdkconfig.defaults          # ESP-IDF defaults
├── docs/
│   ├── HARDWARE_GUIDE.md       # Pinout, Flash layout, flashing & troubleshooting FAQ
│   ├── flash/                  # ESP Web Tools one-click browser flasher (index.html + manifest.json)
│   └── images/                 # Layered SVG architecture & live UI/hardware showcase
├── main/                       # ESP32-P4 firmware sources (C/C++ / ESP-IDF / LVGL 9.6)
│   ├── ui_tablet_os.c / ui_proactive_views.c / ui_theme.c / lottie_assets.h
│   ├── proactive_os.c          # Presence guard, AIDA64 telemetry sub-screen, scenes & Pomodoro
│   ├── face_who.cpp            # On-device ESP-WHO / ESP-DL PIE SIMD face detection & recognition
│   ├── offline_sr.c            # On-device ESP-SR WakeNet9 + MultiNet7 offline voice commands
│   ├── sys_profiler.c          # FreeRTOS dual-core CPU load, Stack HWM, E2E latency & crash blackbox
│   ├── mcp_server.c            # Native on-device Xiaozhi-compatible JSON-RPC 2.0 MCP server (20 tools)
│   └── ai_brain.c / camera_engine.c / audio_engine.c / net_manager.c / web_portal.c / rf_radar.c
├── components/                 # Instructions for official Espressif AI components (esp-dl / esp-sr / face)
├── spiffs_data/                # Drop open-source CJK TTF here as zh.ttf for LVGL TinyTTF
├── pc_ai_gateway/              # Python AI Agent gateway, Native Windows Desktop App, MCP & simulator
│   ├── 小P智行中控.exe         # Native Windows launcher (compiled from desktop_launcher.cs, 137 KB)
│   ├── desktop_app.py          # Edge WebView2 + System Tray native desktop client (supports --demo)
│   ├── desktop_launcher.cs     # Open-source C# launcher + build_desktop_exe.bat & shortcut script
│   ├── server.py               # Core HTTP/WebSocket gateway (:8765) with --demo support
│   ├── proactive_os.py         # Win32 CPU/GPU/Net telemetry pusher, SQLite memory, watchers & macros
│   ├── mcp_server.py           # Standard MCP (Model Context Protocol) hardware server (stdio)
│   ├── demo_board.py           # Zero-hardware virtual ESP32-P4 board simulator
│   ├── check_env.py            # One-command environment doctor
│   ├── tools_agent.py          # Windows autonomous visual GUI agent
│   ├── android_agent.py        # Android (ADB) / HarmonyOS (HDC) wireless agent
│   ├── local_stt.py / speech_worker.py / music_engine.py / p4_mirror.py
│   └── tests/                  # Automated unittest suite (runs in CI)
└── lora_finetune_kit/          # Qwen2.5-7B LoRA SFT + DPO datasets, configs, loss plots & Modelfile
```

---

## Roadmap (v1.x → v2.x)

- [x] **v1.0**: Full ESP32-P4 10.1" LVGL hub, OV5647 HW ISP, ES8311 audio, PC Agent Gateway, Qwen2.5-7B LoRA (SFT + DPO), prebuilt merged binary
- [x] **v1.1**: Standard MCP Hardware Server (`mcp_server.py`), Zero-Hardware `--demo` Simulator (`demo_board.py`), ESP Web Tools Flasher, CI unit tests
- [x] **v2.0**: Tablet-grade iOS 18 Liquid Glass OS (`ui_tablet_os.c`, swipe-up close + slide-to-voice capsule), 2D PPA + ThorVG Lottie + TinyTTF, **Single-Request Streaming Voice Pipeline (537–659 ms TTFA)**, **FreeRTOS Dual-Core Profiler & Crash Blackbox (`sys_profiler.c`)**, Proactive AI OS + AIDA64 sub-screen (`proactive_os.c/.py`), on-device ESP-WHO face recognition (`face_who.cpp`), ESP-SR WakeNet9 + MultiNet7 (`offline_sr.c`), native on-device MCP (20 tools), and verified ESP32-S3 4G RF Radar
- [ ] **v2.1**: Multi-resolution board profiles (4.3" / 7" / 10.1") + Web Console OTA firmware updates

---

## Contributing, Security & Acknowledgements

* Contributions & board reports are welcome — see [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md), and [CHANGELOG.md](CHANGELOG.md).
* Built with [Espressif ESP-IDF](https://github.com/espressif/esp-idf), [LVGL](https://github.com/lvgl/lvgl), [LLaMA-Factory](https://github.com/hiyouga/LLaMA-Factory), [llama.cpp](https://github.com/ggml-org/llama.cpp), [Ollama](https://ollama.com/), [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx), and [ESP Web Tools](https://esphome.github.io/esp-web-tools/).
* Optional ESP32-S3 companion firmware reference: NoModem (AGPL-3.0, flashed independently onto an ESP32-S3 node; source code not bundled in this repository). Always comply with local radio regulations and use receive-only `cell_scan` mode.

## License

Licensed under the [MIT License](LICENSE).
