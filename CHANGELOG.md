# Changelog

All notable changes to **ESP32-P4 AI Agent (P4-Jarvis)** are documented in this file.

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
