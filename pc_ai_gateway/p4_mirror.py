#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
P4-Jarvis (小P) 10.1" Desktop Screen Mirror & Remote Control Viewer (Inspired by Meta MUSE_MIRROR).
Supports TWO modes out of the box:
  1. Wi-Fi High-Speed Mode (default, 10~20 FPS, zero COM8 conflict):
       python p4_mirror.py --ip 172.20.10.2
  2. USB Cable Serial Mode (MUSE_MIRROR=1 style over COM8 console cable, no Wi-Fi needed!):
       python p4_mirror.py --port COM8

Controls:
  - Left Click / Drag on mirrored screen -> live touch on ESP32-P4 10.1" screen!
  - Type on PC keyboard -> sends keystrokes straight to ESP32-P4 input box!
  - Ctrl+S -> Save crisp screenshot to Desktop
  - Ctrl+R -> Start/Stop MP4 screen recording (uses ffmpeg)
  - Ctrl+T -> Toggle Always-on-Top window
"""

import argparse
import datetime
import http.client
import io
import os
import shutil
import struct
import subprocess
import sys
import threading
import time
import tkinter as tk
from tkinter import messagebox

from PIL import Image, ImageTk

try:
    import serial
except Exception:
    serial = None


def detect_wlan_ip(board_ip="172.20.10.2"):
    import socket
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((board_ip, 80))
        return s.getsockname()[0]
    except Exception:
        return "0.0.0.0"
    finally:
        s.close()


class MirrorClient:
    def __init__(self, board_ip="172.20.10.2", port=None, baud=115200):
        self.board_ip = board_ip
        self.port = port
        self.baud = baud
        self.local_ip = detect_wlan_ip(board_ip)
        self.ser = None
        self.ser_lock = threading.Lock()
        if port:
            if serial is None:
                raise RuntimeError("pyserial not installed")
            self.ser = serial.Serial()
            self.ser.port = port
            self.ser.baudrate = baud
            self.ser.timeout = 2.0
            self.ser.dtr = False
            self.ser.rts = False
            self.ser.open()

    def close(self):
        if self.ser:
            try:
                self.ser.close()
            except Exception:
                pass
            self.ser = None

    def grab_jpeg(self):
        if self.ser:
            with self.ser_lock:
                self.ser.reset_input_buffer()
                self.ser.write(b"P4MIRROR:SNAP\n")
                self.ser.flush()
                buf = b""
                deadline = time.time() + 3.0
                while time.time() < deadline:
                    chunk = self.ser.read(4096)
                    if chunk:
                        buf += chunk
                        idx = buf.find(b"P4MG")
                        if idx >= 0 and len(buf) >= idx + 8:
                            length = struct.unpack("<I", buf[idx + 4 : idx + 8])[0]
                            if 100 <= length <= 500000:
                                need = idx + 8 + length
                                while len(buf) < need and time.time() < deadline:
                                    more = self.ser.read(min(8192, need - len(buf)))
                                    if more:
                                        buf += more
                                if len(buf) >= need:
                                    return buf[idx + 8 : need]
                                break
                return None
        # Fast direct Wi-Fi HTTP mode (binds WLAN IP to bypass Clash TUN)
        src = (self.local_ip, 0) if self.local_ip not in ("0.0.0.0", "127.0.0.1") else None
        conn = http.client.HTTPConnection(self.board_ip, 80, timeout=2.5, source_address=src)
        try:
            conn.request("GET", "/api/screen.jpg")
            r = conn.getresponse()
            if r.status == 200:
                return r.read()
            return None
        finally:
            conn.close()

    def send_touch(self, x, y, act=2):
        x = max(0, min(1279, int(x)))
        y = max(0, min(799, int(y)))
        if self.ser:
            with self.ser_lock:
                self.ser.write(f"P4MIRROR:TOUCH {x} {y} {act}\n".encode("ascii"))
                self.ser.flush()
            return
        act_s = "tap" if act == 2 else ("down" if act == 1 else "up")
        src = (self.local_ip, 0) if self.local_ip not in ("0.0.0.0", "127.0.0.1") else None
        conn = http.client.HTTPConnection(self.board_ip, 80, timeout=2.0, source_address=src)
        try:
            conn.request("POST", f"/api/touch?x={x}&y={y}&act={act_s}", body=b"")
            conn.getresponse().read()
        except Exception:
            pass
        finally:
            conn.close()

    def send_key(self, code):
        if self.ser:
            with self.ser_lock:
                self.ser.write(f"P4MIRROR:KEY {int(code)}\n".encode("ascii"))
                self.ser.flush()
            return
        src = (self.local_ip, 0) if self.local_ip not in ("0.0.0.0", "127.0.0.1") else None
        conn = http.client.HTTPConnection(self.board_ip, 80, timeout=2.0, source_address=src)
        try:
            conn.request("POST", f"/api/key?code={int(code)}", body=b"")
            conn.getresponse().read()
        except Exception:
            pass
        finally:
            conn.close()


class MirrorApp:
    def __init__(self, root, client, width=960, height=600):
        self.root = root
        self.client = client
        self.w = width
        self.h = height
        self.running = True
        self.topmost = False
        self.last_pil = None
        self.tk_img = None
        self.fps_cnt = 0
        self.fps_t0 = time.time()
        self.rec_proc = None
        self.rec_path = ""

        mode_txt = f"USB 有线 ({client.port})" if client.port else f"极速局域网 ({client.board_ip})"
        self.root.title(f"小P (P4-Jarvis) 10.1寸 屏幕镜像与反向操控 — {mode_txt}")
        self.root.configure(bg="#090e1a")

        bar = tk.Frame(root, bg="#111827", pady=6, padx=10)
        bar.pack(fill=tk.X)
        self.lbl_info = tk.Label(bar, text=f"连接中... ({mode_txt})", bg="#111827", fg="#67e8f9", font=("Microsoft YaHei", 10))
        self.lbl_info.pack(side=tk.LEFT)
        tk.Button(bar, text="📷 截屏 (Ctrl+S)", command=self.save_shot, bg="#1e293b", fg="#f8fafc", relief=tk.FLAT, padx=8).pack(side=tk.RIGHT, padx=4)
        self.btn_rec = tk.Button(bar, text="⏺ 录屏 (Ctrl+R)", command=self.toggle_rec, bg="#1e293b", fg="#fca5a5", relief=tk.FLAT, padx=8)
        self.btn_rec.pack(side=tk.RIGHT, padx=4)
        self.btn_top = tk.Button(bar, text="📌 置顶 (Ctrl+T)", command=self.toggle_top, bg="#1e293b", fg="#e2e8f0", relief=tk.FLAT, padx=8)
        self.btn_top.pack(side=tk.RIGHT, padx=4)

        self.canvas = tk.Label(root, bg="#050811", width=width, height=height, cursor="hand2")
        self.canvas.pack(padx=6, pady=6)

        self.canvas.bind("<ButtonPress-1>", self.on_down)
        self.canvas.bind("<B1-Motion>", self.on_drag)
        self.canvas.bind("<ButtonRelease-1>", self.on_up)
        self.root.bind("<Key>", self.on_key)
        self.root.bind("<Control-s>", lambda e: self.save_shot())
        self.root.bind("<Control-r>", lambda e: self.toggle_rec())
        self.root.bind("<Control-t>", lambda e: self.toggle_top())
        self.root.protocol("WM_DELETE_WINDOW", self.on_close)

        threading.Thread(target=self.pull_loop, daemon=True).start()

    def _map_xy(self, ev):
        cw = max(1, self.canvas.winfo_width())
        ch = max(1, self.canvas.winfo_height())
        return int(ev.x * 1280 / cw), int(ev.y * 800 / ch)

    def on_down(self, ev):
        x, y = self._map_xy(ev)
        threading.Thread(target=self.client.send_touch, args=(x, y, 1), daemon=True).start()

    def on_drag(self, ev):
        x, y = self._map_xy(ev)
        threading.Thread(target=self.client.send_touch, args=(x, y, 1), daemon=True).start()

    def on_up(self, ev):
        x, y = self._map_xy(ev)
        threading.Thread(target=self.client.send_touch, args=(x, y, 0), daemon=True).start()

    def on_key(self, ev):
        if ev.state & 0x4:  # Ctrl pressed
            return
        if ev.keysym == "Return":
            code = 10
        elif ev.keysym == "BackSpace":
            code = 8
        elif ev.keysym == "Escape":
            code = 27
        elif ev.char and 32 <= ord(ev.char) < 127:
            code = ord(ev.char)
        else:
            return
        threading.Thread(target=self.client.send_key, args=(code,), daemon=True).start()

    def toggle_top(self):
        self.topmost = not self.topmost
        self.root.attributes("-topmost", self.topmost)
        self.btn_top.config(bg="#0c4a6e" if self.topmost else "#1e293b")

    def save_shot(self):
        if self.last_pil is None:
            return
        desk = os.path.join(os.path.expanduser("~"), "Desktop")
        ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        out = os.path.join(desk, f"p4_jarvis_screen_{ts}.png")
        self.last_pil.save(out)
        self.lbl_info.config(text=f"✅ 已保存截屏: {os.path.basename(out)}")

    def toggle_rec(self):
        if self.rec_proc is not None:
            try:
                self.rec_proc.stdin.close()
                self.rec_proc.wait(timeout=4)
            except Exception:
                pass
            self.rec_proc = None
            self.btn_rec.config(text="⏺ 录屏 (Ctrl+R)", bg="#1e293b")
            self.lbl_info.config(text=f"✅ 录屏已保存: {os.path.basename(self.rec_path)}")
            return
        ff = shutil.which("ffmpeg")
        if not ff:
            messagebox.showwarning("缺少 ffmpeg", "未在 PATH 找到 ffmpeg，无法录屏。")
            return
        desk = os.path.join(os.path.expanduser("~"), "Desktop")
        ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        self.rec_path = os.path.join(desk, f"p4_jarvis_rec_{ts}.mp4")
        self.rec_proc = subprocess.Popen(
            [ff, "-y", "-f", "image2pipe", "-vcodec", "mjpeg", "-r", "10", "-i", "-",
             "-vcodec", "libx264", "-pix_fmt", "yuv420p", self.rec_path],
            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        self.btn_rec.config(text="⏹ 停止录屏", bg="#7f1d1d")

    def pull_loop(self):
        while self.running:
            try:
                jpg = self.client.grab_jpeg()
                if jpg:
                    if self.rec_proc and self.rec_proc.stdin:
                        try:
                            self.rec_proc.stdin.write(jpg)
                        except Exception:
                            pass
                    im = Image.open(io.BytesIO(jpg)).convert("RGB")
                    self.last_pil = im
                    disp = im.resize((self.w, self.h), Image.BILINEAR)
                    self.fps_cnt += 1
                    now = time.time()
                    if now - self.fps_t0 >= 1.0:
                        fps = self.fps_cnt / (now - self.fps_t0)
                        self.fps_cnt = 0
                        self.fps_t0 = now
                        kb = len(jpg) / 1024.0
                        self.root.after(0, lambda f=fps, k=kb: self.lbl_info.config(
                            text=f"🟢 实时镜像中 | {f:.1f} FPS | {k:.1f} KB/帧 | 鼠标点击即可反向控屏"
                        ))
                    self.root.after(0, self._show_image, disp)
                else:
                    time.sleep(0.25)
            except Exception as e:
                self.root.after(0, lambda m=str(e)[:60]: self.lbl_info.config(text=f"⏳ 等待开发板上线... ({m})"))
                time.sleep(0.8)

    def _show_image(self, pil_img):
        if not self.running:
            return
        self.tk_img = ImageTk.PhotoImage(pil_img)
        self.canvas.config(image=self.tk_img)

    def on_close(self):
        self.running = False
        if self.rec_proc:
            self.toggle_rec()
        self.client.close()
        self.root.destroy()


def main():
    ap = argparse.ArgumentParser(description="P4-Jarvis 10.1\" Screen Mirror & Remote Control")
    ap.add_argument("--ip", default="172.20.10.2", help="ESP32-P4 Wi-Fi IP (default 172.20.10.2)")
    ap.add_argument("--port", default=None, help="Optional USB serial cable port (e.g. COM8)")
    ap.add_argument("--baud", type=int, default=115200, help="Serial baud rate (default 115200)")
    args = ap.parse_args()

    client = MirrorClient(board_ip=args.ip, port=args.port, baud=args.baud)
    root = tk.Tk()
    MirrorApp(root, client)
    root.mainloop()


if __name__ == "__main__":
    main()
