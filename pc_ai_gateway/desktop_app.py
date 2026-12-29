#!/usr/bin/env python3
"""
小P 智行中控 (P4-Jarvis OS) — 原生 Windows 桌面客户端
基于 Windows 内置 Edge WebView2 (pywebview) + 系统托盘常驻 (pystray) + 单实例唤醒
功能：
  1. 无浏览器地址栏、无黑框终端，双击桌面图标秒开独立桌面软件
  2. 自动静默拉起本地 Ollama (11434) 与电脑 AI 网关 (server.py :8765)
  3. 点窗口右上角 × 自动最小化到右下角系统托盘，继续后台守护 ESP32-P4
  4. 托盘右键菜单支持：打开主界面 / 直达双核剖析压测台 / 重新绑定开发板 / 彻底退出
"""

import ctypes
import json
import os
import socket
import subprocess
import sys
import threading
import time
import urllib.request
import webbrowser

import pystray
from PIL import Image
import webview

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
SERVER_SCRIPT = os.path.join(BASE_DIR, "server.py")
ICON_PATH = os.path.join(BASE_DIR, "assets", "xiaop_app.ico")
LOG_PATH = os.path.join(BASE_DIR, "gateway_app.log")
GATEWAY_PORT = 8765
WAKE_PORT = 18769
APP_URL = f"http://127.0.0.1:{GATEWAY_PORT}/"
APP_TITLE = "小P 智行中控 · P4-Jarvis OS"

CREATE_NO_WINDOW = 0x08000000

_window = None
_tray = None
_server_proc = None
_quitting = False
_notified_tray_once = False


def _set_windows_app_id():
    try:
        ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID("P4Jarvis.XiaoP.DesktopApp.1")
    except Exception:
        pass


def _port_open(port, host="127.0.0.1", timeout=0.35):
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def _try_wake_existing_instance():
    """If app is already running, ask it to show & focus its window and return True."""
    try:
        with socket.create_connection(("127.0.0.1", WAKE_PORT), timeout=0.4) as s:
            s.sendall(b"SHOW")
            return True
    except OSError:
        return False


def _ensure_ollama_running():
    if _port_open(11434):
        return
    candidates = [
        os.path.join(os.environ.get("LOCALAPPDATA", ""), "Programs", "Ollama", "ollama.exe"),
        "ollama.exe",
    ]
    for exe in candidates:
        if exe == "ollama.exe" or os.path.isfile(exe):
            try:
                subprocess.Popen(
                    [exe, "serve"],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    creationflags=CREATE_NO_WINDOW,
                )
                return
            except Exception:
                pass


def _ensure_gateway_running(demo=False):
    global _server_proc
    if _port_open(GATEWAY_PORT):
        return True

    py_exe = sys.executable
    if py_exe.lower().endswith("pythonw.exe"):
        alt = py_exe[:-11] + "python.exe"
        if os.path.isfile(alt):
            py_exe = alt

    env = os.environ.copy()
    env["PYTHONUTF8"] = "1"
    try:
        log_fp = open(LOG_PATH, "a", encoding="utf-8", buffering=1)
    except Exception:
        log_fp = subprocess.DEVNULL

    cmd = [py_exe, "-u", SERVER_SCRIPT]
    if demo:
        cmd.append("--demo")

    _server_proc = subprocess.Popen(
        cmd,
        cwd=BASE_DIR,
        env=env,
        stdout=log_fp,
        stderr=log_fp,
        creationflags=CREATE_NO_WINDOW,
    )

    t0 = time.time()
    while time.time() - t0 < 15.0:
        if _port_open(GATEWAY_PORT, timeout=0.25):
            return True
        if _server_proc.poll() is not None:
            return False
        time.sleep(0.2)
    return _port_open(GATEWAY_PORT)


def _apply_native_win32_icon():
    """Apply custom .ico to the pywebview WinForms/WebView2 top-level window for crisp Taskbar & Titlebar."""
    if not os.path.isfile(ICON_PATH):
        return
    try:
        user32 = ctypes.windll.user32
        IMAGE_ICON = 1
        LR_LOADFROMFILE = 0x0010
        WM_SETICON = 0x0080
        ICON_SMALL = 0
        ICON_BIG = 1
        hicon_big = user32.LoadImageW(0, ICON_PATH, IMAGE_ICON, 48, 48, LR_LOADFROMFILE)
        hicon_sml = user32.LoadImageW(0, ICON_PATH, IMAGE_ICON, 16, 16, LR_LOADFROMFILE)
        for _ in range(25):
            hwnd = user32.FindWindowW(None, APP_TITLE)
            if hwnd:
                if hicon_big:
                    user32.SendMessageW(hwnd, WM_SETICON, ICON_BIG, hicon_big)
                if hicon_sml:
                    user32.SendMessageW(hwnd, WM_SETICON, ICON_SMALL, hicon_sml)
                return
            time.sleep(0.2)
    except Exception:
        pass


def _show_window(switch_tab=None):
    global _window
    if not _window:
        return
    try:
        _window.show()
        _window.restore()
        # Bring to front on Windows
        hwnd = ctypes.windll.user32.FindWindowW(None, APP_TITLE)
        if hwnd:
            ctypes.windll.user32.ShowWindow(hwnd, 9)  # SW_RESTORE
            ctypes.windll.user32.SetForegroundWindow(hwnd)
        if switch_tab:
            _window.evaluate_js(f"if(typeof switchTab==='function') switchTab('{switch_tab}');")
    except Exception:
        pass


def _start_wake_listener():
    def _loop():
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            srv.bind(("127.0.0.1", WAKE_PORT))
            srv.listen(4)
            srv.settimeout(1.0)
        except OSError:
            srv.close()
            return
        while not _quitting:
            try:
                conn, _ = srv.accept()
                with conn:
                    data = conn.recv(64)
                    if b"SHOW" in data:
                        _show_window()
            except socket.timeout:
                continue
            except OSError:
                break
        try:
            srv.close()
        except Exception:
            pass

    threading.Thread(target=_loop, daemon=True, name="single-instance-wake").start()


def _rebind_board_action(icon, item):
    def _do():
        try:
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            req = urllib.request.Request(
                f"http://127.0.0.1:{GATEWAY_PORT}/api/gw/bind_board",
                data=json.dumps({"mode": "gateway"}).encode("utf-8"),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with opener.open(req, timeout=5) as r:
                d = json.loads(r.read().decode("utf-8", "ignore"))
                msg = f"绑定成功 ({d.get('lan_ip','')})" if d.get("ok") else (d.get("error") or "绑定失败")
        except Exception as e:
            msg = f"绑定失败: {e}"
        try:
            icon.notify(msg, "小P 智行中控")
        except Exception:
            pass
    threading.Thread(target=_do, daemon=True).start()


def _quit_app(icon=None, item=None):
    global _quitting, _server_proc
    _quitting = True
    try:
        if _tray:
            _tray.stop()
    except Exception:
        pass
    try:
        if _window:
            _window.destroy()
    except Exception:
        pass
    try:
        if _server_proc and _server_proc.poll() is None:
            _server_proc.terminate()
            _server_proc.wait(timeout=2)
    except Exception:
        pass
    os._exit(0)


def _start_system_tray():
    global _tray
    try:
        img = Image.open(ICON_PATH) if os.path.isfile(ICON_PATH) else Image.new("RGBA", (64, 64), (236, 59, 131, 255))
    except Exception:
        img = Image.new("RGBA", (64, 64), (236, 59, 131, 255))

    menu = pystray.Menu(
        pystray.MenuItem("打开小P智行中控", lambda icon, item: _show_window(), default=True),
        pystray.MenuItem("RTOS 双核剖析 & 压测台", lambda icon, item: _show_window("proactive")),
        pystray.MenuItem("重新绑定 ESP32-P4 开发板", _rebind_board_action),
        pystray.MenuItem("在浏览器中打开 (8765)", lambda icon, item: webbrowser.open(APP_URL)),
        pystray.Menu.SEPARATOR,
        pystray.MenuItem("彻底退出小P后台服务", _quit_app),
    )
    _tray = pystray.Icon("P4JarvisXiaoP", img, "小P 智行中控 (运行中)", menu)
    threading.Thread(target=_tray.run, daemon=True, name="xiaop-tray").start()


def _on_closing():
    global _notified_tray_once
    if _quitting:
        return True
    try:
        if _window:
            _window.hide()
        if _tray and not _notified_tray_once:
            _notified_tray_once = True
            _tray.notify("已最小化到右下角托盘继续守护 ESP32-P4，双击托盘图标可随时打开。", "小P 智行中控")
    except Exception:
        pass
    return False  # Cancel close -> stay resident in tray!


def main():
    global _window
    _set_windows_app_id()

    if _try_wake_existing_instance():
        return

    _ensure_ollama_running()
    _ensure_gateway_running(demo="--demo" in sys.argv[1:])
    _start_wake_listener()
    _start_system_tray()

    _window = webview.create_window(
        APP_TITLE,
        APP_URL,
        width=1320,
        height=840,
        min_size=(1024, 680),
        background_color="#F3F5FB",
        text_select=True,
    )
    _window.events.closing += _on_closing

    threading.Thread(target=_apply_native_win32_icon, daemon=True).start()
    webview.start(gui="edgechromium", debug=False)


if __name__ == "__main__":
    main()
