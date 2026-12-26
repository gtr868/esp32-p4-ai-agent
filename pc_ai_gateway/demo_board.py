#!/usr/bin/env python3
"""
Virtual ESP32-P4 Hardware Simulator for Zero-Hardware Demo Mode (`--demo`).
Emulates the HTTP API of `main/web_portal.c` on Waveshare ESP32-P4-WIFI6-DEV-KIT
so developers without physical hardware can explore the Web Console, Screen Mirror,
and MCP Server out of the box.
"""

import datetime
import io
import json
import os
import threading
import time
import urllib.parse

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(BASE_DIR, ".."))


class VirtualESP32P4Board:
    def __init__(self):
        self._lock = threading.Lock()
        self._start_ts = time.time()
        self._state = {
            "psram_mb": 16.5,
            "iram_kb": 298,
            "wifi_note": "Wi-Fi 6 已连接 (Virtual Demo Board)",
            "wifi_ip": "127.0.0.1 (demo)",
            "wifi_ssid": "P4-Demo-WiFi6",
            "eth_note": "RMII 未插网线",
            "eth_ip": "",
            "brightness": 72,
            "mode": 0,
            "audio_note": "ES8311 就绪 (虚拟硬件模式)",
            "mic_level": 12,
            "voice_active": False,
            "rec_sec": 0.0,
            "volume": 72,
            "audio_mode": 0,
            "mic_gain": 30,
            "cam_note": "OV5647 硬件 ISP 虚拟预览 (800x640)",
            "cam_photos": 1,
            "cam_kb": 42.6,
            "cam_enc_ms": 13,
            "cam_fps": 34.6,
            "cam_awb": True,
            "cam_ccm": True,
            "cam_flip": False,
            "ai_note": "虚拟 ESP32-P4 已就绪 (--demo)",
            "ai_prompt": "你好，小P！",
            "ai_reply": "欢迎体验 ESP32-P4 AI Agent 免硬件虚拟开发板模式！你可以直接测试对话、屏幕推送、摄像头抓拍与 MCP 工具调用。",
            "ai_vrec": False,
            "ai_hf": False,
            "ai_busy": False,
            "ai_seq": 1,
            "ai_ms": 420,
            "last_screen_msg": "Precision Vector · Virtual ESP32-P4 Online",
            "last_stage": "",
        }
        self._ai_cfg = {
            "chat_url": "http://127.0.0.1:8765/v1/chat/completions",
            "model": "xiaop-7b",
            "has_key": False,
            "configured": True,
            "stt_url": "http://127.0.0.1:8765/v1/audio/transcriptions",
            "stt_model": "pc-gateway-stt",
            "tts_url": "http://127.0.0.1:8765/v1/audio/speech",
            "tts_model": "win-zh-tts",
            "tts_voice": "Huihui",
            "native_audio": False,
            "auto_speak": True,
        }
        self._cached_screen_jpg = None
        self._cached_cam_jpg = None

    def _load_sample_jpeg(self, kind="screen"):
        if kind == "screen" and self._cached_screen_jpg:
            return self._cached_screen_jpg
        if kind == "cam" and self._cached_cam_jpg:
            return self._cached_cam_jpg

        candidates = (
            [
                os.path.join(REPO_ROOT, "docs", "images", "ui_home.png"),
                os.path.join(BASE_DIR, "assets", "mascot_stitch.jpg"),
            ]
            if kind == "screen"
            else [
                os.path.join(BASE_DIR, "assets", "mascot_stitch.jpg"),
                os.path.join(REPO_ROOT, "docs", "images", "ui_home.png"),
            ]
        )
        for p in candidates:
            if os.path.isfile(p):
                if p.lower().endswith(".jpg") or p.lower().endswith(".jpeg"):
                    with open(p, "rb") as f:
                        raw = f.read()
                else:
                    try:
                        from PIL import Image

                        im = Image.open(p).convert("RGB")
                        buf = io.BytesIO()
                        im.save(buf, format="JPEG", quality=88)
                        raw = buf.getvalue()
                    except Exception:
                        continue
                if kind == "screen":
                    self._cached_screen_jpg = raw
                else:
                    self._cached_cam_jpg = raw
                return raw

        # Minimal valid 1x1 JPEG fallback if no assets exist
        return (
            b"\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00"
            b"\xff\xdb\x00C\x00\x08\x06\x06\x07\x06\x05\x08\x07\x07\x07\t\t\x08\n\x0c"
            b"\x14\r\x0c\x0b\x0b\x0c\x19\x12\x13\x0f\x14\x1d\x1a\x1f\x1e\x1d\x1a\x1c"
            b"\x1c $.' \",#\x1c\x1c(7),01444\x1f'9=82<.342\xff\xc0\x00\x0b\x08\x00\x01"
            b"\x00\x01\x01\x01\x11\x00\xff\xc4\x00\x14\x00\x01\x00\x00\x00\x00\x00\x00"
            b"\x00\x00\x00\x00\x00\x00\x00\x00\x00\t\xff\xc4\x00\x14\x10\x01\x00\x00"
            b"\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\xda\x00\x08"
            b"\x01\x01\x00\x00?\x00T\xdf\xff\xd9"
        )

    def _uptime_str(self):
        sec = int(time.time() - self._start_ts)
        h, rem = divmod(sec, 3600)
        m, s = divmod(rem, 60)
        return f"{h:02d}:{m:02d}:{s:02d}"

    def _json_resp(self, obj, status=200):
        raw = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        return status, {"content-type": "application/json; charset=utf-8"}, raw

    def handle_request(self, path, method="GET", json_body=None, raw_body=None):
        parsed = urllib.parse.urlparse(path)
        route = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)

        with self._lock:
            if route == "/api/status" and method == "GET":
                snap = dict(self._state)
                snap["time"] = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
                snap["uptime"] = self._uptime_str()
                snap["demo_mode"] = True
                return self._json_resp(snap)

            if route in ("/api/live.jpg", "/api/snapshot.jpg") and method == "GET":
                if route == "/api/live.jpg":
                    self._state["cam_photos"] += 1
                jpg = self._load_sample_jpeg("cam")
                self._state["cam_kb"] = round(len(jpg) / 1024.0, 1)
                return 200, {"content-type": "image/jpeg"}, jpg

            if route == "/api/screen.jpg" and method == "GET":
                jpg = self._load_sample_jpeg("screen")
                return 200, {"content-type": "image/jpeg"}, jpg

            if route == "/api/control" and method == "POST":
                if "mode" in qs:
                    try:
                        m = int(qs["mode"][0])
                        if 0 <= m <= 3:
                            self._state["mode"] = m
                    except ValueError:
                        pass
                if "brightness" in qs:
                    try:
                        b = max(15, min(100, int(qs["brightness"][0])))
                        self._state["brightness"] = b
                    except ValueError:
                        pass
                if "msg" in qs and qs["msg"][0]:
                    msg = qs["msg"][0]
                    self._state["last_screen_msg"] = msg
                    self._state["ai_reply"] = msg
                    self._state["ai_seq"] += 1
                return self._json_resp({"ok": True, "demo_mode": True})

            if route == "/api/audio" and method == "POST":
                if "vol" in qs:
                    try:
                        self._state["volume"] = max(0, min(100, int(qs["vol"][0])))
                    except ValueError:
                        pass
                if "gain" in qs:
                    try:
                        g = int(qs["gain"][0])
                        if g in (24, 30, 36):
                            self._state["mic_gain"] = g
                    except ValueError:
                        pass
                if "action" in qs:
                    act = qs["action"][0]
                    self._state["audio_note"] = f"ES8311 已执行动作: {act} (虚拟模式)"
                return self._json_resp({"ok": True, "demo_mode": True})

            if route == "/api/audio/play_wav" and method == "POST":
                nbytes = len(raw_body) if raw_body else 0
                self._state["audio_note"] = f"虚拟喇叭已播放 TTS ({nbytes} bytes)"
                return self._json_resp({"ok": True, "bytes": nbytes, "demo_mode": True})

            if route == "/api/camera" and method == "POST":
                if qs.get("action", [""])[0] == "snap":
                    self._state["cam_photos"] += 1
                if "awb" in qs:
                    self._state["cam_awb"] = qs["awb"][0] != "0"
                if "ccm" in qs:
                    self._state["cam_ccm"] = qs["ccm"][0] != "0"
                if "flip" in qs:
                    self._state["cam_flip"] = qs["flip"][0] != "0"
                return self._json_resp({"ok": True, "demo_mode": True})

            if route == "/api/ai/stage" and method == "POST":
                if isinstance(json_body, dict):
                    stage = str(json_body.get("stage", ""))
                    self._state["last_stage"] = stage
                    if stage:
                        self._state["ai_note"] = stage
                    if isinstance(json_body.get("state"), int):
                        self._state["mode"] = max(0, min(3, json_body["state"]))
                return self._json_resp({"ok": True, "demo_mode": True})

            if route == "/api/ai/handsfree" and method == "POST":
                if "enable" in qs:
                    self._state["ai_hf"] = qs["enable"][0] != "0"
                else:
                    self._state["ai_hf"] = not self._state["ai_hf"]
                return self._json_resp({"ok": True, "handsfree": self._state["ai_hf"], "demo_mode": True})

            if route == "/api/ai/config":
                if method == "POST" and isinstance(json_body, dict):
                    for k in ("chat_url", "model", "stt_url", "stt_model", "tts_url", "tts_model", "tts_voice"):
                        if k in json_body and isinstance(json_body[k], str):
                            self._ai_cfg[k] = json_body[k]
                    return self._json_resp({"ok": True, "demo_mode": True})
                return self._json_resp(dict(self._ai_cfg))

            return self._json_resp({"ok": True, "route": route, "demo_mode": True})


_DEMO_BOARD = None


def get_demo_board():
    global _DEMO_BOARD
    if _DEMO_BOARD is None:
        _DEMO_BOARD = VirtualESP32P4Board()
    return _DEMO_BOARD
