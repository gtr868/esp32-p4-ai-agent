# Changelog

All notable changes to **ESP32-P4 AI Agent (P4-Jarvis)** are documented in this file.

## [v2.0.1] - 2026-12-30

### Fixed & Improved
* **ESP32-C6 Wi-Fi Hotspot Stability & Resilient Auto-Reconnect (`main/net_manager.c`, `main/ai_brain.c`)**:
  * Disabled Wi-Fi Modem Sleep power-save to eliminate `reason=205` ARP/TCP drops on mobile hotspots (e.g., iPhone `172.20.10.x`), and upgraded Wi-Fi reconnect from 5-retry bailout to persistent auto-recovery.
* **Automatic LAN Board Relocation & Gateway Auto-Healing (`pc_ai_gateway/server.py`, `index.html`)**:
  * Automatically discovers the ESP32-P4 on the local subnet when its DHCP IP changes, updates `config.json`, and heals board gateway bindings seamlessly.
* **Portable Standalone Desktop Launcher `v2.0.0.0` (`pc_ai_gateway/desktop_launcher.cs`, `小P智行中控.exe`)**:
  * Added Windows Assembly metadata (`2.0.0.0`), CLI argument passthrough (`--demo`), and smart portable `ResolveGatewayDir()` lookup (supports running directly from Desktop, `XIAOP_GATEWAY_DIR`, or inside `pc_ai_gateway/` with zero hardcoded user paths).

## [v2.0.0] - 2026-12-29

### Added & Verified on Hardware
* **Single-Request Streaming Voice Pipeline (`main/ai_brain.c`, `main/audio_engine.c`, `pc_ai_gateway/server.py`)**:
  * End-to-end Chunked Binary TLV streaming synthesis & playback, slashing end-to-end TTFA from ~3.5 s down to **537 – 659 ms** on RTX 4060 (ASR `123–134 ms` + LLM TTFT `175–198 ms` + first-sentence TTS `15–29 ms`).
* **FreeRTOS Dual-Core Profiler & Crash Blackbox (`main/sys_profiler.c/.h`, `main/ui_tablet_os.c`, `pc_ai_gateway/index.html`)**:
  * Real-time Core 0 / Core 1 CPU load, per-task Stack HWM, internal SRAM fragmentation, E2E voice latency breakdown, and persistent boot/reset/WDT crash blackbox synced to both the 10.1" display and Web Console.
* **Flagship UI/UX Polish & Verified ESP32-S3 4G RF Radar (`main/main.c`, `main/ui_tablet_os.c`, `main/rf_radar.c`)**:
  * Physical slide-to-unlock hands-free voice capsule (68% snap threshold), 5× faster touch/modal response, swipe-up close gesture for iOS 18 Liquid Glass Control Center, polished sleep theme colors, and auto `DTR=1|RTS=1` USB handshake + wrong-port guard for ESP32-S3 NoModem (`selftest: 30 cells, 0 wrong`).
* **Direct Framebuffer v2.0 UI Showcase (`docs/images/`)**:
  * Replaced camera-glare photos with crystal-clear direct framebuffer captures (`ui_home.png`, `ui_control_center.png`, `ui_aida64.png`, `ui_sys_profiler.png`, `ui_proactive_web.png`, `ui_rf_radar.png`).
* **Native Windows Desktop Client (`pc_ai_gateway/小P智行中控.exe`, `desktop_app.py`, `desktop_launcher.cs`)**:
  * Open-sourced Edge WebView2 (`pywebview`) + System Tray (`pystray`) native Windows client with single-instance wake, silent Ollama & gateway startup, portable desktop shortcut generator (`create_desktop_shortcut.ps1`), and one-click C# rebuild script (`build_desktop_exe.bat`).
* **Tablet-Grade iOS Liquid Glass OS (`main/ui_tablet_os.c`, `main/ui_proactive_views.c`, `main/ui_theme.c`, `main/lottie_assets.h`)**:
  * 2-page iOS Liquid Glass Control Center (swipe up/down), Day Pearl-White ↔ Night Dark-Glass themes, StandBy ambient clock, ESP32-P4 2D PPA acceleration, ThorVG + Lottie voice halo, and LVGL 9.6 TinyTTF vector Chinese font support.
* **Proactive AI OS (`main/proactive_os.c/.h`, `pc_ai_gateway/proactive_os.py`)**:
  * Real-time AIDA64 Windows hardware telemetry sub-screen (CPU / RAM / NVIDIA GPU / VRAM / Net at 1–2 Hz), Visual Presence Guard (welcome briefing + `Win+L` auto-lock + stranger alerts), 4-device Stream Deck macros, Pomodoro timer, SQLite long-term memory, and background watchers.
* **On-Device Edge AI Vision & Offline Voice (`main/face_who.cpp/.h`, `main/offline_sr.c/.h`)**:
  * ESP-WHO / ESP-DL PIE SIMD face detection (5-point landmarks) & MobileFaceNet recognition (`/spiffs/face.db`), plus ESP-SR WakeNet9 + MultiNet7 offline Chinese commands in the new 5.875 MB `model` partition (`0xA10000`).
* **Native On-Device MCP Server & Wi-Fi DPP Onboarding (`main/mcp_server.c/.h`, `main/net_manager.c`)**:
  * Xiaozhi-compatible JSON-RPC 2.0 MCP server directly in ESP32-P4 firmware (`GET /api/mcp/tools`, `POST /api/mcp`), Wi-Fi Easy Connect DPP QR onboarding, and high-throughput ESP-Hosted Wi-Fi 6 + lwIP PSRAM tuning.

## [v1.1.0] - 2026-12-26

### Added
* **Standard MCP Hardware Server (`pc_ai_gateway/mcp_server.py`)**: Pure-Python stdio JSON-RPC 2.0 Model Context Protocol server exposing 6 live ESP32-P4 tools (`p4_get_status`, `p4_capture_photo`, `p4_capture_screen`, `p4_show_message`, `p4_play_audio`, `p4_speak_tts`) for Claude Desktop, Cursor, and Antigravity.
* **Zero-Hardware Virtual Board Simulator (`pc_ai_gateway/demo_board.py` + `server.py --demo`)**: Run the complete Web Console, Screen Mirror, and MCP server in 30 seconds without physical hardware.
* **One-Click Browser Web Flasher (`docs/flash/index.html` + `manifest.json`)**: ESP Web Tools page for zero-compile Chrome/Edge flashing of `v1.0.0` merged firmware.
* **International-First Docs & Layered Vector Architecture**: Switched `README.md` to English-first (`README_CN.md` for Chinese), replaced Mermaid with a custom layered SVG architecture diagram (`docs/images/architecture.svg`), and expanded CI unit tests (`test_mcp_and_demo.py`).

## [v1.0.0] - 2026-12-25

### Added
* **ESP32-P4 Firmware (`main/`)**:
  * 10.1" MIPI-DSI light smart-hub LVGL UI with embedded Chinese fonts (`font_zh_20.c`, `font_zh_28.c`) and custom mascot assets.
  * OV5647 MIPI-CSI camera engine with PSRAM triple-buffering, hardware ISP (AWB/CCM), and hardware JPEG DMA encoder.
  * ES8311 full-duplex 16kHz audio engine + 8Ω 2W speaker TTS playback with barge-in and echo buffer.
  * Dual networking (ESP32-C6 Wi-Fi 6 via ESP-Hosted + IP101GRI RMII Ethernet), SNTP sync, NVS persistence, and onboard HTTP portal.
  * LAN real-time screen mirroring (`screen_mirror.c`), USB Host HID/MSC, SDMMC Slot 0 storage, BLE relay, and ESP32-S3 passive 4G LTE RF radar dashboard (`rf_radar.c`).
* **PC AI Agent Gateway (`pc_ai_gateway/`)**:
  * Multi-engine AI backend supporting local Ollama (`xiaop-7b`), cloud OpenAI-compatible APIs (DeepSeek, etc.), and optional Meta Muse bridge.
  * Offline fast Chinese wake-word screening (`sherpa-onnx`), warm-process low-latency TTS (`speech_worker.py`), autonomous Windows/Android/HarmonyOS GUI agent, and music station.
  * One-command environment doctor (`check_env.py`) and automated unit tests (`tests/test_gateway_core.py`).
* **LoRA SFT + DPO Fine-Tuning Kit (`lora_finetune_kit/`)**:
  * Complete knowledge-distillation dataset expansion script, SFT/DPO datasets, LLaMA-Factory configs, loss plots, Ollama `Modelfile`, and AutoDL deployment guide.
* **Documentation & Engineering**:
  * Bilingual documentation (`README.md`, `README_EN.md`), hardware & troubleshooting guide (`docs/HARDWARE_GUIDE.md`), GitHub Actions CI (`ci.yml`), Issue/PR templates, and `SECURITY.md`.
