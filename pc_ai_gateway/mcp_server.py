#!/usr/bin/env python3
"""
Model Context Protocol (MCP) Hardware Server for ESP32-P4 AI Agent (P4-Jarvis).

Exposes real ESP32-P4 hardware capabilities (OV5647 camera capture, 10.1" LVGL screen mirror &
message display, ES8311 8Ω speaker audio/TTS, and live device telemetry) as standard MCP tools
over stdio JSON-RPC 2.0 — compatible with Claude Desktop, Cursor, Windsurf, and Antigravity.

Zero third-party MCP SDK dependencies required (pure Python stdlib + optional Pillow/speech_worker).

Usage:
    # Connect to real ESP32-P4 board over LAN
    python pc_ai_gateway/mcp_server.py --board-ip 192.168.1.100

    # Zero-hardware virtual demo mode
    python pc_ai_gateway/mcp_server.py --demo
"""

import argparse
import base64
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
if BASE_DIR not in sys.path:
    sys.path.insert(0, BASE_DIR)

import demo_board

SERVER_INFO = {
    "name": "esp32-p4-ai-agent-mcp",
    "version": "1.0.0",
}
PROTOCOL_VERSION = "2024-11-05"

TOOLS = [
    {
        "name": "p4_get_status",
        "description": (
            "Read real-time telemetry from the ESP32-P4-WIFI6-DEV-KIT board: free PSRAM, "
            "Wi-Fi 6 / Ethernet IP, 10.1-inch screen brightness & expression mode, OV5647 camera FPS, "
            "ES8311 speaker volume, and latest AI reply."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {},
            "additionalProperties": False,
        },
    },
    {
        "name": "p4_capture_photo",
        "description": (
            "Trigger the ESP32-P4 OV5647 MIPI-CSI hardware-ISP camera and return the live JPEG "
            "image directly so the AI model can visually inspect the physical environment."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "shutter_sound": {
                    "type": "boolean",
                    "description": "Play camera shutter sound effect on the board speaker (default: false).",
                    "default": False,
                },
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "p4_capture_screen",
        "description": (
            "Capture a live JPEG screenshot of the ESP32-P4 10.1-inch MIPI-DSI LVGL touchscreen."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {},
            "additionalProperties": False,
        },
    },
    {
        "name": "p4_show_message",
        "description": (
            "Push a text message to the ESP32-P4 10.1-inch touchscreen, optionally switching "
            "its companion expression mode (0=Idle, 1=Listening, 2=Thinking, 3=Vision) or brightness (15-100)."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "message": {
                    "type": "string",
                    "description": "Short message (Chinese or English) to display on the 10.1-inch screen.",
                },
                "mode": {
                    "type": "integer",
                    "description": "Optional screen expression mode: 0=Idle, 1=Listening, 2=Thinking, 3=Vision.",
                    "minimum": 0,
                    "maximum": 3,
                },
                "brightness": {
                    "type": "integer",
                    "description": "Optional backlight brightness percentage (15-100).",
                    "minimum": 15,
                    "maximum": 100,
                },
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "p4_play_audio",
        "description": (
            "Control the ESP32-P4 onboard ES8311 audio codec and 8-ohm 2W speaker: "
            "play chime/melody, stop playback, set volume (0-100), or set microphone gain (24/30/36 dB)."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {
                    "type": "string",
                    "enum": ["chime", "melody", "stop"],
                    "description": "Optional audio effect action.",
                },
                "volume": {
                    "type": "integer",
                    "description": "Optional speaker volume percentage (0-100).",
                    "minimum": 0,
                    "maximum": 100,
                },
                "mic_gain_db": {
                    "type": "integer",
                    "enum": [24, 30, 36],
                    "description": "Optional microphone hardware gain in dB.",
                },
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "p4_speak_tts",
        "description": (
            "Synthesize natural speech from text on the host and stream the WAV audio directly to "
            "the ESP32-P4 onboard 8-ohm 2W speaker (while optionally updating the 10.1-inch display)."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "text": {
                    "type": "string",
                    "description": "Text to speak aloud on the ESP32-P4 speaker.",
                },
                "show_on_screen": {
                    "type": "boolean",
                    "description": "Also display the spoken text on the 10.1-inch LVGL screen (default: true).",
                    "default": True,
                },
            },
            "required": ["text"],
            "additionalProperties": False,
        },
    },
]


class P4HardwareMCPServer:
    def __init__(self, board_ip="192.168.1.100", demo_mode=False, timeout=8.0):
        self.board_ip = board_ip
        self.demo_mode = demo_mode
        self.timeout = timeout

    def _request(self, path, method="GET", json_body=None, raw_body=None, content_type=None):
        if self.demo_mode:
            return demo_board.get_demo_board().handle_request(
                path, method=method, json_body=json_body, raw_body=raw_body
            )
        url = f"http://{self.board_ip}{path}"
        headers = {}
        data = None
        if raw_body is not None:
            data = raw_body
            headers["Content-Type"] = content_type or "application/octet-stream"
        elif json_body is not None:
            data = json.dumps(json_body, ensure_ascii=False).encode("utf-8")
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(url, data=data, headers=headers, method=method)
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            hdrs = {k.lower(): v for k, v in resp.headers.items()}
            return resp.status, hdrs, resp.read()

    def call_tool(self, name, args):
        args = args or {}

        if name == "p4_get_status":
            st, _, raw = self._request("/api/status", method="GET")
            data = json.loads(raw.decode("utf-8", "replace"))
            return {
                "content": [
                    {
                        "type": "text",
                        "text": json.dumps(data, ensure_ascii=False, indent=2),
                    }
                ],
                "isError": not (200 <= st < 300),
            }

        if name == "p4_capture_photo":
            sfx = 1 if args.get("shutter_sound") else 0
            st, _, jpg = self._request(f"/api/live.jpg?sfx={sfx}", method="GET")
            if not (200 <= st < 300) or not jpg:
                return {"content": [{"type": "text", "text": f"Camera capture failed (HTTP {st})"}], "isError": True}
            b64 = base64.b64encode(jpg).decode("ascii")
            return {
                "content": [
                    {
                        "type": "text",
                        "text": f"Captured OV5647 photo from ESP32-P4 ({len(jpg)} bytes, demo={self.demo_mode}).",
                    },
                    {
                        "type": "image",
                        "data": b64,
                        "mimeType": "image/jpeg",
                    },
                ],
                "isError": False,
            }

        if name == "p4_capture_screen":
            st, _, jpg = self._request("/api/screen.jpg", method="GET")
            if not (200 <= st < 300) or not jpg:
                return {"content": [{"type": "text", "text": f"Screen mirror failed (HTTP {st})"}], "isError": True}
            b64 = base64.b64encode(jpg).decode("ascii")
            return {
                "content": [
                    {
                        "type": "text",
                        "text": f"Captured 10.1-inch LVGL screen mirror ({len(jpg)} bytes, demo={self.demo_mode}).",
                    },
                    {
                        "type": "image",
                        "data": b64,
                        "mimeType": "image/jpeg",
                    },
                ],
                "isError": False,
            }

        if name == "p4_show_message":
            params = {}
            if args.get("message"):
                params["msg"] = str(args["message"])[:180]
            if args.get("mode") is not None:
                params["mode"] = str(int(args["mode"]))
            if args.get("brightness") is not None:
                params["brightness"] = str(max(15, min(100, int(args["brightness"]))))
            if not params:
                return {"content": [{"type": "text", "text": "Provide at least one of: message, mode, brightness."}], "isError": True}
            qs = urllib.parse.urlencode(params)
            st, _, raw = self._request(f"/api/control?{qs}", method="POST")
            return {
                "content": [
                    {
                        "type": "text",
                        "text": f"Updated ESP32-P4 10.1-inch display ({params}) -> HTTP {st}: {raw.decode('utf-8', 'replace')}",
                    }
                ],
                "isError": not (200 <= st < 300),
            }

        if name == "p4_play_audio":
            params = {}
            if args.get("action"):
                params["action"] = str(args["action"])
            if args.get("volume") is not None:
                params["vol"] = str(max(0, min(100, int(args["volume"]))))
            if args.get("mic_gain_db") is not None:
                params["gain"] = str(int(args["mic_gain_db"]))
            if not params:
                return {"content": [{"type": "text", "text": "Provide at least one of: action, volume, mic_gain_db."}], "isError": True}
            qs = urllib.parse.urlencode(params)
            st, _, raw = self._request(f"/api/audio?{qs}", method="POST")
            return {
                "content": [
                    {
                        "type": "text",
                        "text": f"Updated ESP32-P4 ES8311 audio ({params}) -> HTTP {st}: {raw.decode('utf-8', 'replace')}",
                    }
                ],
                "isError": not (200 <= st < 300),
            }

        if name == "p4_speak_tts":
            text = str(args.get("text", "")).strip()
            if not text:
                return {"content": [{"type": "text", "text": "Parameter 'text' is required."}], "isError": True}
            show = args.get("show_on_screen", True)
            if show:
                qs = urllib.parse.urlencode({"msg": text[:180]})
                try:
                    self._request(f"/api/control?{qs}", method="POST")
                except Exception:
                    pass
            wav_bytes = b""
            if not self.demo_mode:
                try:
                    import speech_worker as sw

                    wav_bytes = sw.get_speech_worker().synthesize_wav(text) or b""
                except Exception:
                    wav_bytes = b""
            if not wav_bytes:
                # Minimal silent RIFF/WAVE header fallback for non-Windows/demo environments
                wav_bytes = b"RIFF\x24\x00\x00\x00WAVEfmt \x10\x00\x00\x00\x01\x00\x01\x00\x80>\x00\x00\x00}\x00\x00\x02\x00\x10\x00data\x00\x00\x00\x00"
            st, _, raw = self._request(
                "/api/audio/play_wav",
                method="POST",
                raw_body=wav_bytes,
                content_type="audio/wav",
            )
            return {
                "content": [
                    {
                        "type": "text",
                        "text": f"Spoke on ESP32-P4 speaker ({len(wav_bytes)} bytes WAV, demo={self.demo_mode}) -> HTTP {st}",
                    }
                ],
                "isError": not (200 <= st < 300),
            }

        return {"content": [{"type": "text", "text": f"Unknown tool: {name}"}], "isError": True}

    def handle_jsonrpc(self, msg):
        if not isinstance(msg, dict):
            return None
        req_id = msg.get("id")
        method = msg.get("method", "")
        params = msg.get("params") or {}

        # Notifications have no id and expect no response
        if req_id is None and method.startswith("notifications/"):
            return None

        if method == "initialize":
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": PROTOCOL_VERSION,
                    "capabilities": {
                        "tools": {"listChanged": False},
                    },
                    "serverInfo": SERVER_INFO,
                },
            }

        if method == "ping":
            return {"jsonrpc": "2.0", "id": req_id, "result": {}}

        if method == "tools/list":
            return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}}

        if method == "tools/call":
            tool_name = params.get("name", "")
            tool_args = params.get("arguments") or {}
            try:
                res = self.call_tool(tool_name, tool_args)
                return {"jsonrpc": "2.0", "id": req_id, "result": res}
            except Exception as e:
                return {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "content": [{"type": "text", "text": f"Hardware tool error: {e}"}],
                        "isError": True,
                    },
                }

        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": -32601, "message": f"Method not found: {method}"},
        }


def _default_board_ip():
    env_ip = os.environ.get("P4_BOARD_IP", "").strip()
    if env_ip:
        return env_ip
    cfg_path = os.path.join(BASE_DIR, "config.json")
    if os.path.isfile(cfg_path):
        try:
            with open(cfg_path, "r", encoding="utf-8") as f:
                ip = str(json.load(f).get("board_ip", "")).strip()
            if ip:
                return ip
        except Exception:
            pass
    return "192.168.1.100"


def serve_stdio(server):
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError as e:
            resp = {
                "jsonrpc": "2.0",
                "id": None,
                "error": {"code": -32700, "message": f"Parse error: {e}"},
            }
            sys.stdout.write(json.dumps(resp, ensure_ascii=False) + "\n")
            sys.stdout.flush()
            continue
        resp = server.handle_jsonrpc(msg)
        if resp is not None:
            sys.stdout.write(json.dumps(resp, ensure_ascii=False) + "\n")
            sys.stdout.flush()


def main():
    parser = argparse.ArgumentParser(description="ESP32-P4 AI Agent MCP Hardware Server (stdio)")
    parser.add_argument("--board-ip", default=_default_board_ip(), help="LAN IP of ESP32-P4 board")
    parser.add_argument(
        "--demo",
        action="store_true",
        default=os.environ.get("P4_DEMO_MODE", "").strip() in ("1", "true", "yes"),
        help="Run against built-in virtual ESP32-P4 simulator (zero hardware required)",
    )
    args = parser.parse_args()
    srv = P4HardwareMCPServer(board_ip=args.board_ip, demo_mode=args.demo)
    serve_stdio(srv)


if __name__ == "__main__":
    main()
