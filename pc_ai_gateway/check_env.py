#!/usr/bin/env python3
"""
Environment Doctor for ESP32-P4 AI Agent (P4-Jarvis) PC AI Gateway.
Run: python pc_ai_gateway/check_env.py
"""

import importlib
import json
import os
import socket
import sys
import urllib.request

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
CONFIG_PATH = os.path.join(BASE_DIR, "config.json")
EXAMPLE_PATH = os.path.join(BASE_DIR, "config.example.json")


def status_line(level, title, detail):
    print(f"[{level:4s}] {title:<26s} | {detail}")


def check_python():
    v = sys.version_info
    ok = (v.major, v.minor) >= (3, 9)
    status_line("OK" if ok else "FAIL", "Python Version", f"{v.major}.{v.minor}.{v.micro} (requires >= 3.9)")
    return ok


def check_packages():
    required = [
        ("PIL", "pillow"),
        ("numpy", "numpy"),
        ("certifi", "certifi"),
        ("serial", "pyserial"),
    ]
    optional = [
        ("sherpa_onnx", "sherpa-onnx (offline fast wake-word / STT)"),
    ]
    all_ok = True
    for mod, pkg in required:
        try:
            importlib.import_module(mod)
            status_line("OK", f"Package: {pkg}", "installed")
        except Exception:
            status_line("FAIL", f"Package: {pkg}", f"missing -> run: pip install -r requirements.txt")
            all_ok = False
    for mod, desc in optional:
        try:
            importlib.import_module(mod)
            status_line("OK", f"Optional: {mod}", "installed")
        except Exception:
            status_line("WARN", f"Optional: {mod}", f"not installed ({desc})")
    return all_ok


def check_config():
    if not os.path.exists(CONFIG_PATH):
        status_line("WARN", "config.json", f"not found -> copy {os.path.basename(EXAMPLE_PATH)} to config.json")
        return None
    try:
        with open(CONFIG_PATH, "r", encoding="utf-8") as f:
            cfg = json.load(f)
        model = cfg.get("cloud_model", "")
        url = cfg.get("cloud_chat_url", "")
        board_ip = cfg.get("board_ip", "")
        key = cfg.get("cloud_api_key", "")
        if "YOUR_" in str(key):
            status_line("WARN", "config.json", f"placeholder API key detected (model={model}, board_ip={board_ip})")
        else:
            status_line("OK", "config.json", f"loaded (model={model}, url={url}, board_ip={board_ip})")
        return cfg
    except Exception as e:
        status_line("FAIL", "config.json", f"invalid JSON: {e}")
        return None


def check_ollama():
    try:
        with urllib.request.urlopen("http://127.0.0.1:11434/api/tags", timeout=2) as r:
            data = json.loads(r.read().decode("utf-8", "ignore"))
            models = [m.get("name", "") for m in data.get("models", [])]
            has_xiaop = any("xiaop-7b" in m for m in models)
            if has_xiaop:
                status_line("OK", "Local Ollama (:11434)", f"running, xiaop-7b ready (total {len(models)} models)")
            else:
                status_line("WARN", "Local Ollama (:11434)", f"running, xiaop-7b not imported yet (models: {models[:4]})")
    except Exception:
        status_line("WARN", "Local Ollama (:11434)", "not running (ignore if using cloud DeepSeek / API)")


def check_board(board_ip):
    if not board_ip:
        return
    try:
        s = socket.create_connection((board_ip, 80), timeout=1.5)
        s.close()
        status_line("OK", f"ESP32-P4 ({board_ip}:80)", "reachable on LAN")
    except Exception:
        status_line("WARN", f"ESP32-P4 ({board_ip}:80)", "not reachable right now (power on board & check same Wi-Fi)")


def main():
    print("=" * 72)
    print("  ESP32-P4 AI Agent (P4-Jarvis) · PC Gateway Environment Doctor")
    print("=" * 72)
    py_ok = check_python()
    pkg_ok = check_packages()
    cfg = check_config()
    check_ollama()
    if cfg and cfg.get("board_ip"):
        check_board(cfg["board_ip"])
    print("=" * 72)
    if py_ok and pkg_ok:
        print("Result: Core environment looks good! Start gateway with: python server.py --open-ui")
        sys.exit(0)
    else:
        print("Result: Please resolve the [FAIL] items above before launching the gateway.")
        sys.exit(1)


if __name__ == "__main__":
    main()
