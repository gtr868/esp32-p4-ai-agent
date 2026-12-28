#!/usr/bin/env python3
"""
AI Agent 工具集
支持:
  1. play_music         - 听歌点歌与播放控制 (本地内置钢琴/八音盒曲库 + ~/Music + 开发板8欧喇叭推送 + 网易云在线搜歌)
  2. get_weather        - 实时联网查全国/全球城市天气与温度 (Open-Meteo 免费免Key)
  3. web_search         - 实时联网搜索资讯/百科 (Bing CN RSS 免费免Key)
  4. control_pc         - 安全白名单语音控制 Windows 电脑 (音量/静音/媒体切歌/打开常用软件与网页)
  5. capture_board_cam  - 远程触发 ESP32-P4 OV5647 摄像头实时抓拍并供大模型识图
  6. capture_pc_screen  - 实时截取电脑桌面画面供大模型分析 (如看报错/看文档)
  7. control_board      - 语音调节开发板大屏亮度、表情模式与喇叭音量
"""

import base64
import ctypes
import ctypes.wintypes
import http.client
import io
import json
import os
import re
import ssl
import subprocess
import urllib.parse
import xml.etree.ElementTree as ET

try:
    from PIL import ImageGrab
except Exception:
    ImageGrab = None

LAST_SCREEN_SIZE = [1024, 640]

WMO_ZH = {
    0: "晴朗", 1: "大部晴朗", 2: "多云", 3: "阴天",
    45: "有雾", 48: "冻雾",
    51: "毛毛雨", 53: "小雨", 55: "中毛毛雨",
    61: "小雨", 63: "中雨", 65: "大雨",
    71: "小雪", 73: "中雪", 75: "大雪",
    80: "阵雨", 81: "中阵雨", 82: "暴雨",
    95: "雷阵雨", 96: "雷阵雨伴冰雹", 99: "强雷暴",
}

AGENT_TOOLS = [
    {
        "type": "function",
        "function": {
            "name": "play_music",
            "description": "当用户说'我想听歌'、'放首歌'、'放首天空之城/卡农/轻音乐'、'听周杰伦的晴天'、'用板子放歌'、'下一首'、'暂停/停止音乐'时调用此工具播放或控制音乐。",
            "parameters": {
                "type": "object",
                "properties": {
                    "action": {
                        "type": "string",
                        "enum": ["play", "pause", "resume", "stop", "next", "prev"],
                        "description": "音乐动作：play=播放/点歌，pause=暂停，resume=继续，stop=停止，next=下一首，prev=上一首",
                    },
                    "query": {
                        "type": "string",
                        "description": "可选歌名、歌手或风格，如'天空之城'、'卡农'、'周杰伦 晴天'、'轻音乐'；用户只说'我想听歌'时留空即可",
                    },
                    "target": {
                        "type": "string",
                        "enum": ["pc", "board"],
                        "description": "播放设备：默认 pc（电脑音响），如果用户明确要求在开发板/板载喇叭放歌则填 board",
                    },
                },
                "required": ["action"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "get_weather",
            "description": "查询指定城市的实时天气、当前温度、湿度、风速以及今明两天最高最低温。",
            "parameters": {
                "type": "object",
                "properties": {
                    "city": {"type": "string", "description": "城市名称，如 北京、上海、广州、成都、杭州"}
                },
                "required": ["city"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "web_search",
            "description": "联网搜索实时新闻、技术资料、百科知识或最新事件。",
            "parameters": {
                "type": "object",
                "properties": {
                    "query": {"type": "string", "description": "搜索关键词"}
                },
                "required": ["query"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "wechat_call",
            "description": "在电脑版微信中自动置顶窗口、搜索指定联系人并点击微信聊天工具栏里的【视频通话】或【语音通话】图标发起真实通话。",
            "parameters": {
                "type": "object",
                "properties": {
                    "contact": {
                        "type": "string",
                        "description": "微信联系人姓名或备注（如 '秦瑞'、'宝宝'）；如果已在目标聊天界面可留空",
                    },
                    "call_type": {
                        "type": "string",
                        "enum": ["video", "voice"],
                        "description": "通话类型：video=视频电话/视频通话，voice=语音电话/语音通话",
                    },
                },
                "required": ["call_type"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "wechat_send",
            "description": "在电脑版微信中自动置顶窗口、搜索指定联系人（或直接向当前已打开的聊天窗口）输入并发送中文/英文/数字消息。发天气/关心类消息前可先调用 get_weather 获取真实天气再把完整祝福语传入 message。",
            "parameters": {
                "type": "object",
                "properties": {
                    "contact": {
                        "type": "string",
                        "description": "微信联系人姓名或备注（如 '宝宝'、'张翔宇'）。如果用户明确说'我已经打开聊天页面了/直接给她发'则留空字符串 ''",
                    },
                    "message": {
                        "type": "string",
                        "description": "要真正发送出去的完整消息正文",
                    },
                },
                "required": ["message"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "control_pc",
            "description": "控制用户的 Windows 电脑：自动扫描并打开电脑上已安装的任意客户端软件(open_app，如豆包/微信/QQ/MATLAB/Keil/VS Code/网易云/腾讯会议等)、打开任意网址(open_url)、点击/双击/右键屏幕坐标、向输入框输入中英文文字并可回车(type_text)、快捷键(ctrl_f/enter/space/f全屏等)、滚轮翻页、关闭窗口/软件、调音量、B站搜视频。",
            "parameters": {
                "type": "object",
                "properties": {
                    "action": {
                        "type": "string",
                        "enum": [
                            "open_app", "open_url", "search_bilibili",
                            "click", "double_click", "right_click",
                            "type_text", "key_press",
                            "scroll_down", "scroll_up",
                            "close_window", "close_app",
                            "volume_up", "volume_down", "volume_mute",
                            "media_play_pause", "media_next", "media_prev"
                        ],
                        "description": "打开电脑上任意已安装的桌面软件用 open_app(target='软件名')，系统会自动全盘开始菜单扫描启动；打开任意网页用 open_url(target='https://...')；输入中英文文字用 type_text",
                    },
                    "target": {
                        "type": "string",
                        "description": "open_app 时填任意软件名或网站名(如 豆包/豆包浏览器/微信/QQ/MATLAB/Keil/VS Code/学习通官网/B站等)；open_url 时填完整网址；type_text 时填要输入的任意文字；key_press 时填 ctrl_f/ctrl_a/backspace/enter/space/f/esc/left/right/browser_back/close_tab/refresh；search_bilibili 时填搜索词",
                    },
                    "press_enter": {
                        "type": "boolean",
                        "description": "仅 type_text 使用：输入文字后是否自动按回车键（例如发送微信消息或提交搜索时填 true，搜索联系人等待下拉列表时填 false）",
                    },
                    "browser": {
                        "type": "string",
                        "enum": ["default", "edge", "chrome"],
                        "description": "可选，当用户明确说用微软浏览器(edge)或谷歌浏览器(chrome)打开网页时指定",
                    },
                    "x": {
                        "type": "integer",
                        "description": "当 action 为 click/double_click/right_click 时，目标中心在刚截取的电脑屏幕图上的 X 像素坐标（0 到图宽）",
                    },
                    "y": {
                        "type": "integer",
                        "description": "当 action 为 click/double_click/right_click 时，目标中心在刚截取的电脑屏幕图上的 Y 像素坐标（0 到图高）",
                    },
                },
                "required": ["action"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "capture_board_camera",
            "description": "当用户说'看看我手里/桌面上是什么'、'帮我拍张照看看'、'识别一下眼前物体'但当前请求未附带图片时，主动调用开发板 OV5647 摄像头抓拍实时照片来查看。",
            "parameters": {
                "type": "object",
                "properties": {
                    "reason": {"type": "string", "description": "拍照目的"}
                },
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "capture_pc_screen",
            "description": "当用户说'看看我电脑屏幕'、'帮我看看电脑上这个页面/报错'时，截取当前 Windows 电脑桌面画面来查看。",
            "parameters": {
                "type": "object",
                "properties": {
                    "reason": {"type": "string", "description": "截屏查看目的"}
                },
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "control_board",
            "description": "控制 ESP32-P4 开发板自身：调节 10.1 寸屏幕亮度(15-100)、切换表情状态(0待机/1聆听/2思考/3视觉)或调节板载喇叭音量(0-100)。",
            "parameters": {
                "type": "object",
                "properties": {
                    "brightness": {"type": "integer", "description": "屏幕亮度 15-100"},
                    "mode": {"type": "integer", "description": "表情模式 0=待机 1=聆听 2=思考 3=视觉"},
                    "volume": {"type": "integer", "description": "板载8欧喇叭音量 0-100"},
                },
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "capture_phone_screen",
            "description": "截取已连接的安卓手机 / 华为 MatePad Pro 平板当前屏幕画面供视觉识别与定位点击。",
            "parameters": {
                "type": "object",
                "properties": {
                    "reason": {"type": "string", "description": "截屏目的"}
                },
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "control_phone",
            "description": "通过 ADB 控制已连接的安卓手机 / 华为 MatePad Pro 平板：打开任意 App、点击屏幕坐标(0-1000)、上下左右滑动、输入文字、按返回/主页/回车键、或开启无线 ADB。",
            "parameters": {
                "type": "object",
                "properties": {
                    "action": {
                        "type": "string",
                        "enum": ["open_app", "close_app", "search_bilibili", "play_bilibili", "tap", "swipe", "swipe_up", "swipe_down", "swipe_left", "swipe_right", "type_text", "key", "status", "enable_wireless"],
                        "description": "操作类型：open_app 打开App，close_app 强制关闭退出App，search_bilibili 在平板B站直接搜索关键词，play_bilibili 在平板B站直接搜索并播放第一个视频，tap 点击(x,y)，swipe_up 向上滑刷下一条，type_text 输入文字，key 按键(home/back/enter/vol_up/vol_down/wakeup)，enable_wireless 切无线控制",
                    },
                    "target": {"type": "string", "description": "App名(如微信/抖音/B站/淘宝/QQ)、输入文字或按键名"},
                    "x": {"type": "integer", "description": "归一化横坐标 0~1000"},
                    "y": {"type": "integer", "description": "归一化纵坐标 0~1000"},
                    "x2": {"type": "integer", "description": "滑动终点横坐标 0~1000"},
                    "y2": {"type": "integer", "description": "滑动终点纵坐标 0~1000"},
                },
                "required": ["action"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "board_mcp",
            "description": (
                "通过 Xiaozhi 标准 JSON-RPC 2.0 MCP 协议直接调用 ESP32-P4 开发板上的 12 项硬件工具："
                "包括 ESP-WHO 离线人脸检测与身份识别(self.vision.set_face_ai / self.vision.enroll_face / self.vision.get_face_status / self.vision.clear_faces)、"
                "屏幕亮度(self.screen.set_brightness)、表情(self.screen.set_expression)、喇叭音量/提示音(self.audio_speaker.set_volume / play_tone)、"
                "OV5647拍照(self.camera.take_photo)、Wi-Fi/BLE/4G射频雷达扫描(self.rf_radar.scan)、设备全量状态(self.get_device_status)。"
            ),
            "parameters": {
                "type": "object",
                "properties": {
                    "tool_name": {
                        "type": "string",
                        "description": "MCP 工具名，如 self.vision.set_face_ai / self.vision.enroll_face / self.vision.get_face_status / self.vision.clear_faces / self.screen.set_brightness / self.audio_speaker.set_volume / self.rf_radar.scan / self.get_device_status",
                    },
                    "arguments": {
                        "type": "object",
                        "description": "传递给该 MCP 工具的参数对象，例如 {\"enable\": true, \"recognize\": true} 或 {\"brightness\": 85} 或 {\"mode\": \"lte_b3\"}",
                    },
                },
                "required": ["tool_name"],
            },
        },
    },
]


def _https_get(host, path, timeout=6):
    conn = http.client.HTTPSConnection(host, 443, timeout=timeout, context=ssl.create_default_context())
    try:
        conn.request("GET", path, headers={"User-Agent": "Mozilla/5.0 P4-Jarvis/1.0"})
        r = conn.getresponse()
        return r.status, r.read().decode("utf-8", "replace")
    finally:
        conn.close()


def tool_get_weather(city):
    city = (city or "北京").strip()
    try:
        s, d = _https_get(
            "geocoding-api.open-meteo.com",
            "/v1/search?name=" + urllib.parse.quote(city) + "&count=1&language=zh",
        )
        if s != 200:
            return f"天气定位查询失败(HTTP {s})"
        j = json.loads(d)
        results = j.get("results") or []
        if not results:
            return f"未找到城市「{city}」的坐标信息。"
        loc = results[0]
        lat, lon = loc["latitude"], loc["longitude"]
        cname = loc.get("name", city)

        s2, d2 = _https_get(
            "api.open-meteo.com",
            f"/v1/forecast?latitude={lat}&longitude={lon}"
            "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m"
            "&daily=temperature_2m_max,temperature_2m_min,weather_code"
            "&timezone=Asia%2FShanghai&forecast_days=2",
        )
        if s2 != 200:
            return f"天气预报查询失败(HTTP {s2})"
        w = json.loads(d2)
        cur = w.get("current", {})
        daily = w.get("daily", {})
        cond = WMO_ZH.get(cur.get("weather_code", 0), "多云")
        t_now = cur.get("temperature_2m", "--")
        rh = cur.get("relative_humidity_2m", "--")
        wind = cur.get("wind_speed_10m", "--")
        t_min0 = (daily.get("temperature_2m_min") or ["--"])[0]
        t_max0 = (daily.get("temperature_2m_max") or ["--"])[0]
        t_min1 = (daily.get("temperature_2m_min") or ["--", "--"])[1]
        t_max1 = (daily.get("temperature_2m_max") or ["--", "--"])[1]
        cond1 = WMO_ZH.get((daily.get("weather_code") or [0, 0])[1], "多云")
        return (
            f"{cname}实时天气：{cond}，当前 {t_now}℃，湿度 {rh}%，风速 {wind} km/h。"
            f"今日气温 {t_min0}~{t_max0}℃；明日{cond1}，{t_min1}~{t_max1}℃。"
        )
    except Exception as e:
        return f"查询天气异常：{e}"


def tool_web_search(query):
    query = (query or "").strip()
    if not query:
        return "搜索词为空。"
    try:
        s, raw = _https_get(
            "cn.bing.com",
            "/search?format=rss&q=" + urllib.parse.quote(query),
            timeout=7,
        )
        if s == 200 and "<item>" in raw:
            root = ET.fromstring(raw)
            items = []
            for item in root.findall(".//item")[:4]:
                title = (item.findtext("title") or "").strip()
                link = (item.findtext("link") or "").strip()
                desc = (item.findtext("description") or "").strip()
                desc = re.sub(r"<[^>]+>", "", desc)
                if title:
                    url_part = f" | 网址: {link}" if link else ""
                    items.append(f"- {title}：{desc[:90]}{url_part}")
            if items:
                return f"联网搜索「{query}」结果：\n" + "\n".join(items)
        return f"未从联网搜索获取到「{query}」的摘要结果。"
    except Exception as e:
        return f"联网搜索异常：{e}"


def _send_vk(vk_code, repeat=1):
    user32 = ctypes.windll.user32
    KEYEVENTF_KEYUP = 0x0002
    for _ in range(repeat):
        user32.keybd_event(vk_code, 0, 0, 0)
        user32.keybd_event(vk_code, 0, KEYEVENTF_KEYUP, 0)


def _send_hotkey(vk_mod, vk_key):
    import time as _t
    user32 = ctypes.windll.user32
    KEYEVENTF_KEYUP = 0x0002
    user32.keybd_event(vk_mod, 0, 0, 0)
    _t.sleep(0.02)
    user32.keybd_event(vk_key, 0, 0, 0)
    _t.sleep(0.02)
    user32.keybd_event(vk_key, 0, KEYEVENTF_KEYUP, 0)
    _t.sleep(0.02)
    user32.keybd_event(vk_mod, 0, KEYEVENTF_KEYUP, 0)


def _set_clipboard_unicode(text):
    """64-bit safe Windows CF_UNICODETEXT clipboard setter for 100% reliable Chinese/Emoji input."""
    import time as _t
    CF_UNICODETEXT = 13
    GMEM_MOVEABLE = 0x0002
    kernel32 = ctypes.windll.kernel32
    user32 = ctypes.windll.user32

    kernel32.GlobalAlloc.argtypes = [ctypes.c_uint, ctypes.c_size_t]
    kernel32.GlobalAlloc.restype = ctypes.c_void_p
    kernel32.GlobalLock.argtypes = [ctypes.c_void_p]
    kernel32.GlobalLock.restype = ctypes.c_void_p
    kernel32.GlobalUnlock.argtypes = [ctypes.c_void_p]
    kernel32.GlobalUnlock.restype = ctypes.c_bool
    kernel32.GlobalFree.argtypes = [ctypes.c_void_p]
    kernel32.GlobalFree.restype = ctypes.c_void_p
    user32.OpenClipboard.argtypes = [ctypes.c_void_p]
    user32.OpenClipboard.restype = ctypes.c_bool
    user32.EmptyClipboard.argtypes = []
    user32.EmptyClipboard.restype = ctypes.c_bool
    user32.SetClipboardData.argtypes = [ctypes.c_uint, ctypes.c_void_p]
    user32.SetClipboardData.restype = ctypes.c_void_p
    user32.CloseClipboard.argtypes = []
    user32.CloseClipboard.restype = ctypes.c_bool

    raw = (text + "\0").encode("utf-16-le")
    hmem = kernel32.GlobalAlloc(GMEM_MOVEABLE, len(raw))
    if not hmem:
        raise RuntimeError("GlobalAlloc failed")
    ptr = kernel32.GlobalLock(hmem)
    if not ptr:
        kernel32.GlobalFree(hmem)
        raise RuntimeError("GlobalLock failed")
    ctypes.memmove(ptr, raw, len(raw))
    kernel32.GlobalUnlock(hmem)

    opened = False
    for _ in range(10):
        if user32.OpenClipboard(None):
            opened = True
            break
        _t.sleep(0.03)
    if not opened:
        kernel32.GlobalFree(hmem)
        raise RuntimeError("OpenClipboard busy")
    try:
        user32.EmptyClipboard()
        if not user32.SetClipboardData(CF_UNICODETEXT, hmem):
            kernel32.GlobalFree(hmem)
            raise RuntimeError("SetClipboardData failed")
    finally:
        user32.CloseClipboard()


def _type_unicode_text(text, press_enter=False):
    import time as _t
    _set_clipboard_unicode(text)
    _t.sleep(0.05)
    _send_hotkey(0x11, 0x56)  # Ctrl+V
    _t.sleep(0.12)
    if press_enter:
        _send_vk(0x0D, 1)  # Enter
        _t.sleep(0.10)


def _mouse_click_scaled(x, y, mode="click"):
    """DPI-independent Windows absolute mouse click mapped from last screenshot size."""
    import time as _t
    w = max(1, int(LAST_SCREEN_SIZE[0]))
    h = max(1, int(LAST_SCREEN_SIZE[1]))
    xf = max(0.0, min(1.0, float(x) / float(w)))
    yf = max(0.0, min(1.0, float(y) / float(h)))
    abs_x = int(xf * 65535)
    abs_y = int(yf * 65535)

    user32 = ctypes.windll.user32
    MOUSEEVENTF_MOVE = 0x0001
    MOUSEEVENTF_LEFTDOWN = 0x0002
    MOUSEEVENTF_LEFTUP = 0x0004
    MOUSEEVENTF_RIGHTDOWN = 0x0008
    MOUSEEVENTF_RIGHTUP = 0x0010
    MOUSEEVENTF_ABSOLUTE = 0x8000

    user32.mouse_event(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
    _t.sleep(0.06)
    if mode == "right_click":
        user32.mouse_event(MOUSEEVENTF_RIGHTDOWN | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
        _t.sleep(0.03)
        user32.mouse_event(MOUSEEVENTF_RIGHTUP | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
    elif mode == "double_click":
        for _ in range(2):
            user32.mouse_event(MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
            _t.sleep(0.025)
            user32.mouse_event(MOUSEEVENTF_LEFTUP | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
            _t.sleep(0.06)
    else:
        user32.mouse_event(MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
        _t.sleep(0.03)
        user32.mouse_event(MOUSEEVENTF_LEFTUP | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)


def _launch_first_existing(paths, label):
    for p in paths:
        if os.path.exists(p):
            os.startfile(p)
            return f"已在电脑上打开{label}。"
    return None


_APP_INDEX_CACHE = {"ts": 0.0, "items": []}


def _scan_installed_apps():
    """Dynamically index all Windows Start Menu & Desktop .lnk shortcuts (cached 60s)."""
    import time as _t
    now = _t.time()
    if _APP_INDEX_CACHE["items"] and (now - _APP_INDEX_CACHE["ts"]) < 60.0:
        return _APP_INDEX_CACHE["items"]

    dirs = [
        os.path.join(os.environ.get("APPDATA", ""), r"Microsoft\Windows\Start Menu\Programs"),
        os.path.join(os.environ.get("ProgramData", r"C:\ProgramData"), r"Microsoft\Windows\Start Menu\Programs"),
        os.path.join(os.environ.get("USERPROFILE", ""), "Desktop"),
        r"C:\Users\Public\Desktop",
    ]
    bad_words = ("卸载", "uninstall", "readme", "help", "manual", "文档", "手册", "更新", "update", "repair", "诊断")
    items = []
    seen = set()
    for d in dirs:
        if not d or not os.path.isdir(d):
            continue
        for root, _subs, files in os.walk(d):
            for fn in files:
                if not fn.lower().endswith(".lnk"):
                    continue
                base = os.path.splitext(fn)[0].strip()
                bl = base.lower()
                if any(bw in bl for bw in bad_words):
                    continue
                full = os.path.join(root, fn)
                if bl not in seen:
                    seen.add(bl)
                    items.append((base, bl, full))
    _APP_INDEX_CACHE["ts"] = now
    _APP_INDEX_CACHE["items"] = items
    return items


def _find_installed_app(query):
    """Best-match an installed Windows app by Chinese/English name (space/hyphen-insensitive!)."""
    q = (query or "").strip().lower()
    # Strip generic suffixes like 客户端/软件/应用/程序
    q_clean = re.sub(r"(客户端|电脑版|桌面版|软件|应用|程序|app)$", "", q).strip()
    if not q_clean:
        q_clean = q
    q_compact = re.sub(r"[\s\-_]+", "", q_clean)

    alias_map = {
        "doubao": "豆包",
        "vscode": "visual studio code",
        "vs code": "visual studio code",
        "code": "visual studio code",
        "网易云": "网易云音乐",
        "cloudmusic": "网易云音乐",
        "wechat": "微信",
        "weixin": "微信",
        "wecom": "企业微信",
        "qqmusic": "qq音乐",
        "chrome": "google chrome",
        "edge": "microsoft edge",
        "ppt": "powerpoint",
    }
    candidates = [q_clean]
    if q_compact and q_compact != q_clean:
        candidates.append(q_compact)
    if q_clean in alias_map:
        candidates.append(alias_map[q_clean])
    if q_compact in alias_map:
        candidates.append(alias_map[q_compact])

    best = None  # (score, -len(name), name, path)
    for name, nl, path in _scan_installed_apps():
        nl_compact = re.sub(r"[\s\-_]+", "", nl)
        for c in candidates:
            if not c:
                continue
            cc = re.sub(r"[\s\-_]+", "", c)
            score = 0
            if nl == c or nl_compact == cc:
                score = 100
            elif nl.startswith(c) or (len(cc) >= 2 and nl_compact.startswith(cc)):
                score = 80
            elif c in nl or (len(cc) >= 3 and cc in nl_compact):
                score = 60
            elif len(nl_compact) >= 2 and nl_compact in cc:
                score = 45
            if score > 0:
                rank = (score, -len(nl_compact), name, path)
                if best is None or rank > best:
                    best = rank
    if best:
        return best[2], best[3]
    return None, None


def _find_window_by_title_keywords(keywords):
    """Find the largest visible or minimized top-level window matching any title keyword."""
    user32 = ctypes.windll.user32
    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    kws = [k.strip().lower() for k in keywords if k and k.strip()]
    if not kws:
        return None
    found = []

    def enum_cb(hwnd, _lparam):
        length = user32.GetWindowTextLengthW(hwnd)
        if length <= 0:
            return True
        buf = ctypes.create_unicode_buffer(length + 1)
        user32.GetWindowTextW(hwnd, buf, length + 1)
        title = buf.value.strip()
        tl = title.lower()
        for kw in kws:
            if tl == kw or (len(kw) >= 2 and kw in tl):
                rect = ctypes.wintypes.RECT()
                user32.GetWindowRect(hwnd, ctypes.byref(rect))
                w = max(0, rect.right - rect.left)
                h = max(0, rect.bottom - rect.top)
                vis = bool(user32.IsWindowVisible(hwnd))
                exact = (tl == kw)
                if w >= 120 and h >= 120 or user32.IsIconic(hwnd):
                    found.append((exact, vis, w * h, hwnd))
                break
        return True

    user32.EnumWindows(WNDENUMPROC(enum_cb), 0)
    if not found:
        return None
    found.sort(reverse=True)
    return found[0][3]


def _find_wechat_hwnd():
    """Find top-level visible or minimized WeChat (微信 / WeChat) window handle."""
    user32 = ctypes.windll.user32
    WNDENUMPROC = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    found = []

    def enum_cb(hwnd, _lparam):
        length = user32.GetWindowTextLengthW(hwnd)
        if length <= 0:
            return True
        buf = ctypes.create_unicode_buffer(length + 1)
        user32.GetWindowTextW(hwnd, buf, length + 1)
        title = buf.value.strip()
        if title in ("微信", "WeChat", "Weixin"):
            # Skip tiny hidden helper windows if a larger visible one exists
            rect = ctypes.wintypes.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rect))
            w = rect.right - rect.left
            h = rect.bottom - rect.top
            vis = bool(user32.IsWindowVisible(hwnd))
            found.append((vis, w * h, hwnd))
        return True

    user32.EnumWindows(WNDENUMPROC(enum_cb), 0)
    if not found:
        return None
    found.sort(reverse=True)
    return found[0][2]


def _bring_window_front(hwnd):
    """Force-restore and bring target window to absolute top of Z-order on Windows 10/11."""
    import time as _t
    user32 = ctypes.windll.user32
    SW_RESTORE = 9
    SW_SHOW = 5
    HWND_TOPMOST = -1
    HWND_NOTOPMOST = -2
    SWP_NOMOVE = 0x0002
    SWP_NOSIZE = 0x0001
    SWP_SHOWWINDOW = 0x0040
    if user32.IsIconic(hwnd):
        user32.ShowWindow(hwnd, SW_RESTORE)
    else:
        user32.ShowWindow(hwnd, SW_SHOW)
    # TOPMOST -> NOTOPMOST physically lifts WeChat above overlapping Chrome/Edge windows!
    user32.SetWindowPos(hwnd, ctypes.c_void_p(HWND_TOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)
    user32.SetWindowPos(hwnd, ctypes.c_void_p(HWND_NOTOPMOST), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)
    # Alt-key nudge bypasses Windows SetForegroundWindow focus lock cleanly
    user32.keybd_event(0x12, 0, 0, 0)
    user32.keybd_event(0x12, 0, 0x0002, 0)
    _t.sleep(0.05)
    user32.SetForegroundWindow(hwnd)
    user32.BringWindowToTop(hwnd)
    _t.sleep(0.28)


def _click_abs_screen_px(px, py):
    """Click at physical screen pixel coordinates (DPI-aware)."""
    import time as _t
    user32 = ctypes.windll.user32
    try:
        user32.SetProcessDPIAware()
    except Exception:
        pass
    sw = max(1, user32.GetSystemMetrics(0))
    sh = max(1, user32.GetSystemMetrics(1))
    abs_x = int(max(0.0, min(1.0, float(px) / float(sw))) * 65535)
    abs_y = int(max(0.0, min(1.0, float(py) / float(sh))) * 65535)
    MOUSEEVENTF_MOVE = 0x0001
    MOUSEEVENTF_LEFTDOWN = 0x0002
    MOUSEEVENTF_LEFTUP = 0x0004
    MOUSEEVENTF_ABSOLUTE = 0x8000
    user32.mouse_event(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
    _t.sleep(0.06)
    user32.mouse_event(MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
    _t.sleep(0.03)
    user32.mouse_event(MOUSEEVENTF_LEFTUP | MOUSEEVENTF_ABSOLUTE, abs_x, abs_y, 0, 0)
    _t.sleep(0.12)


def tool_wechat_send(contact="", message=""):
    """
    Bring WeChat desktop client to foreground, optionally search & open contact via Ctrl+F,
    paste message via Unicode clipboard, and press Enter to actually send!
    """
    import time as _t

    msg = (message or "").strip()
    if not msg:
        return "发送失败：消息内容为空。"

    hwnd = _find_wechat_hwnd()
    if not hwnd:
        # Try launching WeChat first
        _launch_first_existing([
            r"C:\Program Files\Tencent\Weixin\Weixin.exe",
            r"C:\Program Files\Tencent\WeChat\WeChat.exe",
            r"C:\Program Files (x86)\Tencent\WeChat\WeChat.exe",
            r"C:\ProgramData\Microsoft\Windows\Start Menu\Programs\微信\微信.lnk",
        ], "微信")
        for _ in range(10):
            _t.sleep(0.5)
            hwnd = _find_wechat_hwnd()
            if hwnd:
                break
    if not hwnd:
        return "未找到已登录的微信窗口，请先打开并登录电脑微信。"

    try:
        user32 = ctypes.windll.user32
        try:
            user32.SetProcessDPIAware()
        except Exception:
            pass
        _bring_window_front(hwnd)

        rect = ctypes.wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        wx, wy = rect.left, rect.top
        ww, wh = max(200, rect.right - rect.left), max(200, rect.bottom - rect.top)

        c_name = (contact or "").strip()
        if c_name:
            # Click inside WeChat top-left area first to ensure keyboard focus, then Ctrl+F -> paste contact -> Enter
            _click_abs_screen_px(wx + int(ww * 0.16), wy + int(wh * 0.06))
            _send_hotkey(0x11, 0x46)  # Ctrl+F
            _t.sleep(0.35)
            _send_hotkey(0x11, 0x41)  # Ctrl+A clear previous search text
            _t.sleep(0.08)
            _type_unicode_text(c_name, press_enter=False)
            _t.sleep(0.95)  # Wait for WeChat contact search list to populate
            _send_vk(0x0D, 1)  # Enter -> selects top matching contact & opens chat input box!
            _t.sleep(0.45)

        # Ensure cursor focus is inside the chat input box (bottom-right 62% width, 86% height of WeChat window)
        _click_abs_screen_px(wx + int(ww * 0.62), wy + int(wh * 0.86))
        _t.sleep(0.15)
        _type_unicode_text(msg, press_enter=True)
        _t.sleep(0.20)

        if c_name:
            return f"已在电脑微信中找到联系人「{c_name}」，并真正发送消息：「{msg}」"
        return f"已在当前微信聊天窗口真正发送消息：「{msg}」"
    except Exception as e:
        return f"微信自动发送失败：{e}"


def capture_wechat_window_crop(hwnd):
    """Capture ONLY the WeChat window rectangle (high-detail crop) and return (data_url, crop_w, crop_h, wx, wy, ww, wh)."""
    if ImageGrab is None:
        return None
    user32 = ctypes.windll.user32
    try:
        user32.SetProcessDPIAware()
    except Exception:
        pass
    rect = ctypes.wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    sw = max(1, user32.GetSystemMetrics(0))
    sh = max(1, user32.GetSystemMetrics(1))
    wx = max(0, rect.left)
    wy = max(0, rect.top)
    rx = min(sw, rect.right)
    ry = min(sh, rect.bottom)
    ww = max(100, rx - wx)
    wh = max(100, ry - wy)

    im = ImageGrab.grab(bbox=(wx, wy, rx, ry)).convert("RGB")
    im.thumbnail((960, 960))
    buf = io.BytesIO()
    im.save(buf, format="JPEG", quality=78)
    durl = "data:image/jpeg;base64," + base64.b64encode(buf.getvalue()).decode("ascii")
    return durl, im.size[0], im.size[1], wx, wy, ww, wh


def capture_wechat_region_crop(hwnd, rx0=0.55, ry0=0.0, rx1=1.0, ry1=0.18):
    """
    Capture a native 1:1 PNG sub-region of the WeChat window (no scaling blur!).
    Returns (data_url, img_w, img_h, x0, y0) where (x0, y0) is the screen top-left of the crop.
    """
    if ImageGrab is None:
        return None
    user32 = ctypes.windll.user32
    try:
        user32.SetProcessDPIAware()
    except Exception:
        pass
    rect = ctypes.wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    sw = max(1, user32.GetSystemMetrics(0))
    sh = max(1, user32.GetSystemMetrics(1))
    wx = max(0, rect.left)
    wy = max(0, rect.top)
    rx = min(sw, rect.right)
    ry = min(sh, rect.bottom)
    ww = max(100, rx - wx)
    wh = max(100, ry - wy)

    x0 = max(0, wx + int(ww * rx0))
    y0 = max(0, wy + int(wh * ry0))
    x1 = min(sw, wx + int(ww * rx1))
    y1 = min(sh, wy + int(wh * ry1))
    if x1 - x0 < 40 or y1 - y0 < 40:
        return None

    im = ImageGrab.grab(bbox=(x0, y0, x1, y1)).convert("RGB")
    buf = io.BytesIO()
    im.save(buf, format="PNG")
    durl = "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode("ascii")
    return durl, im.size[0], im.size[1], x0, y0


def tool_wechat_call(contact="", call_type="video", vision_locator_fn=None):
    """
    Bring WeChat 4.0 (Weixin.exe) to foreground above all windows, search & open contact,
    locate the top-right combined Call button (📞📹) via native 1:1 vision, click it to open
    the dropdown menu, locate the exact 「视频通话」/「语音通话」 menu item, and click it!
    Also falls back seamlessly if older WeChat 3.x shows direct buttons.
    """
    import time as _t

    ctype = "voice" if str(call_type).lower() == "voice" else "video"
    label = "语音通话" if ctype == "voice" else "视频通话"

    hwnd = _find_wechat_hwnd()
    if not hwnd:
        _launch_first_existing([
            r"C:\Program Files\Tencent\Weixin\Weixin.exe",
            r"C:\Program Files\Tencent\WeChat\WeChat.exe",
            r"C:\Program Files (x86)\Tencent\WeChat\WeChat.exe",
            r"C:\ProgramData\Microsoft\Windows\Start Menu\Programs\微信\微信.lnk",
        ], "微信")
        for _ in range(10):
            _t.sleep(0.5)
            hwnd = _find_wechat_hwnd()
            if hwnd:
                break
    if not hwnd:
        return f"未找到已登录的微信窗口，无法发起{label}，请先打开并登录电脑微信。"

    if vision_locator_fn is None:
        return f"视觉定位模块未启用，无法自动点击微信{label}按钮。"

    try:
        user32 = ctypes.windll.user32
        try:
            user32.SetProcessDPIAware()
        except Exception:
            pass
        _bring_window_front(hwnd)

        rect = ctypes.wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        wx, wy = max(0, rect.left), max(0, rect.top)
        ww = max(200, rect.right - wx)
        wh = max(200, rect.bottom - wy)

        c_name = (contact or "").strip()
        if c_name:
            _click_abs_screen_px(wx + int(ww * 0.16), wy + int(wh * 0.06))
            _send_hotkey(0x11, 0x46)  # Ctrl+F
            _t.sleep(0.35)
            _send_hotkey(0x11, 0x41)  # Ctrl+A
            _t.sleep(0.08)
            _type_unicode_text(c_name, press_enter=False)
            _t.sleep(0.95)
            _send_vk(0x0D, 1)  # Enter -> open contact chat!
            _t.sleep(0.65)

        who = f"「{c_name}」" if c_name else "当前联系人"

        # Step 1: Capture WeChat 4.0 top-right header strip (native 1:1 PNG, zero blur)
        _bring_window_front(hwnd)
        reg1 = capture_wechat_region_crop(hwnd, 0.56, 0.0, 1.0, 0.17)
        if not reg1:
            return f"无法截取微信右上角区域来定位{label}按钮。"
        durl1, w1, h1, x0_1, y0_1 = reg1

        loc1 = vision_locator_fn(
            durl1, w1, h1,
            "电脑微信 4.0 聊天窗口右上角标题栏的【通话按钮（电话听筒带小摄像机组合图标，位于三个点“...”左侧、聊天气泡右侧）】"
        )
        if loc1 and loc1[0] is not None and loc1[1] is not None:
            px1 = x0_1 + int(loc1[0])
            py1 = y0_1 + int(loc1[1])
            print(f"[WECHAT-CALL] Step 1 Call icon at strip=({loc1[0]},{loc1[1]})/{w1}x{h1} -> screen=({px1},{py1})")
            # Re-lift WeChat right before click so nothing overlaps the button during the API call!
            _bring_window_front(hwnd)
            _click_abs_screen_px(px1, py1)
            _t.sleep(0.45)

            # Step 2: Capture the popup dropdown menu (语音通话 / 视频通话) and click the exact option!
            reg2 = capture_wechat_region_crop(hwnd, 0.52, 0.0, 1.0, 0.40)
            if reg2:
                durl2, w2, h2, x0_2, y0_2 = reg2
                loc2 = vision_locator_fn(
                    durl2, w2, h2,
                    f"刚刚弹出的微信通话下拉菜单中，文字为【{label}】的这一行选项中心"
                )
                if loc2 and loc2[0] is not None and loc2[1] is not None:
                    px2 = x0_2 + int(loc2[0])
                    py2 = y0_2 + int(loc2[1])
                    print(f"[WECHAT-CALL] Step 2 menu [{label}] at strip=({loc2[0]},{loc2[1]})/{w2}x{h2} -> screen=({px2},{py2})")
                    _click_abs_screen_px(px2, py2)
                    _t.sleep(0.35)
                    return f"已在电脑微信中打开{who}的聊天界面，点击右上角通话按钮并选择了【{label}】，正在呼叫中！"

            # If popup wasn't detected (e.g. a direct-call button on older WeChat), report clearly
            return f"已在电脑微信中打开{who}的聊天界面并点击了右上角通话图标，但未检测到【{label}】下拉菜单项，请确认该窗口为单人聊天页面。"

        # Fallback for older WeChat 3.x where video/voice buttons live on the bottom chat toolbar
        crop = capture_wechat_window_crop(hwnd)
        if crop:
            durl, cw, ch, cwx, cwy, cww, cwh = crop
            icon_desc = (
                "聊天输入框上方工具栏右侧的【视频通话（摄像机图标）】按钮"
                if ctype == "video"
                else "聊天输入框上方工具栏右侧的【语音通话（电话听筒图标）】按钮"
            )
            loc = vision_locator_fn(durl, cw, ch, icon_desc)
            if loc and loc[0] is not None and loc[1] is not None:
                px = cwx + int((float(loc[0]) / float(cw)) * cww)
                py = cwy + int((float(loc[1]) / float(ch)) * cwh)
                print(f"[WECHAT-CALL] Fallback 3.x {label} at screen=({px},{py})")
                _bring_window_front(hwnd)
                _click_abs_screen_px(px, py)
                _t.sleep(0.35)
                return f"已在电脑微信中打开{who}的聊天界面，并已点击【{label}】按钮发起通话！"

        return f"已打开{who}的微信聊天窗口，但未在界面上识别到{label}图标（请确认已进入单人聊天页面）。"
    except Exception as e:
        return f"发起微信{label}失败：{e}"


def _open_url_with_browser(url, browser="default"):
    b = (browser or "default").strip().lower()
    if b == "edge":
        edge = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
        if os.path.exists(edge):
            subprocess.Popen([edge, url])
            return "微软 Edge 浏览器"
    elif b == "chrome":
        chrome = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
        if os.path.exists(chrome):
            subprocess.Popen([chrome, url])
            return "Chrome 浏览器"
    os.startfile(url)
    return "电脑默认浏览器"


def tool_control_pc(action, target="", x=None, y=None, browser="default", press_enter=False):
    try:
        if action == "type_text":
            import time as _t
            txt = str(target or "")
            if not txt:
                return "输入失败：target 文本为空。"
            _type_unicode_text(txt, press_enter=bool(press_enter))
            if not press_enter:
                _t.sleep(0.6)  # Let search dropdown results render before next screenshot
            return f"已在当前焦点输入框输入文字「{txt}」" + ("并按下回车发送/确认。" if press_enter else "（已等待候选项加载）。")
        if action == "open_url":
            import time as _t
            url = (target or "").strip()
            if not url:
                return "缺少要打开的网址。"
            if not (url.startswith("http://") or url.startswith("https://")):
                url = "https://" + url
            bname = _open_url_with_browser(url, browser=browser)
            is_heavy = any(d in url.lower() for d in ("taobao.com", "tmall.com", "jd.com", "bilibili.com", "douyin.com", "pinduoduo"))
            _t.sleep(3.0 if is_heavy else 2.0)
            return f"已在{bname}打开网址 {url}（页面已等待加载完毕，可直接截屏查看完整商品/页面内容）。"
        if action in ("click", "double_click", "right_click"):
            import time as _t
            if x is None or y is None:
                return "点击失败：缺少 x 或 y 坐标，请先调用 capture_pc_screen 截屏确认位置。"
            _mouse_click_scaled(x, y, mode=action)
            _t.sleep(1.4)
            verb = {"click": "单击", "double_click": "双击", "right_click": "右键点击"}[action]
            return f"已在电脑屏幕上{verb}位置 ({int(x)}, {int(y)})（已等待新页面/弹窗响应）。"
        if action == "scroll":
            action = "scroll_up" if str(target or "").strip().lower() in ("up", "上", "向上") else "scroll_down"
        if action == "scroll_down":
            import time as _t
            ctypes.windll.user32.mouse_event(0x0800, 0, 0, -560, 0)
            _t.sleep(0.45)
            return "已将电脑当前页面向下滚动。"
        if action == "scroll_up":
            import time as _t
            ctypes.windll.user32.mouse_event(0x0800, 0, 0, 560, 0)
            _t.sleep(0.45)
            return "已将电脑当前页面向上滚动。"
        if action in ("key_press", "press_key"):
            import time as _t
            k = (target or "").strip().lower().replace("-", "+")
            vk_map = {
                "space": (0x20, "空格键(播放/暂停)"),
                "f": (0x46, "F键(全屏切换)"),
                "esc": (0x1B, "ESC键"),
                "enter": (0x0D, "回车键"),
                "tab": (0x09, "Tab键"),
                "left": (0x25, "左方向键(快退)"),
                "right": (0x27, "右方向键(快进)"),
                "up": (0x26, "上方向键"),
                "down": (0x28, "下方向键"),
                "home": (0x24, "Home键(回到顶部)"),
                "end": (0x23, "End键(到底部)"),
                "page_down": (0x22, "PageDown键"),
                "pagedown": (0x22, "PageDown键"),
                "page_up": (0x21, "PageUp键"),
                "pageup": (0x21, "PageUp键"),
                "backspace": (0x08, "退格删除键"),
                "refresh": (0x74, "F5 刷新"),
                "f5": (0x74, "F5 刷新"),
                "browser_back": (0xA6, "浏览器返回上一页"),
            }
            if k in ("close_tab", "ctrl_w", "ctrl+w"):
                _send_hotkey(0x11, 0x57)  # Ctrl+W
                _t.sleep(0.6)
                return "已关闭当前浏览器标签页（回到上一标签页）。"
            if k in ("ctrl_tab", "ctrl+tab"):
                _send_hotkey(0x11, 0x09)  # Ctrl+Tab
                _t.sleep(0.4)
                return "已切换到下一个浏览器标签页。"
            if k in ("ctrl_f", "ctrl+f"):
                _send_hotkey(0x11, 0x46)  # Ctrl+F
                return "已按下 Ctrl+F 打开搜索框。"
            if k in ("ctrl_a", "ctrl+a"):
                _send_hotkey(0x11, 0x41)  # Ctrl+A
                return "已按下 Ctrl+A 全选内容。"
            if k in ("ctrl_l", "ctrl+l"):
                _send_hotkey(0x11, 0x4C)  # Ctrl+L
                return "已聚焦浏览器地址栏。"
            if k in ("alt_left", "alt+left"):
                _send_hotkey(0x12, 0x25)  # Alt+Left
                _t.sleep(0.5)
                return "已执行浏览器后退。"
            if k in vk_map:
                _send_vk(vk_map[k][0], 1)
                _t.sleep(0.35)
                return f"已按下 {vk_map[k][1]}。"
            return f"暂不支持按键: {target}"
        if action == "close_window":
            _send_hotkey(0x12, 0x73)  # Alt+F4
            return "已关闭当前活动窗口。"
        if action == "close_app":
            t = (target or "").strip().lower()
            kill_map = {
                "browser": (["chrome.exe", "msedge.exe"], "浏览器"),
                "浏览器": (["chrome.exe", "msedge.exe"], "浏览器"),
                "chrome": (["chrome.exe"], "Chrome 浏览器"),
                "谷歌浏览器": (["chrome.exe"], "Chrome 浏览器"),
                "edge": (["msedge.exe"], "Edge 浏览器"),
                "微软浏览器": (["msedge.exe"], "Edge 浏览器"),
                "notepad": (["notepad.exe"], "记事本"),
                "记事本": (["notepad.exe"], "记事本"),
                "calc": (["CalculatorApp.exe", "calc.exe"], "计算器"),
                "计算器": (["CalculatorApp.exe", "calc.exe"], "计算器"),
                "qqmusic": (["QQMusic.exe"], "QQ音乐"),
                "qq音乐": (["QQMusic.exe"], "QQ音乐"),
                "wechat": (["Weixin.exe", "WeChat.exe"], "微信"),
                "微信": (["Weixin.exe", "WeChat.exe"], "微信"),
                "qq": (["QQ.exe"], "QQ"),
            }
            if t in kill_map:
                exes, label = kill_map[t]
                closed = False
                for exe in exes:
                    r = subprocess.run(["taskkill", "/IM", exe, "/T", "/F"], capture_output=True)
                    if r.returncode == 0:
                        closed = True
                return f"已关闭电脑上的{label}。" if closed else f"{label}当前未运行，无需关闭。"
            _send_hotkey(0x12, 0x73)
            return f"已发送关闭窗口指令（目标：{target}）。"
        if action == "search_bilibili":
            import time as _t
            kw = (target or "").strip()
            if not kw:
                os.startfile("https://www.bilibili.com")
                _t.sleep(2.2)
                return "已在电脑浏览器打开B站首页（页面已等待加载完毕）。"
            url = "https://search.bilibili.com/all?keyword=" + urllib.parse.quote(kw)
            os.startfile(url)
            _t.sleep(2.5)
            return f"已在电脑浏览器打开B站搜索「{kw}」（已等待页面加载完成，如需点击第一个视频可直接调用 capture_pc_screen 定位并点击）。"
        if action == "volume_up":
            _send_vk(0xAF, 5)
            return "已将电脑音量调大。"
        if action == "volume_down":
            _send_vk(0xAE, 5)
            return "已将电脑音量调小。"
        if action == "volume_mute":
            _send_vk(0xAD, 1)
            return "已切换电脑静音状态。"
        if action == "media_play_pause":
            _send_vk(0xB3, 1)
            return "已发送媒体播放/暂停指令。"
        if action == "media_next":
            _send_vk(0xB0, 1)
            return "已切换到下一首媒体。"
        if action == "media_prev":
            _send_vk(0xB1, 1)
            return "已切换到上一首媒体。"
        if action == "open_app":
            t = (target or "").strip().lower()
            want_web = any(k in t for k in ("网页", "官网", "网站", "url", "http"))

            # 1. Exact built-in system apps (notepad/calc/explorer)
            app_map = {
                "notepad": (["notepad.exe"], "记事本"),
                "记事本": (["notepad.exe"], "记事本"),
                "calc": (["calc.exe"], "计算器"),
                "计算器": (["calc.exe"], "计算器"),
                "explorer": (["explorer.exe"], "文件管理器"),
                "文件管理器": (["explorer.exe"], "文件管理器"),
            }
            if t in app_map:
                subprocess.Popen(app_map[t][0])
                return f"已在电脑上打开{app_map[t][1]}。"

            # 2. If user didn't specifically ask for a website/web-version, check ALL installed Windows apps FIRST!
            if not want_web:
                desktop_apps = [
                    (("wechat", "weixin", "微信"), "微信", [
                        r"C:\Program Files\Tencent\Weixin\Weixin.exe",
                        r"C:\Program Files\Tencent\WeChat\WeChat.exe",
                        r"C:\Program Files (x86)\Tencent\WeChat\WeChat.exe",
                        r"C:\ProgramData\Microsoft\Windows\Start Menu\Programs\微信\微信.lnk",
                    ]),
                    (("wecom", "wxwork", "企业微信"), "企业微信", [
                        r"C:\ProgramData\Microsoft\Windows\Start Menu\Programs\企业微信\企业微信.lnk",
                    ]),
                    (("qq",), "QQ", [
                        r"C:\ProgramData\Microsoft\Windows\Start Menu\Programs\腾讯软件\QQ\QQ.lnk",
                        r"C:\Program Files\Tencent\QQNT\QQ.exe",
                    ]),
                    (("qqmusic", "qq音乐"), "QQ音乐", [
                        r"C:\ProgramData\Microsoft\Windows\Start Menu\Programs\腾讯软件\QQ音乐\QQ音乐.lnk",
                    ]),
                    (("chrome", "谷歌浏览器"), "Chrome 浏览器", [
                        r"C:\Program Files\Google\Chrome\Application\chrome.exe",
                    ]),
                    (("edge", "微软浏览器"), "Edge 浏览器", [
                        r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
                    ]),
                ]
                for aliases, label, paths in desktop_apps:
                    if t in aliases:
                        # If the desktop app is already open (e.g., QQ/WeChat behind browser), lift it to top!
                        existing_hwnd = _find_window_by_title_keywords(list(aliases) + [label])
                        if existing_hwnd:
                            _bring_window_front(existing_hwnd)
                            return f"已将电脑上已运行的「{label}」窗口置顶切换到最前面。"
                        res = _launch_first_existing(paths, label)
                        if res:
                            return res

                # Dynamic auto-discovery across all 400+ installed Start Menu & Desktop apps (豆包/MATLAB/Keil/VS Code/WPS/etc.)
                app_name, app_lnk = _find_installed_app(target)
                if app_lnk:
                    import time as _t
                    existing_hwnd = _find_window_by_title_keywords([app_name, target])
                    if existing_hwnd:
                        _bring_window_front(existing_hwnd)
                        return f"已将电脑上已运行的「{app_name}」窗口置顶切换到最前面。"
                    os.startfile(app_lnk)
                    _t.sleep(1.8)
                    hwnd_after = _find_window_by_title_keywords([app_name, target])
                    if hwnd_after:
                        _bring_window_front(hwnd_after)
                    return f"已在电脑上启动客户端软件「{app_name}」。"

            # 3. Built-in campus & daily websites
            url_map = {
                "学习通": ("https://i.chaoxing.com", "超星学习通官网"),
                "学习通官网": ("https://i.chaoxing.com", "超星学习通官网"),
                "超星学习通": ("https://i.chaoxing.com", "超星学习通官网"),
                "超星": ("https://i.chaoxing.com", "超星学习通官网"),
                "chaoxing": ("https://i.chaoxing.com", "超星学习通官网"),
                "xuexitong": ("https://i.chaoxing.com", "超星学习通官网"),
                "雨课堂": ("https://www.yuketang.cn", "雨课堂官网"),
                "雨课堂官网": ("https://www.yuketang.cn", "雨课堂官网"),
                "中国大学mooc": ("https://www.icourse163.org", "中国大学MOOC"),
                "慕课": ("https://www.icourse163.org", "中国大学MOOC"),
                "知网": ("https://www.cnki.net", "中国知网"),
                "知网官网": ("https://www.cnki.net", "中国知网"),
                "csdn": ("https://www.csdn.net", "CSDN"),
                "deepseek": ("https://chat.deepseek.com", "DeepSeek 官网"),
                "千问": ("https://tongyi.aliyun.com", "通义千问官网"),
                "qq邮箱": ("https://mail.qq.com", "QQ 邮箱"),
                "网易邮箱": ("https://mail.163.com", "网易 163 邮箱"),
                "淘宝": ("https://www.taobao.com", "淘宝"),
                "京东": ("https://www.jd.com", "京东"),
                "小红书": ("https://www.xiaohongshu.com", "小红书"),
                "微雪": ("https://www.waveshare.net/wiki/ESP32-P4-WIFI6-DEV-KIT", "微雪 ESP32-P4 资料页"),
                "bilibili": ("https://www.bilibili.com", "B站"),
                "b站": ("https://www.bilibili.com", "B站"),
                "哔哩哔哩": ("https://www.bilibili.com", "B站"),
                "douyin": ("https://www.douyin.com", "抖音网页版"),
                "抖音": ("https://www.douyin.com", "抖音网页版"),
                "zhihu": ("https://www.zhihu.com", "知乎"),
                "知乎": ("https://www.zhihu.com", "知乎"),
                "baidu": ("https://www.baidu.com", "百度"),
                "百度": ("https://www.baidu.com", "百度"),
                "github": ("https://github.com", "GitHub"),
                "music163": ("https://music.163.com", "网易云音乐"),
                "网易云": ("https://music.163.com", "网易云音乐"),
                "网易云音乐": ("https://music.163.com", "网易云音乐"),
                "browser": ("http://127.0.0.1:8765", "小P控制台网页"),
            }
            if t in url_map:
                import time as _t
                bname = _open_url_with_browser(url_map[t][0], browser=browser)
                _t.sleep(2.0)
                return f"已在{bname}打开{url_map[t][1]}（{url_map[t][0]}）。"
            # Fuzzy fallback: if target looks like a website name (e.g. "某某官网"), search & open directly!
            if target and (target.startswith("http://") or target.startswith("https://") or "." in target):
                url = target if target.startswith("http") else ("https://" + target)
                bname = _open_url_with_browser(url, browser=browser)
                return f"已在{bname}打开 {url}。"
            if any(k in t for k in ("官网", "网站", "网页", "平台", "教务", "百科", "商城", "登录")):
                search_url = "https://cn.bing.com/search?q=" + urllib.parse.quote(target)
                bname = _open_url_with_browser(search_url, browser=browser)
                return f"未预设该站点直达地址，已在{bname}为你打开「{target}」的搜索结果页，你也可以先用 web_search 获取精确官网链接再用 open_url 直达。"
            return f"安全白名单暂未包含应用「{target}」（若是网站，请直接用 open_url 传入网址，或先 web_search 查官网链接再 open_url 打开）。"
        return f"不支持的电脑指令: {action}"
    except Exception as e:
        return f"控制电脑失败: {e}"


def tool_capture_pc_screen(save_capture_fn):
    if ImageGrab is None:
        return None, "", "Pillow ImageGrab 不可用，无法截屏。"
    try:
        try:
            ctypes.windll.user32.SetProcessDPIAware()
        except Exception:
            pass
        im = ImageGrab.grab().convert("RGB")
        im.thumbnail((1280, 800))
        LAST_SCREEN_SIZE[0], LAST_SCREEN_SIZE[1] = im.size[0], im.size[1]
        buf = io.BytesIO()
        im.save(buf, format="JPEG", quality=78)
        jpg = buf.getvalue()
        fname = save_capture_fn(jpg)
        data_url = "data:image/jpeg;base64," + base64.b64encode(jpg).decode("ascii")
        return (
            data_url,
            fname,
            f"已截取当前电脑屏幕画面，图片尺寸 {im.size[0]}x{im.size[1]} 像素（左上角 0,0，右下角 {im.size[0]},{im.size[1]}）。"
            f"如果用户想点击图中的某个搜索框/视频/按钮/链接，请根据图中目标中心像素坐标调用 control_pc(action='click', x=横坐标, y=纵坐标) 完成点击。",
        )
    except Exception as e:
        return None, "", f"电脑截屏失败: {e}"
