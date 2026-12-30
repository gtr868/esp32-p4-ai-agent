#!/usr/bin/env python3
"""
小P (P4-Jarvis) 电脑专属 AI Agent 中转网关 + 极速唤醒 + 音乐点歌台
架构: ESP32-P4 开发板 <---> 电脑局域网网关 (本程序 :8765) <---> DeepSeek V4.1-Flash (1214, high) / 千问语音识别

核心能力:
  1. DeepSeek V4.1-Flash (deepseek-flash, reasoning_effort=high) 原生识图 + 工具调用 + 多轮记忆
  2. 极速语音唤醒优化:
     - 离线本地 zh-CN 唤醒词快筛 (~100ms) + 0ms 预缓存问候语音 ("我在呢，请说！")
     - 喊 "你好，小P" 后自动开启 18 秒免唤醒连续对话窗口
     - 常驻热启动 Windows TTS (~15-50ms，比冷启动快 40 倍！)
     - HTTPS Keep-Alive 长连接池，免重复 TLS 握手
  3. AI Agent 工具集: 听歌点歌(电脑音响/开发板8Ω喇叭/网易云在线搜歌)、查天气、联网搜资料、控电脑、看电脑屏、控板子拍照/亮度
"""

import base64
import mimetypes
import subprocess
import datetime
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import re
import socket
import ssl
import struct
import threading
import sys
import webbrowser
import time
import urllib.parse

import music_engine as me
import speech_worker as sw
import tools_agent as ta
import android_agent as aa
import local_stt as lstt
import muse_bridge as mb
import proactive_os as pos
import demo_board

DEMO_MODE = False

# Force IPv4 DNS resolution (eliminates Windows IPv6 stall)
_ORIG_GETADDRINFO = socket.getaddrinfo


def _ipv4_getaddrinfo(host, port, family=0, type=0, proto=0, flags=0):
    try:
        res = _ORIG_GETADDRINFO(host, port, socket.AF_INET, type, proto, flags)
        if res:
            return res
    except OSError:
        pass
    return _ORIG_GETADDRINFO(host, port, family, type, proto, flags)


socket.getaddrinfo = _ipv4_getaddrinfo

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
PLAYER_OWNER = ""
PLAYER_EXPIRES = 0.0
CONFIG_PATH = os.path.join(BASE_DIR, "config.json")
CAPTURE_DIR = os.path.join(BASE_DIR, "captures")
INDEX_HTML_PATH = os.path.join(BASE_DIR, "index.html")
PORT = int(os.environ.get("JARVIS_GW_PORT", "8765"))

os.makedirs(CAPTURE_DIR, exist_ok=True)

STATE_LOCK = threading.Lock()
HISTORY = []  # [{id, ts, source, role, text, image_file, model, latency_ms, tools}]
NEXT_MSG_ID = 1
WAKE_ACTIVE_UNTIL = 0.0  # Continuous conversation window after "你好，小P"

# Persistent HTTP/HTTPS Keep-Alive pool to cut repeated TLS handshakes
_POOL_LOCK = threading.Lock()
_CONN_POOL = {}  # (scheme, host, port) -> [threading.Lock, conn_or_None]
_SSL_CTX = ssl.create_default_context()

DEFAULT_CONFIG = {
    "cloud_chat_url": "https://api.deepseek.com/chat/completions",
    "cloud_model": "deepseek-flash",
    "reasoning_effort": "high",
    "cloud_api_key": "",
    "stt_chat_url": "https://cn-beijing.maas.qianwenaiapi.com/compatible-mode/v1/chat/completions",
    "cloud_stt_model": "qwen3-omni-flash",
    "stt_api_key": "",
    "board_ip": "172.20.10.2",
    "system_prompt": (
        "你是运行在 ESP32-P4 开发板上的多模态桌面 AI 管家「小P (P4-Jarvis)」，"
        "具备听歌点歌、联网查天气、联网搜资料、控制电脑、看电脑屏幕和遥控摄像头拍照能力。"
        "思考请简洁迅速，最终请用自然、亲切、口语化的1到2句简短中文回复，不要使用 Markdown 符号。"
    ),
    "memory_turns": 6,
    "tts_enabled": True,
    "tts_rate": 2,
    "enable_thinking": False,
    "max_tokens": 2048,
    "agent_tools_enabled": True,
    "wake_word_filter": True,
    "wake_words": "你好小P,你好小p,小P,小p,小皮,小批,小痞,小屁,贾维斯,jarvis",
    "wake_greeting": "我在呢，请说！",
    "control_target": "auto",
    "local_stt_enabled": True,
    "engine_mode": "xiaop",
    "muse_sdk_token": "",
    "muse_vm_id": "",
}


def load_config():
    cfg = dict(DEFAULT_CONFIG)
    if os.path.exists(CONFIG_PATH):
        try:
            with open(CONFIG_PATH, "r", encoding="utf-8") as f:
                saved = json.load(f)
            if isinstance(saved, dict):
                cfg.update(saved)
        except Exception as e:
            print("[WARN] Failed to load config.json:", e)
    # Remove deprecated MQTT keys if present
    for old_k in ("mqtt_enabled", "mqtt_host", "mqtt_port", "mqtt_user", "mqtt_pass", "mqtt_topic_prefix"):
        cfg.pop(old_k, None)
    return cfg


def save_config(cfg):
    with open(CONFIG_PATH, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False, indent=2)


CONFIG = load_config()


def _is_good_lan_ip(ip):
    if not ip or ip.startswith("127.") or ip.startswith("169.254.") or ip.startswith("198.18.") or ip.startswith("198.19."):
        return False
    return True


def detect_lan_ip(target_ip="172.20.10.2"):
    # 1. Best: route directly to the ESP32-P4 board IP (ignores Clash/VPN 198.18.x.x TUN!)
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(0.5)
        s.connect((target_ip, 80))
        ip = s.getsockname()[0]
        s.close()
        if _is_good_lan_ip(ip):
            return ip
    except Exception:
        pass
    # 2. Scan local host IPv4 addresses preferring same /24 subnet as board_ip, then private LAN ranges
    try:
        board_prefix = ".".join((target_ip or "").split(".")[:3]) + "."
        candidates = []
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if _is_good_lan_ip(ip) and ip not in candidates:
                candidates.append(ip)
        for ip in candidates:
            if board_prefix and ip.startswith(board_prefix):
                return ip
        for prefix in ("172.20.", "192.168.", "10.", "172."):
            for ip in candidates:
                if ip.startswith(prefix):
                    return ip
        if candidates:
            return candidates[0]
    except Exception:
        pass
    return "127.0.0.1"


def save_capture_bytes(jpg_bytes):
    if not jpg_bytes or len(jpg_bytes) < 64:
        return ""
    name = datetime.datetime.now().strftime("cam_%Y%m%d_%H%M%S_%f")[:23] + ".jpg"
    path = os.path.join(CAPTURE_DIR, name)
    with open(path, "wb") as f:
        f.write(jpg_bytes)
    files = sorted([fn for fn in os.listdir(CAPTURE_DIR) if fn.endswith(".jpg")], reverse=True)
    for old in files[40:]:
        try:
            os.remove(os.path.join(CAPTURE_DIR, old))
        except OSError:
            pass
    return name


def append_history(source, role, text, image_file="", model="", latency_ms=0, tools_used=None):
    global NEXT_MSG_ID
    with STATE_LOCK:
        item = {
            "id": NEXT_MSG_ID,
            "ts": datetime.datetime.now().strftime("%H:%M:%S"),
            "source": source,
            "role": role,
            "text": text,
            "image_file": image_file,
            "model": model,
            "latency_ms": int(latency_ms),
            "tools": list(tools_used or []),
        }
        NEXT_MSG_ID += 1
        HISTORY.append(item)
        if len(HISTORY) > 80:
            del HISTORY[:-80]
        return item


def clean_text_for_tts(text):
    t = re.sub(r"[#*`_~>\[\]\(\)]", "", text or "")
    t = re.sub(r"\s+", " ", t).strip()
    return t[:220]


def synthesize_windows_wav(text, rate=2):
    clean = clean_text_for_tts(text)
    if not clean:
        return b""
    return sw.get_speech_worker().tts_wav(clean, rate=rate)


def _fast_http_request(url, method="GET", headers=None, body=None, timeout=35, keep_alive=True, retry=True):
    """Direct http.client request with Keep-Alive pooling (zero Windows proxy stall + zero repeated TLS!)."""
    u = urllib.parse.urlparse(url)
    is_https = (u.scheme == "https")
    host = u.hostname
    port = u.port or (443 if is_https else 80)
    path = u.path or "/"
    if u.query:
        path += "?" + u.query

    req_headers = dict(headers or {})
    if keep_alive:
        req_headers.setdefault("Connection", "keep-alive")
    else:
        req_headers["Connection"] = "close"

    key = (u.scheme, host, port)
    if not keep_alive:
        conn = (
            http.client.HTTPSConnection(host, port, timeout=timeout, context=_SSL_CTX)
            if is_https
            else http.client.HTTPConnection(host, port, timeout=timeout)
        )
        try:
            conn.request(method, path, body=body, headers=req_headers)
            resp = conn.getresponse()
            return resp.status, resp.getheader("Content-Type", ""), resp.read()
        finally:
            conn.close()

    with _POOL_LOCK:
        entry = _CONN_POOL.get(key)
        if entry is None:
            entry = [threading.Lock(), None]
            _CONN_POOL[key] = entry

    lock = entry[0]
    with lock:
        for attempt in range(2):
            conn = entry[1]
            if conn is None:
                conn = (
                    http.client.HTTPSConnection(host, port, timeout=timeout, context=_SSL_CTX)
                    if is_https
                    else http.client.HTTPConnection(host, port, timeout=timeout)
                )
                entry[1] = conn
            else:
                conn.timeout = timeout
                if conn.sock:
                    conn.sock.settimeout(timeout)
            try:
                conn.request(method, path, body=body, headers=req_headers)
                resp = conn.getresponse()
                raw = resp.read()
                if resp.will_close:
                    try:
                        conn.close()
                    except Exception:
                        pass
                    entry[1] = None
                return resp.status, resp.getheader("Content-Type", ""), raw
            except Exception:
                try:
                    conn.close()
                except Exception:
                    pass
                entry[1] = None
                if not retry or attempt == 1:
                    raise


def board_request(path, method="GET", json_body=None, raw_body=None, content_type=None, timeout=6, keep_alive=False):
    if DEMO_MODE:
        return demo_board.get_demo_board().handle_request(
            path, method=method, json_body=json_body, raw_body=raw_body
        )
    with STATE_LOCK:
        board_ip = CONFIG.get("board_ip", "172.20.10.2").strip()
    url = f"http://{board_ip}{path}"
    headers = {}
    if raw_body is not None:
        data = raw_body
        headers["Content-Type"] = content_type or "application/octet-stream"
    elif json_body is not None:
        data = json.dumps(json_body, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json"
    else:
        data = None
    return _fast_http_request(url, method=method, headers=headers, body=data, timeout=timeout,
                              keep_alive=keep_alive, retry=method == "GET")


def push_wav_to_board(wav_bytes):
    # ESP32-P4 /api/audio/play_wav accepts up to 960KB (~29s @ 16kHz 16-bit mono)
    max_bytes = 920 * 1024
    if len(wav_bytes) > max_bytes and wav_bytes[:4] == b"RIFF" and wav_bytes[8:12] == b"WAVE":
        data_pos = wav_bytes.find(b"data")
        if data_pos != -1 and data_pos + 8 < len(wav_bytes):
            header = bytearray(wav_bytes[:data_pos + 8])
            pcm_max = (max_bytes - len(header)) & ~1
            pcm = wav_bytes[data_pos + 8:data_pos + 8 + pcm_max]
            header[4:8] = (len(header) - 8 + len(pcm)).to_bytes(4, "little")
            header[data_pos + 4:data_pos + 8] = len(pcm).to_bytes(4, "little")
            wav_bytes = bytes(header) + pcm
    try:
        st, _, resp = board_request(
            "/api/audio/play_wav",
            method="POST",
            raw_body=wav_bytes,
            content_type="audio/wav",
            timeout=10,
        )
        return (200 <= st < 300), f"HTTP {st}"
    except Exception as e:
        return False, str(e)


def call_cloud_chat(payload_obj, url, key, timeout=45):
    url = (url or "").strip()
    key = (key or "").strip()
    if not url:
        return 400, {"error": {"message": "电脑网关尚未配置云端 API 地址，请在 http://127.0.0.1:8765 配置"}}
    if not key and url.startswith("https://"):
        return 400, {"error": {"message": "电脑网关尚未配置云端 API Key，请在 http://127.0.0.1:8765 填写并保存"}}

    headers = {"Content-Type": "application/json"}
    # Only send Authorization header to remote cloud endpoints (local Ollama does not need it)
    if key and not ("127.0.0.1:11434" in url or "localhost:11434" in url):
        headers["Authorization"] = f"Bearer {key}"

    data = json.dumps(payload_obj, ensure_ascii=False).encode("utf-8")
    try:
        status, _, raw_bytes = _fast_http_request(url, method="POST", headers=headers, body=data, timeout=timeout, keep_alive=True)
        raw = raw_bytes.decode("utf-8", "replace")
        try:
            return status, json.loads(raw)
        except Exception:
            return status, {"error": {"message": raw[:300]}}
    except Exception as e:
        return 502, {"error": {"message": f"电脑网关访问云端失败: {e}"}}


DSML_TAG = r"[｜|]+DSML[｜|]+"


def parse_dsml_tool_calls(text):
    """
    Fallback parser for DeepSeek V4.1-Flash when it emits raw <｜｜DSML｜｜ calls> XML
    into message.content instead of OpenAI JSON tool_calls.
    """
    if not text or "DSML" not in text:
        return []
    calls = []
    invoke_pat = re.compile(
        rf"<{DSML_TAG}\s*invoke\s+name=\"([^\"]+)\"\s*>(.*?)</{DSML_TAG}\s*invoke\s*>",
        re.S,
    )
    param_pat = re.compile(
        rf"<{DSML_TAG}\s*parameter\s+name=\"([^\"]+)\"(?:\s+string=\"([^\"]+)\")?\s*>(.*?)</{DSML_TAG}\s*parameter\s*>",
        re.S,
    )
    for idx, m in enumerate(invoke_pat.finditer(text)):
        tname = m.group(1).strip()
        body = m.group(2)
        args = {}
        for pm in param_pat.finditer(body):
            pname = pm.group(1).strip()
            is_str = (pm.group(2) or "true").lower() != "false"
            pval = pm.group(3).strip()
            if not is_str:
                try:
                    pval = json.loads(pval)
                except Exception:
                    try:
                        pval = int(pval)
                    except Exception:
                        pass
            args[pname] = pval
        calls.append({
            "id": f"dsml_call_{idx}",
            "type": "function",
            "function": {
                "name": tname,
                "arguments": json.dumps(args, ensure_ascii=False),
            },
        })
    return calls


def parse_qwen_tool_calls(text):
    """
    Fallback parser for local Ollama Qwen2.5 / xiaop-7b models when they emit
    <tool_call>{"name": ..., "arguments": ...}</tool_call> (or bare JSON + </tool_call>) in content.
    """
    if not text or '"name"' not in text:
        return []
    known = {t["function"]["name"] for t in ta.AGENT_TOOLS}
    calls = []
    # Match JSON objects containing "name" and "arguments"
    for idx, m in enumerate(re.finditer(r'\{\s*"name"\s*:\s*"([^"]+)"\s*,\s*"arguments"\s*:\s*(\{.*?\})\s*\}', text, re.S)):
        tname = m.group(1).strip()
        if tname not in known:
            continue
        raw_args = m.group(2).strip()
        try:
            args = json.loads(raw_args)
        except Exception:
            args = {}
        calls.append({
            "id": f"qwen_call_{idx}",
            "type": "function",
            "function": {
                "name": tname,
                "arguments": json.dumps(args, ensure_ascii=False),
            },
        })
    return calls


def strip_dsml_tags(text):
    """Remove ALL DeepSeek <｜｜DSML｜｜ ...> and Qwen <tool_call>...</tool_call> blocks so raw markup NEVER leaks."""
    if not text:
        return ""
    cleaned = re.sub(rf"<{DSML_TAG}\s*calls\s*>.*?</{DSML_TAG}\s*calls\s*>", "", text, flags=re.S)
    cleaned = re.sub(rf"<{DSML_TAG}\s*invoke\b.*?</{DSML_TAG}\s*invoke\s*>", "", cleaned, flags=re.S)
    cleaned = re.sub(rf"</?{DSML_TAG}[^>]*>", "", cleaned, flags=re.S)
    cleaned = re.sub(r"<tool_call>.*?</tool_call>", "", cleaned, flags=re.S)
    cleaned = re.sub(r'[^\n]*\{\s*"name"\s*:\s*"[^"]+"\s*,\s*"arguments"\s*:\s*\{.*?\}\s*\}\s*</tool_call>', "", cleaned, flags=re.S)
    cleaned = cleaned.replace("</tool_call>", "").replace("<tool_call>", "")
    return cleaned.strip()


def extract_reply_text(resp_json):
    try:
        msg = resp_json["choices"][0]["message"]
        content = msg.get("content", "")
        if isinstance(content, str):
            return strip_dsml_tags(content)
        if isinstance(content, list):
            return strip_dsml_tags("".join(p.get("text", "") for p in content if isinstance(p, dict)))
    except Exception:
        pass
    return ""


def build_cloud_messages(user_text, img_data_url, aud_data_url, cfg, use_memory=True):
    now_str = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    sys_prompt = cfg.get("system_prompt", DEFAULT_CONFIG["system_prompt"]).strip()
    tool_rule = ""
    if cfg.get("agent_tools_enabled", True) and not aud_data_url:
        tool_rule = (
            "\n【强制工具调用规则】不要口头假装完成操作或臆测看不到的信息！"
            "只要用户要求：听歌/放歌/切歌/暂停音乐(play_music)、查天气(get_weather)、联网搜索(web_search)、"
            "调节电脑音量/静音/打开软件或网站(control_pc)、截电脑屏幕看画面(capture_pc_screen)、"
            "遥控开发板摄像头拍眼前物体(capture_board_camera)、或调开发板屏幕亮度/喇叭音量/表情(control_board)，"
            "必须先发出对应的 function tool_calls，拿到真实结果后再用1到2句自然口语中文简短回复。"
        )
    mem_block = pos.get_proactive_os().get_memory_prompt_block()
    sys_full = f"{sys_prompt}{mem_block}{tool_rule}\n当前北京时间：{now_str}。"
    if user_text:
        pos.get_proactive_os().auto_extract_memory(user_text)
    msgs = [{"role": "system", "content": sys_full}]

    if use_memory:
        turns = max(0, min(12, int(cfg.get("memory_turns", 6))))
        if turns > 0:
            with STATE_LOCK:
                recent = HISTORY[-(turns * 2):]
            for h in recent:
                if h["role"] in ("user", "assistant") and h["text"]:
                    msgs.append({"role": h["role"], "content": h["text"]})

    if not img_data_url and not aud_data_url:
        msgs.append({"role": "user", "content": user_text})
    else:
        parts = [{"type": "text", "text": user_text or "请描述画面内容。"}]
        if img_data_url:
            parts.append({"type": "image_url", "image_url": {"url": img_data_url}})
        if aud_data_url:
            parts.append({"type": "input_audio", "input_audio": {"data": aud_data_url, "format": "wav"}})
        msgs.append({"role": "user", "content": parts})

    return msgs


def locate_ui_icon_via_vision(data_url, img_w, img_h, target_desc, cfg):
    """
    Pinpoint an exact UI button pixel coordinate (x, y) inside a cropped window image
    using the saved multimodal vision model (DeepSeek V4.1-Flash low-effort or Qianwen Omni).
    Works even when the active chat brain is local text-only xiaop-7b!
    """
    # Prefer DeepSeek V4.1-Flash (fast & super accurate at pixel grounding!) or fallback to Qianwen STT/Vision key
    url = "https://api.deepseek.com/chat/completions"
    key = (cfg.get("cloud_api_key") or "").strip()
    model = "deepseek-flash"
    use_ds = True
    if not key or not key.startswith("sk-"):
        url = (cfg.get("stt_chat_url") or "").strip()
        key = (cfg.get("stt_api_key") or "").strip()
        model = (cfg.get("cloud_stt_model") or "qwen3-omni-flash").strip()
        use_ds = False
    if not url or not key:
        return None

    prompt = (
        f"这张截图的像素尺寸为 宽 {img_w} × 高 {img_h}（左上角为 0,0，右下角为 {img_w},{img_h}）。"
        f"请精准定位图中「{target_desc}」的中心像素坐标。"
        '如果找到了，只输出一行合法 JSON：{"found": true, "x": 整数, "y": 整数}；'
        '如果画面里没有这个按钮，只输出：{"found": false}。不要输出任何其他解释。'
    )
    payload = {
        "model": model,
        "max_tokens": 2048,
        "temperature": 0.0,
        "messages": [
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": prompt},
                    {"type": "image_url", "image_url": {"url": data_url}},
                ],
            }
        ],
    }
    if use_ds:
        payload["reasoning_effort"] = "low"
    elif "qwen" in model.lower():
        payload["enable_thinking"] = False

    st, rj = call_cloud_chat(payload, url, key, timeout=25)
    if not (200 <= st < 300):
        print(f"[VISION-LOC] HTTP {st}: {str(rj)[:160]}")
        return None
    txt = extract_reply_text(rj)
    m = re.search(r"\{.*\}", txt, re.S)
    if not m:
        print(f"[VISION-LOC] No JSON in reply ({model}): {txt[:120]!r}")
        return None
    try:
        obj = json.loads(m.group(0))
        if obj.get("found") and "x" in obj and "y" in obj:
            ix, iy = int(obj["x"]), int(obj["y"])
            if 0 <= ix <= img_w and 0 <= iy <= img_h:
                return ix, iy
            print(f"[VISION-LOC] Out-of-bounds coord ({ix},{iy}) for {img_w}x{img_h}")
            return None
        print(f"[VISION-LOC] Not found ({model}): {m.group(0)[:100]}")
    except Exception as e:
        print(f"[VISION-LOC] JSON parse err: {e} raw={txt[:100]!r}")
    return None


def push_board_stage(cfg, stage_text, state=2):
    """Non-blocking real-time agent activity push to the 10.1" ESP32-P4 screen (<5ms overhead)."""
    board_ip = (cfg.get("board_ip") or "").strip() if isinstance(cfg, dict) else ""
    if not board_ip:
        return

    def _send():
        try:
            body = json.dumps({"stage": str(stage_text or "")[:110], "state": int(state)}, ensure_ascii=False).encode("utf-8")
            conn = http.client.HTTPConnection(board_ip, 80, timeout=1.2)
            conn.request("POST", "/api/ai/stage", body=body, headers={"Content-Type": "application/json"})
            r = conn.getresponse()
            r.read()
            conn.close()
        except Exception:
            pass

    threading.Thread(target=_send, daemon=True).start()


def _describe_tool_stage(name, args, user_text=""):
    """Translate any tool invocation into crisp real-time Chinese activity text for the 10.1" screen."""
    a = args if isinstance(args, dict) else {}
    act = str(a.get("action") or "").strip().lower()
    tgt = str(a.get("target") or a.get("query") or a.get("target_description") or "").strip()
    ut = str(user_text or "")

    if name == "control_pc":
        if act == "open_url":
            u = tgt.lower()
            if "taobao" in u or "tmall" in u:
                return "正在打开淘宝搜索商品中..." if "search" in u else "正在打开淘宝中..."
            if "jd.com" in u:
                return "正在打开京东搜索商品中..." if "search" in u else "正在打开京东中..."
            if "bilibili" in u:
                return "正在打开哔哩哔哩中..."
            if "douyin" in u:
                return "正在打开抖音中..."
            return "正在电脑打开网页中..."
        if act == "open_app":
            return f"正在打开【{tgt or '软件'}】中..."
        if act == "close_app":
            return f"正在关闭【{tgt or '软件'}】中..."
        if act == "search_bilibili":
            return f"正在B站搜索【{tgt[:10]}】中..."
        if act in ("click", "double_click"):
            if any(k in ut for k in ("购物车", "加购", "买", "牙膏", "商品", "淘宝", "京东")):
                return "正在挑选商品并加入购物车中..."
            return "正在点击电脑屏幕目标中..."
        if act == "type_text":
            return f"正在输入【{tgt[:12]}】中..."
        if act in ("scroll_down", "scroll_up", "scroll"):
            return "正在翻页浏览更多商品中..."
        if act in ("key_press", "press_key"):
            if any(k in tgt.lower() for k in ("close_tab", "ctrl+w", "ctrl_w")):
                return "正在切回商品列表页中..."
            return "正在执行快捷按键中..."
        if act in ("volume_up", "volume_down", "volume_mute"):
            return "正在调节电脑音量中..."
        return "正在操控电脑执行中..."
    if name == "capture_pc_screen":
        reason = str(a.get("reason") or "")
        if any(k in reason + ut for k in ("购物车", "加购")):
            return "正在识别屏幕准备加入购物车中..."
        if any(k in reason + ut for k in ("淘宝", "京东", "商品", "挑选", "牙膏")):
            return "正在识别屏幕挑选推荐商品中..."
        return "正在查看电脑屏幕中..."
    if name == "control_phone":
        if act == "open_app":
            return f"正在平板打开【{tgt or '软件'}】中..."
        if act == "close_app":
            return f"正在关闭平板【{tgt or '软件'}】中..."
        if act in ("play_bilibili", "search_bilibili"):
            return "正在平板B站搜索播放中..."
        if act in ("home", "back"):
            return "正在平板返回桌面中..." if act == "home" else "正在平板返回上一页中..."
        return "正在操控华为平板中..."
    if name == "capture_phone_screen":
        return "正在查看华为平板屏幕中..."
    if name == "wechat_send":
        return f"正在给【{a.get('contact') or '联系人'}】发微信中..."
    if name == "wechat_call":
        return f"正在给【{a.get('contact') or '联系人'}】拨打微信通话中..."
    if name == "get_weather":
        return f"正在查询【{a.get('city') or '当地'}】天气中..."
    if name == "web_search":
        return f"正在联网搜索【{tgt[:10]}】中..."
    if name == "play_music":
        return "正在音乐点歌播放中..."
    if name == "capture_board_camera":
        return "正在调用摄像头拍照识图中..."
    if name == "pc.vision_click":
        if "购物车" in tgt:
            return "正在点击加入购物车中..."
        return f"正在视觉点击【{tgt[:12]}】中..."
    if name == "pc.see_screen":
        return "正在识别电脑屏幕商品中..."
    if name == "pc.autonomous_task":
        return "正在启动自主视觉购物任务中..."
    if name in ("board_mcp", "board.mcp"):
        tn = str(a.get("tool_name") or "").strip()
        if "enroll_face" in tn:
            return "正在启动 ESP-WHO 录入人脸中..."
        if "face" in tn:
            return "正在执行 ESP-WHO 人脸 AI 识别中..."
        if "rf_radar" in tn:
            return "正在触发射频雷达扫描中..."
        return f"正在通过 Xiaozhi MCP 执行【{tn or '硬件工具'}】中..."
    return "智能体正在执行任务中..."


def board_mcp_rpc(method, params=None, timeout=6):
    """Standard Xiaozhi JSON-RPC 2.0 MCP client over HTTP POST /mcp to ESP32-P4."""
    payload = {
        "jsonrpc": "2.0",
        "id": int(time.time() * 1000) % 1000000,
        "method": method,
        "params": params if isinstance(params, dict) else {},
    }
    raw_body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    st, _, resp_b = board_request("/mcp", method="POST", raw_body=raw_body, content_type="application/json", timeout=timeout)
    if st != 200:
        return False, {"error": f"ESP32-P4 MCP HTTP {st}"}
    try:
        j = json.loads(resp_b.decode("utf-8", "replace"))
        return True, j
    except Exception as e:
        return False, {"error": f"MCP JSON decode error: {e}"}


BUILTIN_MCP_FALLBACK = [
    {"name": "self.get_device_status", "description": "获取 ESP32-P4 全量硬件/内存/Wi-Fi/人脸/4G雷达状态"},
    {"name": "self.screen.set_brightness", "description": "调节 10.1 寸屏幕亮度 (15-100)"},
    {"name": "self.screen.set_expression", "description": "切换大屏拟人表情状态 (idle/listen/think/vision)"},
    {"name": "self.audio_speaker.set_volume", "description": "调节 ES8311 板载 8Ω 2W 喇叭音量 (0-100)"},
    {"name": "self.audio_speaker.play_tone", "description": "播放科幻提示音或 8 音阶自检音"},
    {"name": "self.camera.take_photo", "description": "触发 OV5647 硬件 JPEG 拍照"},
    {"name": "self.vision.get_face_status", "description": "查询 ESP-WHO 实时人脸检测数、主人身份 ID 与相似度"},
    {"name": "self.vision.set_face_ai", "description": "开启或关闭 ESP-WHO 离线人脸检测与识别"},
    {"name": "self.vision.enroll_face", "description": "录入当前镜头前的人脸特征到本地 Flash"},
    {"name": "self.vision.clear_faces", "description": "清空本地 Flash 人脸特征库"},
    {"name": "self.ai.set_engine", "description": "切换小P / Meta Muse 引擎、控电脑/平板挡位及声控开关"},
    {"name": "self.rf_radar.scan", "description": "触发 Wi-Fi 6 / BLE 5.0 / ESP32-S3 4G LTE 射频扫描"},
    {"name": "self.audio.set_wakeword", "description": "切换板载 0ms 离线唤醒词 (nihaoxiaozhi / jarvis / hilexin)"},
    {"name": "self.network.start_dpp_qr", "description": "在 10.1 寸大屏弹出或关闭 Wi-Fi Easy Connect (DPP) 扫码配网二维码"},
]


def execute_agent_tool(name, args, cfg, user_text=""):
    """Execute one tool call requested by the LLM. Returns (result_text, optional_image_data_url, optional_image_file)."""
    print(f"[TOOL] -> {name}({json.dumps(args, ensure_ascii=False)})")
    push_board_stage(cfg, _describe_tool_stage(name, args, user_text), state=2)
    if name == "play_music":
        eng = me.get_music_engine()
        act = (args.get("action") or "play").lower()
        if act in ("pause", "resume", "next", "prev", "stop") and time.monotonic() < PLAYER_EXPIRES:
            try:
                code, _, _ = board_request("/api/audio?action=player_" + act, method="POST")
                return ("已发送到当前音乐播放器" if code == 200 else "音乐播放器未连接"), "", ""
            except OSError:
                return "开发板未连接，音乐指令未送达", "", ""
        if act == "play":
            msg = eng.play(
                query=args.get("query", ""),
                target=args.get("target", "pc"),
                board_push_fn=push_wav_to_board,
            )
            return msg, "", ""
        return eng.control(act), "", ""

    if name == "get_weather":
        return ta.tool_get_weather(args.get("city", "北京")), "", ""

    if name == "web_search":
        return ta.tool_web_search(args.get("query", "")), "", ""

    if name == "wechat_call":
        return ta.tool_wechat_call(
            args.get("contact", ""),
            args.get("call_type", "video"),
            vision_locator_fn=lambda durl, w, h, desc: locate_ui_icon_via_vision(durl, w, h, desc, cfg),
        ), "", ""

    if name == "wechat_send":
        return ta.tool_wechat_send(args.get("contact", ""), args.get("message", "")), "", ""

    if name == "control_pc":
        return ta.tool_control_pc(
            args.get("action", ""),
            args.get("target", ""),
            x=args.get("x"),
            y=args.get("y"),
            browser=args.get("browser", "default"),
            press_enter=bool(args.get("press_enter", False)),
        ), "", ""

    if name == "capture_board_camera":
        try:
            st, _, jpg = board_request("/api/live.jpg?sfx=1", method="GET", timeout=8)
            if st == 200 and len(jpg) > 256:
                fname = save_capture_bytes(jpg)
                durl = "data:image/jpeg;base64," + base64.b64encode(jpg).decode("ascii")
                return f"已遥控开发板 OV5647 拍下实时照片 ({len(jpg)/1024:.1f}KB)，请结合下一条画面信息回答用户。", durl, fname
            return f"开发板拍照返回 HTTP {st}。", "", ""
        except Exception as e:
            return f"遥控开发板拍照失败: {e}", "", ""

    if name == "capture_pc_screen":
        durl, fname, msg = ta.tool_capture_pc_screen(save_capture_bytes)
        return msg, durl or "", fname

    if name == "capture_phone_screen":
        durl, fname, msg = aa.tool_capture_phone_screen(save_capture_bytes)
        return msg, durl or "", fname

    if name == "control_phone":
        res = aa.tool_control_phone(
            args.get("action", ""),
            args.get("target", ""),
            x=args.get("x"),
            y=args.get("y"),
            x2=args.get("x2"),
            y2=args.get("y2"),
        )
        return res, "", ""

    if name == "board_mcp":
        tname = (args.get("tool_name") or "").strip()
        targs = args.get("arguments") if isinstance(args.get("arguments"), dict) else {}
        if not tname:
            return "缺少 MCP tool_name 参数。", "", ""
        try:
            ok, j = board_mcp_rpc("tools/call", {"name": tname, "arguments": targs}, timeout=6)
            if ok and isinstance(j, dict):
                res = j.get("result") or {}
                content = res.get("content") or []
                if content and isinstance(content[0], dict) and content[0].get("text"):
                    return content[0]["text"], "", ""
                if "error" in j:
                    return f"MCP 错误: {j['error']}", "", ""
            return f"ESP32-P4 MCP 返回: {json.dumps(j, ensure_ascii=False)[:220]}", "", ""
        except Exception as e:
            return f"连接开发板 Xiaozhi MCP 失败（板子可能离线）: {e}", "", ""

    if name == "control_board":
        done = []
        try:
            if "brightness" in args and args["brightness"] is not None:
                b = max(15, min(100, int(args["brightness"])))
                board_request(f"/api/control?brightness={b}", method="POST", timeout=3)
                done.append(f"屏幕亮度已调为 {b}%")
            if "mode" in args and args["mode"] is not None:
                m = max(0, min(3, int(args["mode"])))
                board_request(f"/api/control?mode={m}", method="POST", timeout=3)
                done.append(f"大屏表情已切换(模式{m})")
            if "volume" in args and args["volume"] is not None:
                v = max(0, min(100, int(args["volume"])))
                board_request(f"/api/audio?vol={v}", method="POST", timeout=3)
                done.append(f"板载喇叭音量已调为 {v}%")
            return ("，".join(done) if done else "未指定开发板参数"), "", ""
        except Exception as e:
            return f"控制开发板失败: {e}", "", ""

    return f"未知工具: {name}", "", ""


def _extract_weather_city(t):
    """Accurately extract city name from prompts like '给她发郑州的天气' or '查一下上海明天天气'."""
    m = re.search(r"([\u4e00-\u9fa5]{2,8}?)(?:市)?(?:今天|明天|现在|最近|实时|的){0,3}天气", t)
    if m:
        cand = m.group(1)
        prev = None
        while cand != prev:
            prev = cand
            cand = re.sub(
                r"^.*?(?:发送|发个|发|查一下|查下|查|看看|看下|看|问一下|问|告诉|给她|给他|帮我|请问|一下|的|在)",
                "",
                cand,
            ).strip()
        if 2 <= len(cand) <= 4:
            return cand
    return "北京"


def _needs_vision_gui_agent(user_text):
    """
    Detect whether a user instruction requires a Vision + Multi-Step Computer-Use Brain
    (e.g. QQ messaging, searching inside Taobao/Bilibili/JD/any app, clicking videos/buttons,
    compound multi-step desktop actions, or inspecting the screen).
    Text-only 7B local models cannot see the screen, so we automatically pair xiaop-7b
    with DeepSeek V4.1-Flash Vision Executor (Dual-Brain Architecture!).
    """
    t = (user_text or "").strip()
    if not t:
        return False
    tl = t.lower()

    # 1. Explicit non-WeChat app messaging/calling (QQ, DingTalk, Feishu, etc.)
    non_wechat_im = any(k in tl for k in ("qq", "钉钉", "飞书", "企业微信", "邮箱", "短信"))
    if non_wechat_im and any(k in t for k in ("发信息", "发消息", "发送", "发给", "发个", "打视频", "视频电话", "语音电话", "聊天", "找")):
        return True

    # 1b. Explicit web/video/shopping platform action (e.g. "在B站上面播放一路生花", "我想听一路生花，请在B站上播放")
    web_platforms = ("b站", "哔哩哔哩", "bilibili", "抖音", "淘宝", "京东", "拼多多", "小红书", "知乎", "百度", "网易云", "qq音乐")
    if any(p in tl for p in web_platforms) and any(k in t for k in ("播放", "播", "听", "看", "搜", "找", "买", "查", "点")):
        return True

    # 2. Screen inspection / visual clicking / scrolling / in-page typing / shopping / video playback / camera / incoming call answer & hangup
    visual_gui_verbs = (
        "接听", "接一下", "接电话", "接视频", "接通", "挂断", "挂掉", "挂电话", "拒接", "拒绝",
        "右下角", "左下角", "右上角", "左上角", "绿色按钮", "红色按钮", "弹窗",
        "二维码", "扫码", "登录", "登陆", "注册", "切换账号",
        "电脑页面", "页面里", "页面上", "页面那个", "网页里", "网页上", "屏幕上", "屏幕里", "这个页面", "当前页面",
        "手机", "平板", "matepad", "华为平板", "安卓", "无线调试",
        "按钮", "图标", "链接", "菜单", "输入框", "搜索框", "叉掉", "关闭弹窗", "关掉弹窗", "关掉这个",
        "搜索", "搜一下", "搜个", "搜一搜", "找商品", "买个", "下单", "加购物车", "加入购物车", "购物车", "加购",
        "挑选", "自由挑", "随便挑", "帮我挑", "帮我选", "推荐购买", "买几款", "再加", "继续加", "第1款", "第一款", "第二款", "第三款", "商品", "详情页", "规格",
        "第一个视频", "播放第一个", "播放视频", "点第一个", "点进去", "点击", "点一下", "点开", "点那个", "点这个", "点下", "按一下", "双击",
        "下一个视频", "下个视频", "上一个视频", "上个视频", "放下一个", "换个视频", "刷视频", "刷下一个",
        "勾选", "同意", "跳过", "下一步", "确定", "确认",
        "往下滑", "往上滑", "向下滚", "向上滚", "翻页",
        "看电脑屏", "看看电脑屏", "看屏幕", "看看屏幕", "截屏", "截图",
        "拍照", "拍张照", "拍图", "眼前", "识别物体", "识别文字", "点评我的桌面", "看看我",
        "人脸", "录入人脸", "人脸识别", "镜头前是谁", "清空人脸", "mcp", "射频扫描", "基站扫描",
        "输入", "填一下", "关闭当前", "关掉标签", "全屏", "暂停", "静音",
    )
    if any(k in t for k in visual_gui_verbs):
        return True

    # A spoken follow-up can refer to a result by position alone.
    if re.fullmatch(
        r"(?:你好[，, ]*)?(?:小[Pp皮][，, ]*)?(?:请|帮我|麻烦你)?"
        r"(?:打开|播放|播|点开|点)\s*第\s*[一二两三四五六七八九十百零〇\d]+\s*"
        r"(?:个|条|项)(?:视频|结果|搜索结果)?(?:吧|一下)?[。！!，, ]*", t
    ):
        return True

    # 3. Compound multi-step PC tasks (e.g. "打开XX，并YY，再ZZ")
    has_open = any(k in t for k in ("打开", "启动"))
    has_extra_action = any(k in t for k in ("音量", "静音", "播放", "发", "查", "搜", "点", "关", "拍"))
    if has_open and has_extra_action and any(c in t for c in ("并", "然后", "接着", "再", "，", ",")):
        # Exclude pure WeChat send/call which has its own dedicated fast local path
        if not ("微信" in t and not non_wechat_im):
            return True

    return False


_PC_ONLY_TOOLS = {"control_pc", "capture_pc_screen", "wechat_send", "wechat_call"}
_PHONE_ONLY_TOOLS = {"control_phone", "capture_phone_screen"}


def _filter_tools_for_target(raw_gear, eff_target, user_text):
    """Hard-isolate PC vs Tablet tools so the LLM physically cannot touch the wrong device."""
    ut = (user_text or "").lower()
    mentions_phone = any(k in ut for k in ("平板", "手机", "matepad", "华为平板"))
    mentions_pc = "电脑" in ut
    if raw_gear == "phone" or (raw_gear == "auto" and mentions_phone and not mentions_pc):
        return [t for t in ta.AGENT_TOOLS if t["function"]["name"] not in _PC_ONLY_TOOLS]
    if raw_gear == "pc" or (raw_gear == "auto" and mentions_pc and not mentions_phone):
        return [t for t in ta.AGENT_TOOLS if t["function"]["name"] not in _PHONE_ONLY_TOOLS]
    if eff_target == "phone":
        return [t for t in ta.AGENT_TOOLS if t["function"]["name"] not in _PC_ONLY_TOOLS]
    return ta.AGENT_TOOLS


def _extract_bili_keyword(clause):
    """Extract search keyword from Chinese Bilibili voice commands."""
    # e.g. "打开B站搜索真的爱你并播放第一个视频" -> "真的爱你"
    m = re.search(r"(?:搜索|搜一下|搜一搜|搜个|搜|查一下|找)\s*([^，,。！？!?]+)", clause)
    if m:
        kw = m.group(1)
        kw = re.sub(r"(?:并|然后|再|接着)?(?:播放|打开|点开|看|听)?(?:第[一二三四五12345]个)?(?:视频|歌曲|歌)?$", "", kw).strip()
        if kw and kw not in ("第一个", "视频", "第一个视频", "b站", "哔哩哔哩", "B站"):
            return kw
    m2 = re.search(r"(?:播放|听|放)\s*([^，,。！？!?]+)", clause)
    if m2:
        kw = m2.group(1).strip()
        kw = re.sub(r"(?:吧|一下|的?视频)$", "", kw).strip()
        if kw and not re.fullmatch(r"(?:第?[一二三四五12345上下]个?视频|第一个|下一个|上一个)", kw):
            return kw
    return ""


def _try_fast_media_and_app_dispatch(user_text, raw_gear, sticky_target, cfg=None):
    """
    Deterministic <1s fast-path for Bilibili search/play, Douyin/App launch, and swipe next/prev
    across PC & Huawei MatePad Pro (supports compound multi-device sentences in AUTO gear!).
    Returns (reply_msg, tools_used) or (None, []).
    """
    t = (user_text or "").strip()
    if not t:
        return None, []
    # Do not intercept messaging/shopping/QR/screen-inspection tasks (those need full Vision Agent)
    if any(k in t for k in ("发消息", "发信息", "发送", "发给", "视频电话", "语音电话", "接听", "挂断", "二维码", "扫码", "淘宝", "京东", "天气", "看屏幕", "看电脑屏", "拍照")):
        return None, []

    clauses = [c.strip() for c in re.split(r"[。！？!?；;]+", t) if c.strip()]
    if not clauses:
        return None, []

    results = []
    used = []
    for cl in clauses:
        cl_l = cl.lower()
        has_bili = any(k in cl_l for k in ("b站", "哔哩哔哩", "bilibili"))
        has_douyin = "抖音" in cl
        wants_play = any(k in cl for k in ("播放第一个", "第一个视频", "播放视频", "打开第一个", "放第一个")) or (has_bili and any(k in cl for k in ("播放", "听")))
        wants_search = any(k in cl for k in ("搜索", "搜一下", "搜一搜", "搜个", "搜"))
        wants_next = any(k in cl for k in ("下一个视频", "下个视频", "放下一个", "换个视频", "刷下一个", "往上滑"))
        wants_prev = any(k in cl for k in ("上一个视频", "上个视频", "往下滑"))

        # Resolve target strictly by 3-gear switch
        if raw_gear == "phone":
            dev = "phone"
        elif raw_gear == "pc":
            dev = "pc"
        else:
            if any(k in cl_l for k in ("平板", "手机", "matepad")) and "电脑" not in cl:
                dev = "phone"
            elif "电脑" in cl and not any(k in cl_l for k in ("平板", "手机", "matepad")):
                dev = "pc"
            else:
                dev = sticky_target if sticky_target in ("pc", "phone") else "pc"

        # 1) Bilibili search / play 1st video (0.8s direct BV deep link!)
        if has_bili and (wants_play or wants_search):
            kw = _extract_bili_keyword(cl)
            if dev == "phone":
                act = "play_bilibili" if wants_play else "search_bilibili"
                res = aa.tool_control_phone(act, kw)
                results.append(res)
                used.append("control_phone")
            else:
                if wants_play:
                    bvs = aa.fetch_bilibili_bvs(kw, limit=3)
                    if bvs:
                        ta.tool_control_pc("open_url", f"https://www.bilibili.com/video/{bvs[0]}")
                        results.append(f"已在电脑浏览器直接打开并播放 B站{('「' + kw + '」的') if kw else '热门'}第一个视频（{bvs[0]}）！")
                    else:
                        results.append(ta.tool_control_pc("search_bilibili", kw or "热门"))
                else:
                    results.append(ta.tool_control_pc("search_bilibili", kw or "热门"))
                used.append("control_pc")
            continue

        # 2) Next / previous short video swipe on MatePad Pro
        if dev == "phone" and (wants_next or wants_prev):
            act = "swipe_up" if wants_next else "swipe_down"
            results.append(aa.tool_control_phone(act))
            used.append("control_phone")
            continue

        # 3) Direct single App CLOSE / EXIT on MatePad Pro (0.4s aa force-stop + Home!)
        if dev == "phone" and any(k in cl for k in ("关闭", "关掉", "退出", "结束")):
            app_hit = ""
            for app_name in sorted(aa.HMOS_BUNDLES.keys(), key=len, reverse=True):
                if app_name in cl_l:
                    app_hit = app_name
                    break
            if app_hit:
                if cfg: push_board_stage(cfg, f"正在关闭平板【{app_hit}】中...", state=2)
                results.append(aa.tool_control_phone("close_app", app_hit))
                used.append("control_phone")
                continue

        # 3b) Direct Home / Back on MatePad Pro
        if dev == "phone" and any(k in cl for k in ("回到桌面", "返回桌面", "回桌面", "主屏幕", "主页键")):
            if cfg: push_board_stage(cfg, "正在平板返回桌面中...", state=2)
            results.append(aa.tool_control_phone("home"))
            used.append("control_phone")
            continue
        if dev == "phone" and cl in ("返回", "后退", "返回上一页", "退回上一页"):
            if cfg: push_board_stage(cfg, "正在平板返回上一页中...", state=2)
            results.append(aa.tool_control_phone("back"))
            used.append("control_phone")
            continue

        # 3c) Direct single App open on MatePad Pro (dynamically matches ALL 40+ apps in aa.HMOS_BUNDLES, longest-first!)
        if dev == "phone" and any(k in cl for k in ("打开", "启动")):
            app_hit = ""
            for app_name in sorted(aa.HMOS_BUNDLES.keys(), key=len, reverse=True):
                if app_name in cl_l:
                    app_hit = app_name
                    break
            if app_hit:
                if cfg: push_board_stage(cfg, f"正在平板打开【{app_hit}】中...", state=2)
                if app_hit in ("哔哩哔哩", "b站", "bilibili") and wants_play:
                    results.append(aa.tool_control_phone("play_bilibili", ""))
                else:
                    results.append(aa.tool_control_phone("open_app", app_hit))
                used.append("control_phone")
                continue

        # 4) Direct Douyin open on PC (when in PC gear or explicit PC)
        if dev == "pc" and has_douyin and any(k in cl for k in ("打开", "启动")) and not wants_search:
            if cfg: push_board_stage(cfg, "正在打开抖音中...", state=2)
            results.append(ta.tool_control_pc("open_app", "抖音"))
            used.append("control_pc")
            continue

        # If any clause couldn't be handled deterministically, fall back to full Agent
        if not results:
            return None, []

    if results:
        return " ".join(results), list(dict.fromkeys(used))
    return None, []


def _local_model_tool_assist(user_text, cfg):
    """
    Fast deterministic tool assist for local fine-tuned 7B models (like xiaop-7b on Ollama).
    Handles ONLY fast, reliable local single/WeChat intents; complex multi-step or non-WeChat GUI tasks
    are automatically handled by the Dual-Brain DeepSeek Vision Executor!
    Returns list of (tool_name, tool_result).
    """
    t = (user_text or "").strip()
    if not t:
        return []
    # In locked Tablet ("phone") gear, NEVER run PC-only local shortcuts!
    if (cfg.get("control_target") or "").strip().lower() == "phone":
        return []
    tl = t.lower()
    executed = []

    # Guard: NEVER hijack QQ / DingTalk / Feishu / other apps into WeChat tools!
    other_im = any(k in tl for k in ("qq", "钉钉", "飞书", "企业微信", "邮箱", "短信", "抖音", "小红书", "淘宝", "京东", "拼多多", "b站", "哔哩哔哩"))

    # 0. WeChat Video / Voice Call intent (ONLY outgoing calls; NEVER intercept incoming answer/hangup!)
    is_answer_or_hangup = any(k in t for k in ("接听", "接一下", "接电话", "接视频", "接通", "挂断", "挂掉", "挂电话", "拒接", "拒绝"))
    has_wechat_call = (
        not other_im
        and not is_answer_or_hangup
        and any(k in t for k in ("视频电话", "视频通话", "打视频", "语音电话", "语音通话", "打语音", "打电话"))
    )
    if has_wechat_call:
        ctype = "voice" if any(k in t for k in ("语音电话", "语音通话", "打语音")) and "视频" not in t else "video"
        contact = ""
        if "聊天页面" not in t and "聊天窗口" not in t:
            m_c = (
                re.search(r"联系人[：:\s]*([^\s，,。！？!?.]+)", t)
                or re.search(r"给([^\s，,。！？!?.]{1,8}?)(?:打一个|打个|打|发一个|发个|发起)?(?:微信)?(?:视频|语音|电话)", t)
                or re.search(r"(?:视频|语音)(?:电话|通话)给?([^\s，,。！？!?.]{1,8})", t)
            )
            if m_c:
                cand = m_c.group(1).strip("：:的")
                if cand not in ("她", "他", "它", "我"):
                    contact = cand
        res_call, _, _ = execute_agent_tool("wechat_call", {"contact": contact, "call_type": ctype}, cfg)
        return [("wechat_call", res_call)]

    # Detect WeChat messaging intent (ONLY when explicitly WeChat or no other IM app is mentioned!)
    has_wechat_send = (
        (not other_im or ("微信" in t and "企业微信" not in t))
        and (
            any(k in t for k in ("发信息", "发消息", "发微信", "给她发", "给他发"))
            or ("微信" in t and "发" in t)
            or ("聊天页面" in t and "发" in t)
        )
    )

    weather_info = ""
    if "天气" in t:
        city = _extract_weather_city(t)
        res, _, _ = execute_agent_tool("get_weather", {"city": city}, cfg)
        executed.append(("get_weather", res))
        weather_info = res

    if has_wechat_send:
        # Extract contact name (empty if user says "我打开聊天页面啦，给她发...")
        contact = ""
        if "聊天页面" not in t and "聊天窗口" not in t:
            m_c = (
                re.search(r"联系人[：:\s]*([^\s，,。！？!?.]+)", t)
                or re.search(r"(?:搜索|找到|找)([^\s，,。！？!?.]{1,8}?)(?:这个用户|这个人|发|然后|，|,)", t)
                or re.search(r"给([^\s，,。！？!?.]{1,8}?)发(?:信息|消息|微信|个)?", t)
            )
            if m_c:
                cand = m_c.group(1).strip("：:的")
                if cand not in ("她", "他", "它", "我"):
                    contact = cand

        # Compose the actual message to send
        if weather_info:
            # Extract user's extra reminder if any (e.g. "提醒她多多加衣服")
            rem = ""
            m_rem = re.search(r"(?:并|顺便)?提醒[她他]?(.*)", t)
            if m_rem:
                rem = m_rem.group(1).strip(" ，,。！？!?")
            prefix = f"{contact}，" if contact else ""
            # Shorten raw weather_info nicely for chat
            short_w = weather_info.split("；明日")[0].strip()
            msg_text = f"{prefix}{short_w}" + (f"，记得{rem}哦！" if rem else "，注意保暖哦！")
        else:
            # Extract literal message after 发/发送/发消息/发信息
            m_msg = re.search(r"(?:给他发|给她发|发送|发消息|发信息|发微信|发)[：:\s]*(.+)", t)
            msg_text = m_msg.group(1).strip(" 。") if m_msg else t
            if msg_text == "六六六":
                msg_text = "666"

        res_wc, _, _ = execute_agent_tool("wechat_send", {"contact": contact, "message": msg_text}, cfg)
        executed.append(("wechat_send", res_wc))
        return executed

    if executed:
        return executed

    # 2. Music intent
    if any(k in t for k in ("听歌", "放歌", "放首歌", "放一首", "播放音乐", "下一首", "上一首", "切歌", "暂停音乐", "暂停播放", "停止音乐", "继续播放", "继续音乐")):
        if "暂停" in t:
            act = "pause"
        elif "停止" in t or "关掉音乐" in t:
            act = "stop"
        elif "下一首" in t or "切歌" in t:
            act = "next"
        elif "上一首" in t:
            act = "prev"
        elif "继续" in t:
            act = "resume"
        else:
            act = "play"
        q = re.sub(r"(我想|我要|帮我|请|听歌|放歌|放首歌|放一首|播放|来一首|来首|音乐|小P|，|,|。)", "", t).strip()
        target = "board" if ("板子" in t or "开发板" in t or "喇叭" in t) else "pc"
        res, _, _ = execute_agent_tool("play_music", {"action": act, "query": q, "target": target}, cfg)
        return [("play_music", res)]

    # 3. Standalone volume / close_app / single-step open_app
    if any(k in t for k in ("调大音量", "加大音量", "声音大一点", "音量加")) and not any(k in t for k in ("打开", "搜索", "播放")):
        res, _, _ = execute_agent_tool("control_pc", {"action": "volume_up"}, cfg)
        return [("control_pc", res)]
    if any(k in t for k in ("调小音量", "减小音量", "声音小一点", "音量减")) and not any(k in t for k in ("打开", "搜索", "播放")):
        res, _, _ = execute_agent_tool("control_pc", {"action": "volume_down"}, cfg)
        return [("control_pc", res)]
    if "静音" in t and not any(k in t for k in ("打开", "搜索", "播放")):
        res, _, _ = execute_agent_tool("control_pc", {"action": "volume_mute"}, cfg)
        return [("control_pc", res)]

    # Only run simple single-step open_app when there are NO multi-step search/click/play actions!
    if not _needs_vision_gui_agent(t):
        m_open = re.search(r"(?:打开|启动)(?:一下)?(?:电脑上的|电脑里面的|一个软件叫|软件)?([^\s，,。！？!?.]{2,20})", t)
        if m_open:
            tgt = m_open.group(1).strip()
            browser = "edge" if ("微软浏览器" in t or "edge" in t.lower()) else ("chrome" if ("谷歌浏览器" in t or "chrome" in t.lower()) else "default")
            res, _, _ = execute_agent_tool("control_pc", {"action": "open_app", "target": tgt, "browser": browser}, cfg)
            return [("control_pc", res)]

    return []


def describe_image_with_vision_eye(img_data_url, user_text, cfg):
    """
    Give text-only local xiaop-7b real 'Eyes' for ESP32-P4 camera photos!
    1) Prefer DeepSeek V4.1-Flash Vision (1.5s, zero VRAM swap on 8GB RTX 4060).
    2) Automatically fall back to local Ollama qwen3-vl:4b if offline!
    """
    prompt = (
        f"请仔细观察这张照片，围绕用户的问题「{user_text or '画面里有什么'}」，"
        "用客观、准确、具体的中文描述画面中的主要物体、文字、颜色和细节（控制在 120 字以内）。"
    )
    msg_parts = [
        {"type": "text", "text": prompt},
        {"type": "image_url", "image_url": {"url": img_data_url}},
    ]

    # Try 1: DeepSeek V4.1-Flash Vision
    ds_key = (cfg.get("cloud_api_key") or "").strip()
    if ds_key.startswith("sk-"):
        payload = {
            "model": "deepseek-flash",
            "max_tokens": 1200,
            "temperature": 0.2,
            "reasoning_effort": "low",
            "messages": [{"role": "user", "content": msg_parts}],
        }
        st, rj = call_cloud_chat(payload, "https://api.deepseek.com/chat/completions", ds_key, timeout=20)
        if 200 <= st < 300:
            txt = extract_reply_text(rj)
            if txt:
                return txt, "DeepSeek视觉"

    # Try 2: Local RTX 4060 qwen3-vl:4b (100% offline backup!)
    payload_loc = {
        "model": "qwen3-vl:4b",
        "max_tokens": 300,
        "temperature": 0.2,
        "messages": [{"role": "user", "content": msg_parts}],
    }
    st2, rj2 = call_cloud_chat(payload_loc, "http://127.0.0.1:11434/v1/chat/completions", "ollama", timeout=25)
    if 200 <= st2 < 300:
        txt2 = extract_reply_text(rj2)
        if txt2:
            return txt2, "本地qwen3-vl"

    return "", ""


def run_multimodal_turn(user_text, img_data_url="", aud_data_url="", source="board", use_memory=True):
    with STATE_LOCK:
        cfg = dict(CONFIG)

    chat_url = cfg.get("cloud_chat_url", DEFAULT_CONFIG["cloud_chat_url"]).strip()
    chat_key = cfg.get("cloud_api_key", "").strip()
    model = cfg.get("cloud_model", "deepseek-flash").strip() or "deepseek-flash"
    is_deepseek = ("deepseek" in model.lower() or "deepseek.com" in chat_url.lower())
    is_qwen = ("qwen" in model.lower() or "qianwen" in chat_url.lower() or "dashscope" in chat_url.lower())

    image_file = ""
    if img_data_url and "base64," in img_data_url:
        try:
            jpg_bytes = base64.b64decode(img_data_url.split("base64,", 1)[1])
            image_file = save_capture_bytes(jpg_bytes)
        except Exception:
            pass

    msgs = build_cloud_messages(user_text, img_data_url, aud_data_url, cfg, use_memory=use_memory)
    is_stt_call = bool(aud_data_url and ("逐字转写" in (user_text or "")))
    if not is_stt_call:
        display_q = user_text if user_text else ("（语音提问）" if aud_data_url else "（拍图识物）")
        append_history(source, "user", display_q, image_file=image_file)

    use_tools = bool(cfg.get("agent_tools_enabled", True)) and not is_stt_call and not aud_data_url
    if use_tools and not img_data_url and time.monotonic() < PLAYER_EXPIRES:
        phrase = re.sub(r"^(?:你好[，, ]*)?(?:小[Pp皮][，, ]*)?(?:请|帮我)?", "", user_text or "").strip(" ，。！？!?")
        action = {"上一首": "prev", "下一首": "next", "暂停": "pause", "暂停音乐": "pause",
                  "继续播放": "resume", "恢复播放": "resume", "停止音乐": "stop"}.get(phrase)
        if action:
            started = time.monotonic()
            msg, _, _ = execute_agent_tool("play_music", {"action": action}, cfg)
            ms = round((time.monotonic() - started) * 1000)
            append_history(source, "assistant", msg, model="音乐控制", latency_ms=ms, tools_used=["play_music"])
            return 200, {"choices": [{"message": {"role": "assistant", "content": msg}}]}, ms, "", ["play_music"]
    # Instant voice switch between 3 gears: PC ("pc") / Tablet ("phone") / Auto ("auto")
    if not is_stt_call and not img_data_url:
        _ut = (user_text or "").strip()
        if any(k in _ut for k in ("切到平板", "切换到平板", "切换平板", "切回平板", "控平板", "控制平板模式", "改为控制平板", "平板模式")) and len(_ut) <= 18:
            with STATE_LOCK:
                CONFIG["control_target"] = "phone"
                save_config(CONFIG)
            msg = "好的，已切换到【平板挡位】！现在所有操作都专门控制你的华为平板。"
            append_history(source, "user", _ut)
            append_history(source, "assistant", msg, model="挡位切换", latency_ms=5, tools_used=["control_target"])
            return 200, {"choices": [{"message": {"role": "assistant", "content": msg}}]}, 5, "", ["control_target"]
        if any(k in _ut for k in ("切回电脑", "切到电脑", "切换到电脑", "切换电脑", "控电脑", "控制电脑模式", "改为控制电脑", "电脑模式")) and len(_ut) <= 18:
            with STATE_LOCK:
                CONFIG["control_target"] = "pc"
                save_config(CONFIG)
            msg = "好的，已切换到【电脑挡位】！现在所有操作都专门控制你的电脑。"
            append_history(source, "user", _ut)
            append_history(source, "assistant", msg, model="挡位切换", latency_ms=5, tools_used=["control_target"])
            return 200, {"choices": [{"message": {"role": "assistant", "content": msg}}]}, 5, "", ["control_target"]
        if any(k in _ut for k in ("切到任意", "切换到任意", "切换任意", "任意模式", "自动模式", "自动切换", "切回任意")) and len(_ut) <= 18:
            with STATE_LOCK:
                CONFIG["control_target"] = "auto"
                save_config(CONFIG)
            msg = "好的，已切换到【任意挡位】！你说电脑就控电脑，说平板就控平板，智能自动识别。"
            append_history(source, "assistant", msg, model="挡位切换", latency_ms=5, tools_used=["control_target"])
            return 200, {"choices": [{"message": {"role": "assistant", "content": msg}}]}, 5, "", ["control_target"]
        _utl = _ut.lower()
        if any(k in _utl for k in ("切到muse", "切换到muse", "切换muse", "用muse", "muse模式", "打开muse")) and len(_ut) <= 18:
            with STATE_LOCK:
                CONFIG["engine_mode"] = "muse"
                save_config(CONFIG)
            msg = "好的，已切换到【Meta Muse 引擎】！现在的对话会直连你的 Muse 云端。"
            append_history(source, "assistant", msg, model="引擎切换", latency_ms=5, tools_used=["engine_mode"])
            return 200, {"choices": [{"message": {"role": "assistant", "content": msg}}]}, 5, "", ["engine_mode"]
        if any(k in _utl for k in ("切回小p", "切到小p", "切换到小p", "用小p", "小p模式")) and len(_ut) <= 18:
            with STATE_LOCK:
                CONFIG["engine_mode"] = "xiaop"
                save_config(CONFIG)
            msg = "好的，已切回【小P 本地多模态引擎】！"
            append_history(source, "assistant", msg, model="引擎切换", latency_ms=5, tools_used=["engine_mode"])
            return 200, {"choices": [{"message": {"role": "assistant", "content": msg}}]}, 5, "", ["engine_mode"]

    # 0.4s Turbo Deterministic Fast-Path for Bilibili Search/Play, Tablet/PC App Open/Close, Home/Back & Video Swipe
    # Runs BEFORE both Meta Muse & LLM so instant device controls execute in <0.5s with 100% accuracy!
    if not is_stt_call and not img_data_url and use_tools:
        _rg = (cfg.get("control_target") or "auto").strip().lower()
        if _rg not in ("pc", "phone", "auto"):
            _rg = "auto"
        _st = _rg
        if _rg == "auto":
            with STATE_LOCK:
                _rh = HISTORY[-2:]
            if any(any(x in (h.get("tools") or []) for x in ("control_phone", "capture_phone_screen")) for h in _rh):
                _st = "phone"
        _t_fast0 = time.time()
        _fast_msg, _fast_tools = _try_fast_media_and_app_dispatch(user_text, _rg, _st, cfg=cfg)
        if _fast_msg:
            ms = int((time.time() - _t_fast0) * 1000)
            push_board_stage(cfg, "", state=0)
            append_history(source, "assistant", _fast_msg, model="极速直达", latency_ms=ms, tools_used=_fast_tools)
            return 200, {"choices": [{"message": {"role": "assistant", "content": _fast_msg}}]}, ms, "", _fast_tools

    # Meta Muse Cloud Engine path when user switched the toggle to "muse"
    if not is_stt_call and (cfg.get("engine_mode") or "xiaop").strip().lower() == "muse":
        t_m0 = time.time()
        push_board_stage(cfg, "Meta Muse 正在规划并执行任务中...", state=2)
        muse_b = mb.get_muse_bridge()
        muse_b.pop_recent_cmds()
        gear_m = (cfg.get("control_target") or "auto").strip().lower()
        muse_prompt = user_text
        if gear_m == "phone":
            muse_prompt = f"[当前挡位=平板华为MatePad Pro，打开/关闭/返回等软件操控请一律直接调用 tablet.control，关闭软件务必用 action='close_app'] {user_text}"
        elif gear_m == "pc":
            muse_prompt = f"[当前挡位=Windows电脑，若用户要逛淘宝/京东、自由挑选商品、加入购物车或多步视觉网页操作，务必直接调用 pc.autonomous_task(task=完整任务描述) 闭环完成] {user_text}"
        ok_m, muse_reply = muse_b.ask(muse_prompt, img_data_url=img_data_url)
        ms_m = int((time.time() - t_m0) * 1000)
        ran_cmds = muse_b.pop_recent_cmds()
        tools_tag = (["muse"] + ran_cmds) if ok_m else ran_cmds
        push_board_stage(cfg, "", state=0)
        append_history(source, "assistant", muse_reply, model="Meta Muse", latency_ms=ms_m, tools_used=tools_tag)
        return 200, {"choices": [{"message": {"role": "assistant", "content": muse_reply}}]}, ms_m, "", tools_tag

    active_model = cfg.get("cloud_stt_model", model) if is_stt_call else model
    active_url = cfg.get("stt_chat_url", chat_url) if is_stt_call else chat_url
    active_key = (cfg.get("stt_api_key") or chat_key) if is_stt_call else chat_key
    is_local_ollama = ("127.0.0.1:11434" in active_url or "localhost:11434" in active_url)

    tools_used = []
    extra_img_file = ""
    t0 = time.time()
    status = 500
    resp_json = {}
    display_model = active_model
    dual_brain_gui = False

    # === DUAL-BRAIN ARCHITECTURE ("大小脑协同 + 给 xiaop-7b 装上双眼") ===
    # 1) Camera Vision Eyes: If a board photo is attached while local text-only xiaop-7b is active,
    #    perceive the image via Vision Eye (DeepSeek Vision -> offline local qwen3-vl:4b fallback),
    #    then hand the visual facts to xiaop-7b so your fine-tuned persona answers naturally!
    saved_ds_key = (cfg.get("cloud_api_key") or "").strip()
    if is_local_ollama and img_data_url and not is_stt_call:
        vis_desc, eye_src = describe_image_with_vision_eye(img_data_url, user_text, cfg)
        if vis_desc:
            print(f"[VISION-EYE] Perceived board photo via {eye_src}: {vis_desc[:80]}")
            # Replace multimodal image_url turn with clean text + visual perception for text-only xiaop-7b
            msgs = build_cloud_messages(user_text or "请描述这张照片", "", "", cfg, use_memory=use_memory)
            msgs.append({
                "role": "system",
                "content": (
                    f"【小P 视觉双眼实时观测结果（由{eye_src}识别开发板摄像头画面）】\n{vis_desc}\n"
                    "请以小P自然亲切的 1~2 句口语中文，直接结合上述真实看到的画面回答用户（不要说你看不到图片）。"
                ),
            })
            display_model = f"{model}+视觉双眼"
            tools_used.append("vision_eye")
            use_tools = False
        elif saved_ds_key.startswith("sk-"):
            # Fallback: let DeepSeek Vision answer the photo directly
            active_url = "https://api.deepseek.com/chat/completions"
            active_model = "deepseek-flash"
            active_key = saved_ds_key
            is_deepseek = True
            is_local_ollama = False
            display_model = f"{model}+视觉双眼"

    # 2) PC Screen Computer-Use Brain:
    #    When local xiaop-7b is active, simple chat/weather/music/WeChat/single-open stays 100% local on RTX 4060;
    #    ANY complex multi-step / visual GUI task (QQ messaging, Taobao/JD/Bilibili search & click, screen control)
    #    automatically upgrades to the DeepSeek V4.1-Flash Vision Computer-Use Executor (0 extra GPU rental needed!).
    raw_target = (cfg.get("control_target") or "auto").strip().lower()
    if raw_target not in ("pc", "phone", "auto"):
        raw_target = "auto"
    control_target = raw_target
    # In AUTO gear, stay sticky to tablet if the immediately preceding turn controlled the tablet
    # (unless user explicitly says "电脑"). In PC gear or PHONE gear, strictly obey the selected gear!
    if raw_target == "auto" and "电脑" not in (user_text or ""):
        with STATE_LOCK:
            recent_hist = HISTORY[-2:]
        if any(
            any(t in (h.get("tools") or []) for t in ("control_phone", "capture_phone_screen"))
            for h in recent_hist
        ):
            control_target = "phone"
    phone_mode_action = (
        control_target == "phone"
        and any(k in (user_text or "") for k in ("打开", "启动", "刷", "滑", "点", "发", "搜", "看", "播", "返回", "回桌面", "关", "截屏", "截图", "下一个", "上一个", "第一个", "第二个"))
    )
    if is_local_ollama and use_tools and not img_data_url and (_needs_vision_gui_agent(user_text) or phone_mode_action) and saved_ds_key.startswith("sk-"):
        dual_brain_gui = True
        active_url = "https://api.deepseek.com/chat/completions"
        active_model = "deepseek-flash"
        active_key = saved_ds_key
        is_deepseek = True
        is_local_ollama = False
        display_model = f"{model}+视觉执行"
        print(f"[DUAL-BRAIN] Escalating GUI task (gear={raw_target}, eff={control_target}) from {model} -> deepseek-flash Vision Executor: {user_text[:60]}")

    if use_tools and not is_stt_call:
        if raw_target == "phone":
            target_hint = (
                "【当前挡位：锁定控制华为 MatePad Pro 平板】所有打开/关闭软件、点击视频、滑动(swipe_up)、发消息、截屏一律强制调用 control_phone 和 capture_phone_screen 操作平板！严禁操作电脑！\n"
            )
        elif raw_target == "pc":
            target_hint = (
                "【当前挡位：锁定控制 Windows 电脑】所有打开软件、网页购物、自由挑选商品、加入购物车、点击、发消息、截屏一律强制调用 control_pc 和 capture_pc_screen 操作电脑！严禁操作平板！\n"
            )
        elif control_target == "phone":
            target_hint = (
                "【当前挡位：任意自动（上下文锁定平板）】上一轮正在操作华为平板，除非用户提到“电脑”，否则继续调用 control_phone 和 capture_phone_screen 操作平板！\n"
            )
        else:
            target_hint = (
                "【当前挡位：任意自动】用户提到“平板/手机/MatePad”时调用 control_phone 和 capture_phone_screen 操作平板；提到“电脑”或未指明时操作电脑。\n"
            )

    shopping_playbook = (
        "【智能电商逛街 & 自主挑选加购闭环规范（淘宝/天猫/京东）】：\n"
        "A. 当用户要求“搜索并自由挑选/推荐 N 款商品加入购物车”（例如防蛀牙膏/20元左右/龋齿适用）时，你拥有完全自主决策权，不要停在搜索页、也不要反问用户怎么选，请直接一气呵成完成选品并加入购物车！\n"
        "B. 完整闭环步骤：\n"
        "   1) 若用户还没在搜索页，直接用 control_pc(action='open_url', target='https://s.taobao.com/search?q=精准关键词', browser='edge'或'default') 打开搜索页（已内置等待加载）；\n"
        "   2) 调用 capture_pc_screen 看清搜索页所有商品的主图、标题、价格、销量，自主挑选最贴合需求与预算（如防蛀含氟、20元左右、口碑/销量高）的商品；\n"
        "   3) 点击选中商品卡片中心进入详情页（click 已内置等待加载） -> capture_pc_screen 查看详情页；\n"
        "   4) 在详情页中：如果页面右侧有必选的规格/颜色分类/支数选项，先点击最符合预算的 1 个规格（如“1支装”），再点击橙色/黄色【加入购物车】按钮；点击后截屏确认出现“加入购物车成功”或弹窗确认键；\n"
        "   5) 如果用户要求加入多款（如 2~5 款），调用 control_pc(action='key_press', target='close_tab') 关闭当前详情页回到搜索结果页，继续点击下一款不同商品重复加购，直至全部完成！\n"
        "   6) 若遇到扫码登录弹窗或验证码阻挡，先如实播报并请用户扫码后再继续；全部加购完成后，清晰汇报你自由挑选并成功加入购物车的每款商品名称、价格和推荐理由！\n"
    )

    if dual_brain_gui:
        msgs.append({
            "role": "system",
            "content": (
                target_hint +
                "【小P 通用视觉电脑操控模式（Computer-Use Playbook）】\n"
                "你现在正在替本地管家「小P」执行复杂的跨软件/网页/平板多步视觉操作任务。请严格按以下高效策略闭环完成每一步：\n"
                "1. 【多步要求全部执行】：如果用户同时要求多个动作（例如：搜商品+自由挑选+加入购物车，或查天气+QQ发消息），必须逐一调用工具闭环执行完毕，绝不能只搜索就停下！\n"
                "2. 【B站搜索播放】：要求搜索时用 control_pc(action='search_bilibili', target='关键词') 打开结果页。点击播放时截屏定位视频封面并点击核对。\n"
                "3. " + shopping_playbook +
                "4. 【QQ 发消息（绝不能误用 wechat_send！）】：先查所需信息 -> open_app('qq') -> capture_pc_screen -> 点搜索框输入联系人 -> 点输入框发消息。\n"
                "5. 【自动接听 / 挂断 / 拒接来电】：立即截屏点击绿色接听或红色挂断按钮中心。\n"
                "6. 【控制华为 MatePad Pro 平板】：使用 control_phone(open_app/close_app/tap/swipe_up/type_text/key) 和 capture_phone_screen。\n"
                "7. 【绝对真实原则】：绝不编造未执行的操作；全部真实执行完成后，用小P自然亲切的中文向用户汇报实际结果。"
            ),
        })
    elif not is_local_ollama and use_tools and not is_stt_call:
        msgs.append({"role": "system", "content": target_hint + shopping_playbook})
    elif is_local_ollama and use_tools and not img_data_url:
        exec_list = _local_model_tool_assist(user_text, cfg)
        if exec_list:
            summary_lines = []
            for tname, tres in exec_list:
                tools_used.append(tname)
                summary_lines.append(f"[{tname}] {tres}")
            msgs.append({
                "role": "system",
                "content": (
                    "【系统已真实执行以下工具并得到确切结果】\n"
                    + "\n".join(summary_lines)
                    + "\n请严格依据上述真实执行结果，用小P自然亲切的1到2句口语中文回复用户（不要编造未发生的操作，不要输出任何标签）。"
                ),
            })
            use_tools = False
        else:
            # Strict anti-hallucination rule when local 7B didn't execute any PC action
            msgs.append({
                "role": "system",
                "content": "【真实性提醒】本轮未调用任何电脑操作工具，如果用户要求打开软件、搜索或发消息但系统未执行，请如实告知尚未执行，绝对不要假装“已经打开/已经搜索/已经发送”！",
            })
        # Local xiaop-7b already ran fast local tool assist above (and complex GUI/web tasks
        # already routed to dual_brain_gui). Skipping ~2,500 tokens of unused OpenAI tool JSON
        # schemas cuts local RTX 4060 prompt prefill latency by 4x~6x!
        use_tools = False

    max_tool_steps = 14 if (dual_brain_gui or (not is_local_ollama and use_tools)) else 8
    for step in range(max_tool_steps + 1):
        max_tok = int(cfg.get("max_tokens", 2048))
        if is_local_ollama and not dual_brain_gui and not is_stt_call:
            max_tok = min(max_tok, 220)
        elif is_deepseek and not is_stt_call and max_tok < 1536:
            max_tok = 2048
        payload = {
            "model": active_model,
            "messages": msgs,
            "max_tokens": 80 if is_stt_call else max_tok,
            "temperature": 0.1 if (use_tools and step < max_tool_steps) else 0.5,
        }
        if is_local_ollama and not dual_brain_gui:
            # Keep xiaop-7b permanently hot in RTX 4060 VRAM (no 5-min unload cold-start stall!)
            payload["keep_alive"] = "24h"
        if is_deepseek and not is_stt_call:
            eff = "low" if dual_brain_gui else (cfg.get("reasoning_effort") or "high").strip().lower()
            if eff in ("low", "high", "max"):
                payload["reasoning_effort"] = eff
        elif is_qwen:
            payload["enable_thinking"] = bool(cfg.get("enable_thinking", False))

        # Keep tools enabled across GUI chains, HARD-FILTERED by the active 3-gear target!
        if use_tools and step < max_tool_steps:
            payload["tools"] = _filter_tools_for_target(raw_target, control_target, user_text)
            payload["tool_choice"] = "auto"

        status, resp_json = call_cloud_chat(payload, active_url, active_key)
        # Auto-fallback if a local/custom model reports it does not support OpenAI tools
        if status == 400 and "tools" in payload and "does not support tools" in json.dumps(resp_json):
            payload.pop("tools", None)
            payload.pop("tool_choice", None)
            use_tools = False
            status, resp_json = call_cloud_chat(payload, active_url, active_key)
        if not (200 <= status < 300):
            break

        msg_obj = (resp_json.get("choices") or [{}])[0].get("message") or {}
        tool_calls = msg_obj.get("tool_calls") or []
        raw_content = msg_obj.get("content") if isinstance(msg_obj.get("content"), str) else ""

        # CRITICAL FIX: Recover raw tool calls emitted in content by DeepSeek (<｜｜DSML｜｜>) or local Ollama Qwen (<tool_call>)
        from_dsml = False
        if not tool_calls and use_tools and step < max_tool_steps:
            if "DSML" in raw_content:
                tool_calls = parse_dsml_tool_calls(raw_content)
            elif '"name"' in raw_content and '"arguments"' in raw_content:
                tool_calls = parse_qwen_tool_calls(raw_content)
            if tool_calls:
                from_dsml = True
                print(f"[TOOL-RECOVER] Recovered {len(tool_calls)} tool call(s) from content on step {step}!")

        if not tool_calls or not use_tools or step >= max_tool_steps:
            # Always sanitize final content so ESP32-P4 & TTS never see raw DSML markup
            if isinstance(msg_obj.get("content"), str):
                cleaned_final = strip_dsml_tags(msg_obj["content"])
                msg_obj["content"] = cleaned_final if cleaned_final else "好的，已经帮你操作完成啦！"
            break

        if from_dsml:
            # Feed DSML-recovered actions back via clean user/assistant context (avoids invalid tool_call_id errors)
            msgs.append({"role": "assistant", "content": strip_dsml_tags(raw_content) or "正在为你执行下一步电脑操作。"})
        else:
            assistant_turn = {
                "role": "assistant",
                "content": strip_dsml_tags(raw_content),
                "tool_calls": tool_calls,
            }
            if "reasoning_content" in msg_obj and msg_obj["reasoning_content"]:
                assistant_turn["reasoning_content"] = msg_obj["reasoning_content"]
            msgs.append(assistant_turn)

        pending_vision_urls = []
        dsml_results = []
        for tc in tool_calls:
            fn = tc.get("function") or {}
            tname = fn.get("name", "")
            raw_args = fn.get("arguments", "{}")
            try:
                args = json.loads(raw_args) if isinstance(raw_args, str) else (raw_args or {})
            except Exception:
                args = {}
            res_text, cap_durl, cap_file = execute_agent_tool(tname, args, cfg, user_text=user_text)
            tools_used.append(tname)
            if cap_file:
                extra_img_file = cap_file
            if cap_durl:
                pending_vision_urls.append(cap_durl)
            if from_dsml:
                dsml_results.append(f"[工具 {tname} 执行结果] {res_text}")
            else:
                msgs.append(
                    {
                        "role": "tool",
                        "tool_call_id": tc.get("id", "call_0"),
                        "name": tname,
                        "content": res_text,
                    }
                )

        if from_dsml and not pending_vision_urls:
            msgs.append({
                "role": "user",
                "content": "\n".join(dsml_results) + "\n如果任务已完成，请直接用1句简短中文回复用户；若还需点击/操作请继续调用工具。",
            })

        if pending_vision_urls:
            prefix_txt = ("\n".join(dsml_results) + "\n") if dsml_results else ""
            parts = [{
                "type": "text",
                "text": (
                    f"{prefix_txt}这是刚刚抓取到的实时画面。用户原始需求：「{user_text}」。"
                    "你可以继续调用 control_pc 完成点击(click)、输入中英文文字(type_text, press_enter=true/false)或按键(key_press)；"
                    "如果全部任务已完成，请直接用1到2句简短中文回复用户，不要输出任何标签。"
                ),
            }]
            for u in pending_vision_urls:
                parts.append({"type": "image_url", "image_url": {"url": u}})
            msgs.append({"role": "user", "content": parts})

    lat_ms = int((time.time() - t0) * 1000)

    if 200 <= status < 300:
        reply_text = extract_reply_text(resp_json)
        if not is_stt_call:
            append_history(
                source,
                "assistant",
                reply_text or "（已完成操作）",
                image_file=extra_img_file,
                model=display_model,
                latency_ms=lat_ms,
                tools_used=tools_used,
            )
        print(f"[AI] src={source} model={display_model} tools={tools_used} {lat_ms}ms -> {reply_text[:80]}")
    else:
        err_msg = ""
        if isinstance(resp_json, dict):
            err = resp_json.get("error")
            if isinstance(err, dict):
                err_msg = err.get("message", "")
            elif isinstance(err, str):
                err_msg = err
        if not is_stt_call:
            append_history(source, "assistant", f"[云端错误 HTTP {status}] {err_msg}", model=active_model, latency_ms=lat_ms)
        print(f"[ERR] src={source} HTTP {status} ({lat_ms}ms): {err_msg[:120]}")

    if not is_stt_call:
        push_board_stage(cfg, "", state=0)
    return status, resp_json, lat_ms, (extra_img_file or image_file), tools_used


def is_pure_greeting_after_wake(cleaned):
    c = re.sub(r"[\s，,。！？!?.、~嗯啊哦哈呀嘛吧]+", "", cleaned or "")
    return c in ("", "你好", "您好", "在吗", "在不在", "同学", "嗨", "嘿", "喂", "hello", "hi")


def filter_wake_word(text, cfg):
    """
    For hands-free auto-listen mode:
      - If within 18s active conversation window after waking up -> pass straight through (no need to repeat '小P'!)
      - If text contains wake word + NO command (e.g. '你好，小P') -> return '__WAKE__' for instant 0ms local greet!
      - If text contains wake word + command (e.g. '你好小P，我想听歌') -> return command and open 18s window!
      - Otherwise -> '__IGNORE__'
    """
    global WAKE_ACTIVE_UNTIL
    t = (text or "").strip()
    if not t:
        return "__IGNORE__"

    now = time.time()
    in_window = (now < WAKE_ACTIVE_UNTIL)

    if not cfg.get("wake_word_filter", True):
        return t

    words = [w.strip() for w in (cfg.get("wake_words") or "").split(",") if w.strip()]
    for extra_w in ("你好小智", "小智", "小佩", "小配", "小贝", "小宝", "肖p", "萧p", "muse", "缪斯"):
        if extra_w not in words:
            words.append(extra_w)
    # Sort longer wake words first so "你好小P" matches before "小P"
    words.sort(key=len, reverse=True)
    low = t.lower()
    matched = False
    for w in words:
        wl = w.lower()
        idx = low.find(wl)
        if idx != -1:
            after = t[idx + len(w):].strip(" ，,。！？!?.：:、~")
            before = t[:idx].strip(" ，,。！？!?.：:、~")
            before_clean = re.sub(r"^(你好|您好|嗨|嘿|喂|hi|hello)+", "", before, flags=re.I).strip()
            combined = (before_clean + " " + after).strip()
            # Strip repeated leading wake words (e.g. "小皮小皮帮我..." -> "帮我...")
            changed = True
            while changed and combined:
                changed = False
                cl = combined.lower()
                for rw in words:
                    if cl.startswith(rw.lower()):
                        combined = combined[len(rw):].strip(" ，,。！？!?.：:、~")
                        changed = True
                        break
            WAKE_ACTIVE_UNTIL = now + 18.0
            matched = True
            if is_pure_greeting_after_wake(combined):
                return "__WAKE__"
            return combined

    # Fallback: local SenseVoice sometimes drops the English 'P' in "小P帮我打开..." -> "小帮我打开..."
    m_short = re.match(r"^(?:你好|嗨|嘿)?[小肖萧]((?:帮我|给我|替我|把|打开|关闭|搜索|查一下|看看|拍|播放|放一首|返回|退出|发微信|打电话|调|切).+)$", t)
    if not matched and m_short:
        WAKE_ACTIVE_UNTIL = now + 18.0
        cmd_clean = m_short.group(1).strip(" ，,。！？!?.：:、~")
        print(f"[WAKE-FUZZY] Matched dropped-P wake phrase {t!r} -> {cmd_clean!r}")
        return cmd_clean

    if not matched and in_window:
        # User already woke up 小P within last 18s -> directly treat as follow-up command!
        WAKE_ACTIVE_UNTIL = now + 18.0
        print(f"[WAKE-WIN] Follow-up command accepted without wake word: {t!r}")
        return t

    print(f"[WAKE] Ignored non-wake speech: {t!r}")
    return "__IGNORE__"


def transcribe_wav_fast(wav_bytes, handsfree=False):
    global WAKE_ACTIVE_UNTIL
    with STATE_LOCK:
        cfg = dict(CONFIG)

    # ULTRA-FAST PATH #1: Local Offline SenseVoiceSmall ONNX (~100-180ms! 15x faster than cloud STT!)
    if cfg.get("local_stt_enabled", True) and lstt.is_available():
        ltxt, lms = lstt.transcribe_wav_bytes(wav_bytes, handsfree=handsfree)
        if ltxt is not None:
            raw_text = re.sub(r"(小屁|小皮|小批|小痞)+", "小P", ltxt)
            raw_text = raw_text.replace("哔哩哔哩", "B站")
            print(f"[LOCAL-STT] hf={handsfree} {len(wav_bytes)/1024:.1f}KB -> {lms}ms -> {raw_text!r}")
            if handsfree:
                filtered = filter_wake_word(raw_text, cfg)
                if filtered == "__WAKE__":
                    greeting = cfg.get("wake_greeting") or "我在呢，请说！"
                    append_history("ESP32-P4 声控", "user", raw_text)
                    append_history("ESP32-P4 声控", "assistant", greeting, model="local-sensevoice", latency_ms=lms)
                    return 200, {"text": "__WAKE__", "greeting": greeting}
                if filtered == "__IGNORE__":
                    return 200, {"text": "__IGNORE__"}
                raw_text = filtered
            return 200, {"text": raw_text}

    # FAST PATH #2: For short hands-free clips (<= 2.2s, ~70KB) when NOT already in continuous window,
    # run local Windows zh-CN Wake-Word Grammar (~80-150ms offline!) -> instant "__WAKE__" with ZERO cloud RTT!
    if handsfree and len(wav_bytes) <= 72000 and time.time() >= WAKE_ACTIVE_UNTIL:
        matched, local_txt, conf = sw.get_speech_worker().check_local_wake_wav(wav_bytes)
        if matched:
            WAKE_ACTIVE_UNTIL = time.time() + 18.0
            greeting = cfg.get("wake_greeting") or "我在呢，请说！"
            append_history("ESP32-P4 声控", "user", f"{local_txt}（离线极速唤醒）")
            append_history("ESP32-P4 声控", "assistant", greeting, model="local-wake", latency_ms=100)
            return 200, {"text": "__WAKE__", "greeting": greeting}

    # Full-sentence accurate STT via dedicated Qianwen Omni endpoint (or main cloud if Qwen)
    stt_url = (cfg.get("stt_chat_url") or cfg.get("cloud_chat_url") or "").strip()
    stt_key = (cfg.get("stt_api_key") or cfg.get("cloud_api_key") or "").strip()
    stt_model = (cfg.get("cloud_stt_model") or "qwen3-omni-flash").strip()

    wav_b64 = base64.b64encode(wav_bytes).decode("ascii")
    prefix = "data:;base64," if ("qwen" in stt_model.lower() or "qianwen" in stt_url.lower() or "dashscope" in stt_url.lower()) else ""
    payload = {
        "model": stt_model,
        "max_tokens": 64,
        "temperature": 0.0,
        "messages": [
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": "请逐字转写这段中文语音，只输出原话文字；若无清晰人声只输出空字符串。"},
                    {"type": "input_audio", "input_audio": {"data": prefix + wav_b64, "format": "wav"}},
                ],
            }
        ],
    }
    if "qwen" in stt_model.lower():
        payload["enable_thinking"] = False

    t0 = time.time()
    status, resp_json = call_cloud_chat(payload, stt_url, stt_key, timeout=20)
    lat_ms = int((time.time() - t0) * 1000)
    if 200 <= status < 300:
        raw_text = extract_reply_text(resp_json)
        # Normalize common homophones & non-GB2312-L1 chars for clean 10.1" display
        raw_text = re.sub(r"(小屁|小皮|小批|小痞)+", "小P", raw_text)
        raw_text = raw_text.replace("哔哩哔哩", "B站")
        print(f"[STT] hf={handsfree} {len(wav_bytes)/1024:.1f}KB -> {lat_ms}ms -> {raw_text!r}")
        if handsfree:
            filtered = filter_wake_word(raw_text, cfg)
            if filtered == "__WAKE__":
                greeting = cfg.get("wake_greeting") or "我在呢，请说！"
                append_history("ESP32-P4 声控", "user", raw_text)
                append_history("ESP32-P4 声控", "assistant", greeting, model="instant-wake", latency_ms=lat_ms)
                return 200, {"text": "__WAKE__", "greeting": greeting}
            return 200, {"text": filtered}
        return 200, {"text": raw_text}
    return status, resp_json


def extract_multipart_file(body, content_type):
    m = re.search(r"boundary=([^\s;]+)", content_type or "")
    if not m:
        return b""
    boundary = m.group(1).strip('"').encode("ascii", "ignore")
    parts = body.split(b"--" + boundary)
    for part in parts:
        if b'name="file"' in part or b"filename=" in part:
            sep = part.find(b"\r\n\r\n")
            if sep != -1:
                data = part[sep + 4:]
                if data.endswith(b"\r\n"):
                    data = data[:-2]
                return data
    return b""


class GatewayHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        if args and "/api/gw/" in str(args[0]):
            return
        print(f"[HTTP] {self.address_string()} - {fmt % args}")

    def send_bytes(self, status, content_type, body):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def send_json(self, status, obj):
        body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_bytes(status, "application/json; charset=utf-8", body)

    def read_body(self):
        n = int(self.headers.get("Content-Length", "0") or "0")
        return self.rfile.read(n) if n > 0 else b""

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type, Authorization")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path

        if path == "/" or path == "/index.html":
            with open(INDEX_HTML_PATH, "rb") as f:
                self.send_bytes(200, "text/html; charset=utf-8", f.read())
            return

        if path in ("/tab-speaker.js", "/tab-pcm.js"):
            with open(os.path.join(BASE_DIR, path[1:]), "rb") as script:
                self.send_bytes(200, "text/javascript; charset=utf-8", script.read())
            return

        if path == "/api/gw/track-file":
            idx = urllib.parse.parse_qs(parsed.query).get("id", [""])[0]
            if self.client_address[0] != "127.0.0.1" or not re.fullmatch(r"[0-9]{1,8}", idx):
                self.send_json(403, {"error": "请从本机控制台播放曲库"})
                return
            file = me.get_music_engine().track_path(int(idx))
            if not file or not os.path.isfile(file):
                self.send_json(404, {"error": "找不到该曲目"})
                return
            with open(file, "rb") as song:
                self.send_response(200)
                self.send_header("Content-Type", mimetypes.guess_type(file)[0] or "application/octet-stream")
                self.send_header("Content-Length", str(os.fstat(song.fileno()).st_size))
                self.end_headers()
                try:
                    while block := song.read(65536):
                        self.wfile.write(block)
                except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                    pass
            return

        if path == "/api/gw/state":
            with STATE_LOCK:
                cfg = dict(CONFIG)
                hist = list(HISTORY)
            lan_ip = detect_lan_ip(cfg.get("board_ip", "172.20.10.2"))
            self.send_json(
                200,
                {
                    "lan_ip": lan_ip,
                    "player_protocol": 1,
                    "port": PORT,
                    "gateway_chat_url": f"http://{lan_ip}:{PORT}/v1/chat/completions",
                    "gateway_stt_url": f"http://{lan_ip}:{PORT}/v1/audio/transcriptions",
                    "gateway_tts_url": f"http://{lan_ip}:{PORT}/v1/audio/speech",
                    "wake_window_sec": max(0, int(WAKE_ACTIVE_UNTIL - time.time())),
                    "config": {
                        "cloud_chat_url": cfg["cloud_chat_url"],
                        "cloud_model": cfg["cloud_model"],
                        "reasoning_effort": cfg.get("reasoning_effort", "high"),
                        "stt_chat_url": cfg.get("stt_chat_url", ""),
                        "cloud_stt_model": cfg["cloud_stt_model"],
                        "has_key": bool(cfg["cloud_api_key"]),
                        "has_stt_key": bool(cfg.get("stt_api_key")),
                        "board_ip": cfg["board_ip"],
                        "system_prompt": cfg["system_prompt"],
                        "memory_turns": cfg["memory_turns"],
                        "tts_enabled": cfg["tts_enabled"],
                        "tts_rate": cfg["tts_rate"],
                        "enable_thinking": cfg["enable_thinking"],
                        "max_tokens": cfg["max_tokens"],
                        "agent_tools_enabled": cfg["agent_tools_enabled"],
                        "wake_word_filter": cfg["wake_word_filter"],
                        "wake_words": cfg["wake_words"],
                        "wake_greeting": cfg.get("wake_greeting", "我在呢，请说！"),
                        "control_target": cfg.get("control_target", "auto"),
                        "local_stt_enabled": bool(cfg.get("local_stt_enabled", True)),
                        "local_stt_ready": lstt.is_available(),
                        "engine_mode": cfg.get("engine_mode", "xiaop"),
                        "has_muse_token": bool(cfg.get("muse_sdk_token")),
                        "muse_vm_id": cfg.get("muse_vm_id", ""),
                    },
                    "muse": mb.get_muse_bridge().get_status(),
                    "music": me.get_music_engine().get_state(),
                    "history": hist,
                },
            )
            return

        if path == "/api/muse/ble/tx":
            res = mb.get_muse_bridge().ble_poll_tx(wait_s=0.35)
            self.send_json(200, res)
            return

        if path == "/api/gw/board_status":
            try:
                _, _, raw = board_request("/api/status", timeout=3)
                self.send_bytes(200, "application/json; charset=utf-8", raw)
            except Exception as e:
                self.send_json(200, {"online": False, "error": str(e)})
            return

        if path == "/api/gw/mcp/tools":
            try:
                ok, j = board_mcp_rpc("tools/list", {}, timeout=3)
                if ok and isinstance(j, dict) and isinstance((j.get("result") or {}).get("tools"), list):
                    tools = j["result"]["tools"]
                    self.send_json(200, {"ok": True, "online": True, "protocol": "xiaozhi-mcp-jsonrpc-2.0", "count": len(tools), "tools": tools})
                    return
            except Exception:
                pass
            self.send_json(200, {"ok": True, "online": False, "protocol": "xiaozhi-mcp-jsonrpc-2.0", "count": len(BUILTIN_MCP_FALLBACK), "tools": BUILTIN_MCP_FALLBACK})
            return

        if path == "/api/gw/proactive/state":
            self.send_json(200, pos.get_proactive_os().get_snapshot())
            return

        if path == "/api/gw/profiler":
            board_prof = {"online": False}
            try:
                st, _, raw_p = board_request("/api/profiler", timeout=1.6)
                if st == 200 and raw_p:
                    board_prof = json.loads(raw_p.decode("utf-8", "ignore"))
                    board_prof["online"] = True
            except Exception as e:
                board_prof = {"online": False, "error": str(e)}
            with STATE_LOCK:
                e2e_list = list(E2E_BENCH_HISTORY)
            n = len(e2e_list)
            avg_stt  = int(sum(x.get("stt_ms", 0) for x in e2e_list) / n) if n else 0
            avg_ttft = int(sum(x.get("ttft_ms", 0) for x in e2e_list) / n) if n else 0
            avg_tts1 = int(sum(x.get("tts_first_ms", 0) for x in e2e_list) / n) if n else 0
            avg_ttfa = int(sum(x.get("ttfa_ms", 0) for x in e2e_list) / n) if n else 0
            self.send_json(200, {
                "ok": True,
                "board": board_prof,
                "gateway_e2e": {
                    "count": n,
                    "avg_stt_ms": avg_stt,
                    "avg_ttft_ms": avg_ttft,
                    "avg_tts_first_ms": avg_tts1,
                    "avg_ttfa_ms": avg_ttfa,
                    "recent": e2e_list[-8:],
                },
            })
            return

        if path == "/api/gw/board_snapshot.jpg":
            try:
                _, ct, raw = board_request("/api/snapshot.jpg", timeout=5)
                self.send_bytes(200, ct or "image/jpeg", raw)
            except Exception as e:
                self.send_json(502, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/screen.jpg":
            try:
                _, ct, raw = board_request("/api/screen.jpg", timeout=4)
                self.send_bytes(200, ct or "image/jpeg", raw)
            except Exception as e:
                self.send_json(502, {"ok": False, "error": str(e)})
            return

        if path.startswith("/assets/"):
            fname = os.path.basename(path)
            fpath = os.path.join(BASE_DIR, "assets", fname)
            if os.path.isfile(fpath):
                ext = os.path.splitext(fname)[1].lower()
                mime = {
                    ".png": "image/png",
                    ".jpg": "image/jpeg",
                    ".jpeg": "image/jpeg",
                    ".webp": "image/webp",
                    ".svg": "image/svg+xml",
                }.get(ext, "application/octet-stream")
                with open(fpath, "rb") as f:
                    self.send_bytes(200, mime, f.read())
                return
            self.send_json(404, {"error": "asset not found"})
            return

        if path.startswith("/captures/"):
            fname = os.path.basename(path)
            fpath = os.path.join(CAPTURE_DIR, fname)
            if os.path.isfile(fpath):
                with open(fpath, "rb") as f:
                    self.send_bytes(200, "image/jpeg", f.read())
                return
            self.send_json(404, {"error": "capture not found"})
            return

        # 12. Jarvis Proactive OS (4-Device Scene Macros, Long-Term Memory, Watchers, Presence, Confirm & Telemetry)
        if path == "/api/gw/scene":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                res = pos.get_proactive_os().run_scene(body.get("scene", ""), body.get("source", "web"))
                self.send_json(200 if res.get("ok") else 400, res)
            except Exception as e:
                self.send_json(500, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/confirm":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                res = pos.get_proactive_os().confirm_action(body.get("confirm_id", ""), bool(body.get("approved", False)))
                self.send_json(200 if res.get("ok") else 400, res)
            except Exception as e:
                self.send_json(500, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/event":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                res = pos.get_proactive_os().handle_presence_event(body.get("event", ""), int(body.get("face_id", 0) or 0))
                self.send_json(200 if res.get("ok") else 400, res)
            except Exception as e:
                self.send_json(500, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/memory":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                act = body.get("action", "add")
                eng = pos.get_proactive_os()
                if act == "delete":
                    eng.delete_memory(body.get("id", 0))
                else:
                    eng.add_memory(body.get("fact", ""), body.get("category", "习惯"))
                self.send_json(200, {"ok": True, "memories": eng.list_memories()})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/watcher":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                act = body.get("action", "add")
                eng = pos.get_proactive_os()
                if act == "delete":
                    eng.delete_watcher(body.get("id", 0))
                else:
                    eng.add_watcher(
                        body.get("kind", "timer"),
                        body.get("name", "提醒"),
                        body.get("target", ""),
                        body.get("delay_min", 10),
                    )
                self.send_json(200, {"ok": True, "watchers": eng.list_watchers()})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/settings":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                st = pos.get_proactive_os().update_settings(body)
                self.send_json(200, {"ok": True, "settings": st})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/notify":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                ok = pos.get_proactive_os().notify_board(
                    body.get("title", "小P 提醒"),
                    body.get("message", ""),
                    body.get("type", "info"),
                )
                self.send_json(200, {"ok": True, "board_delivered": ok})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        self.send_json(404, {"error": "not found"})

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        qs = urllib.parse.parse_qs(parsed.query)
        if path in ("/api/gw/player-owner", "/api/gw/browser-media"):
            if self.client_address[0] != "127.0.0.1" or self.headers.get("Origin", "http://" + self.headers["Host"]) != "http://" + self.headers["Host"]:
                self.send_json(403, {"error": "请使用本机控制台"})
                return
            self.read_body()
            sid = qs.get("sid", [""])[0]
            action = qs.get("action", [""])[0]
            global PLAYER_OWNER, PLAYER_EXPIRES
            with STATE_LOCK:
                valid = re.fullmatch("[0-9a-f]{8}", sid) and (sid == PLAYER_OWNER or time.monotonic() >= PLAYER_EXPIRES)
                if valid and path.endswith("player-owner") and action in ("hold", "release"):
                    PLAYER_OWNER = sid
                    PLAYER_EXPIRES = time.monotonic() + (15 if action == "hold" else 0)
                else:
                    valid = valid and sid == PLAYER_OWNER and time.monotonic() < PLAYER_EXPIRES and path.endswith("browser-media")
            if not valid:
                self.send_json(409, {"error": "另一控制台正在播放，或连接已过期"})
                return
            if path.endswith("player-owner"):
                self.send_json(200, {"ok": True})
                return
            browser = qs.get("browser", [""])[0]
            if action not in ("toggle", "prev", "next", "pause", "resume") or browser not in ("edge", "chrome"):
                self.send_json(400, {"error": "不支持的媒体操作"})
                return
            try:
                result = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "RemoteSigned", "-File",
                                         os.path.join(BASE_DIR, "browser-media.ps1"), browser, action],
                                        capture_output=True, timeout=6, creationflags=subprocess.CREATE_NO_WINDOW)
                messages = {2: "请先在该浏览器播放歌曲", 3: "此网页没有提供这个媒体操作。切歌请使用支持上一首和下一首的播放列表。",
                            4: "发现多个浏览器媒体会话，请关闭其他播放中的页面后重试"}
                self.send_json(200 if result.returncode == 0 else 409, {"ok": True} if result.returncode == 0 else {"error": messages.get(result.returncode, "浏览器播放器未接受操作")})
            except (OSError, subprocess.TimeoutExpired):
                self.send_json(503, {"error": "Windows 媒体服务未响应"})
            return
        if path == "/api/gw/tab-audio":
            origin = self.headers.get("Origin")
            if origin and origin != "http://" + self.headers.get("Host", ""):
                self.close_connection = True
                self.send_json(403, {"error": "请从小P控制台切换音频"})
                return
            action = qs.get("action", [""])[0]
            sid = qs.get("sid", [""])[0]
            length = self.headers.get("Content-Length", "0")
            valid_lengths = {str(n) for n in range(4096, 32769, 4096)} if action == "pcm" else {"0"}
            if action not in ("start", "stop", "pcm") or not re.fullmatch("[0-9a-f]{8}", sid) or length not in valid_lengths:
                self.close_connection = True
                self.send_json(400, {"error": "音频数据格式错误"})
                return
            try:
                status, _, _ = board_request(
                    f"/api/audio/stream?action={action}&sid={sid}",
                    method="POST", raw_body=self.read_body(), timeout=4, keep_alive=True)
                error = "开发板需要更新音频固件" if status == 404 else "板子正在使用或播放连接已中断"
                self.send_json(status, {"ok": True} if status == 200 else {"error": error})
            except (OSError, http.client.HTTPException):
                self.send_json(502, {"error": "无法连接开发板"})
            return
        raw = self.read_body()

        # 1. OpenAI-compatible Chat Completions (called by ESP32-P4)
        if path == "/v1/chat/completions":
            try:
                req_json = json.loads(raw.decode("utf-8"))
            except Exception:
                self.send_json(400, {"error": {"message": "Invalid JSON"}})
                return

            user_text = ""
            img_url = ""
            aud_url = ""
            for m in reversed(req_json.get("messages", [])):
                if m.get("role") == "user":
                    c = m.get("content", "")
                    if isinstance(c, str):
                        user_text = c
                    elif isinstance(c, list):
                        for p in c:
                            ptype = p.get("type")
                            if ptype == "text":
                                user_text += p.get("text", "")
                            elif ptype == "image_url":
                                img_url = (p.get("image_url") or {}).get("url", "")
                            elif ptype == "input_audio":
                                aud_url = (p.get("input_audio") or {}).get("data", "")
                    break

            status, resp_json, _, _, _ = run_multimodal_turn(
                user_text=user_text.strip(),
                img_data_url=img_url,
                aud_data_url=aud_url,
                source="ESP32-P4 大屏",
                use_memory=True,
            )
            self.send_json(status, resp_json)
            return

        # 2. OpenAI-compatible Speech-to-Text (with ultra-fast offline wake check + 18s active window)
        if path == "/v1/audio/transcriptions":
            wav_bytes = extract_multipart_file(raw, self.headers.get("Content-Type", ""))
            if not wav_bytes:
                self.send_json(400, {"error": {"message": "No WAV audio file received"}})
                return
            hf = (qs.get("handsfree", ["0"])[0] == "1")
            status, resp_json = transcribe_wav_fast(wav_bytes, handsfree=hf)
            self.send_json(status, resp_json)
            return

        # 2b. Single-Pass Chunked Streaming Voice Pipeline (WAV -> TLV META + TEXT_DELTA + 16kHz PCM + DONE!)
        if path == "/v1/audio/chat_stream":
            ct = self.headers.get("Content-Type", "")
            wav_bytes = raw if ("audio/wav" in ct or raw[:4] == b"RIFF") else extract_multipart_file(raw, ct)
            if not wav_bytes:
                self.send_json(400, {"error": {"message": "No WAV audio received"}})
                return
            hf = (qs.get("handsfree", ["0"])[0] == "1")
            handle_streaming_voice_turn(self, wav_bytes, handsfree=hf)
            return

        # 2c. Live End-to-End Streaming Voice Benchmark (1-click Spring Recruitment Demo!)
        if path == "/api/gw/benchmark":
            res = run_live_e2e_benchmark()
            self.send_json(200 if res.get("ok") else 500, res)
            return

        # 3. OpenAI-compatible Warm Local TTS (~15ms!) -> 16kHz WAV for ESP32-P4 8-ohm speaker
        if path == "/v1/audio/speech":
            try:
                req_json = json.loads(raw.decode("utf-8"))
            except Exception:
                self.send_json(400, {"error": {"message": "Invalid JSON"}})
                return
            with STATE_LOCK:
                tts_en = CONFIG.get("tts_enabled", True)
                tts_rate = CONFIG.get("tts_rate", 2)
            if not tts_en:
                self.send_json(400, {"error": {"message": "PC TTS disabled"}})
                return
            text = req_json.get("input", "")
            wav = synthesize_windows_wav(text, rate=tts_rate)
            if len(wav) > 64:
                self.send_bytes(200, "audio/wav", wav)
            else:
                self.send_json(500, {"error": {"message": "Windows TTS failed"}})
            return

        # 4. Save Gateway + DeepSeek + Voice config
        if path == "/api/gw/config":
            try:
                body = json.loads(raw.decode("utf-8"))
            except Exception:
                self.send_json(400, {"ok": False})
                return
            with STATE_LOCK:
                for k in (
                    "cloud_chat_url", "cloud_model", "reasoning_effort",
                    "stt_chat_url", "cloud_stt_model", "board_ip",
                    "system_prompt", "wake_words", "wake_greeting", "control_target",
                    "engine_mode", "muse_vm_id",
                ):
                    if k in body and isinstance(body[k], str):
                        CONFIG[k] = body[k].strip()
                if "muse_sdk_token" in body and body["muse_sdk_token"] and body["muse_sdk_token"] != "__KEEP__":
                    CONFIG["muse_sdk_token"] = body["muse_sdk_token"].strip()
                if "cloud_api_key" in body and body["cloud_api_key"] and body["cloud_api_key"] != "__KEEP__":
                    CONFIG["cloud_api_key"] = body["cloud_api_key"].strip()
                if "stt_api_key" in body and body["stt_api_key"] and body["stt_api_key"] != "__KEEP__":
                    CONFIG["stt_api_key"] = body["stt_api_key"].strip()
                for k in ("memory_turns", "tts_rate", "max_tokens"):
                    if k in body:
                        CONFIG[k] = int(body[k])
                for k in ("tts_enabled", "enable_thinking", "agent_tools_enabled", "wake_word_filter", "local_stt_enabled"):
                    if k in body:
                        CONFIG[k] = bool(body[k])
                save_config(CONFIG)
                mb.get_muse_bridge().configure(CONFIG.get("muse_sdk_token", ""), CONFIG.get("muse_vm_id", ""))
            self.send_json(200, {"ok": True})
            return

        # 4b. Lightweight 3-gear control target endpoint for ESP32-P4 screen button
        if path == "/api/gw/target":
            t = ""
            qs = urllib.parse.parse_qs(parsed.query)
            if "target" in qs and qs["target"]:
                t = qs["target"][0].strip().lower()
            elif raw:
                try:
                    t = (json.loads(raw.decode("utf-8")).get("target") or "").strip().lower()
                except Exception:
                    pass
            if t in ("pc", "phone", "auto"):
                with STATE_LOCK:
                    CONFIG["control_target"] = t
                    save_config(CONFIG)
                print(f"[TARGET] ESP32-P4 switched control gear -> {t}")
                self.send_json(200, {"ok": True, "control_target": t})
            else:
                self.send_json(400, {"ok": False, "error": "invalid target"})
            return

        # 4c. Lightweight XiaoP <-> Meta Muse engine switch endpoint for ESP32-P4 screen button
        if path == "/api/gw/engine":
            eng = ""
            qs = urllib.parse.parse_qs(parsed.query)
            if "engine" in qs and qs["engine"]:
                eng = qs["engine"][0].strip().lower()
            elif raw:
                try:
                    eng = (json.loads(raw.decode("utf-8")).get("engine") or "").strip().lower()
                except Exception:
                    pass
            if eng in ("xiaop", "muse"):
                with STATE_LOCK:
                    CONFIG["engine_mode"] = eng
                    save_config(CONFIG)
                print(f"[ENGINE] Switched AI engine -> {eng}")
                self.send_json(200, {"ok": True, "engine_mode": eng, "muse": mb.get_muse_bridge().get_status()})
            else:
                self.send_json(400, {"ok": False, "error": "invalid engine"})
            return

        # 4d. Xiaozhi JSON-RPC 2.0 MCP Hub Proxy (Web Console / External MCP -> ESP32-P4 /mcp)
        if path == "/api/gw/mcp/call":
            try:
                req = json.loads(raw.decode("utf-8")) if raw else {}
                tname = (req.get("name") or req.get("tool_name") or "").strip()
                targs = req.get("arguments") if isinstance(req.get("arguments"), dict) else {}
                if not tname:
                    self.send_json(400, {"ok": False, "error": "missing tool name"})
                    return
                ok, j = board_mcp_rpc("tools/call", {"name": tname, "arguments": targs}, timeout=6)
                txt = ""
                if ok and isinstance(j, dict):
                    c = ((j.get("result") or {}).get("content") or [])
                    if c and isinstance(c[0], dict):
                        txt = c[0].get("text", "")
                self.send_json(200 if ok else 502, {"ok": ok, "text": txt, "rpc": j})
            except Exception as e:
                self.send_json(502, {"ok": False, "error": f"ESP32-P4 离线或 MCP 调用失败: {e}"})
            return

        # 4c-2. Meta Muse BLE Pairing Relay (PC SetupController <-> ESP32-P4 NimBLE)
        if path == "/api/muse/ble/start":
            tok = CONFIG.get("muse_sdk_token", "").strip()
            ok, info = mb.get_muse_bridge().start_ble_pairing(tok)
            if not ok:
                self.send_json(400, {"ok": False, "error": info})
                return
            ble_name = info.get("ble_name", "MuseGadget-P40001")
            lan_ip = detect_lan_ip(CONFIG.get("board_ip", "172.20.10.2"))
            gw_url = f"http://{lan_ip}:{PORT}"
            board_res = {}
            try:
                qs_b = urllib.parse.urlencode({"name": ble_name, "gw": gw_url})
                st, _, rb = board_request(f"/api/muse/ble/start?{qs_b}", method="POST", raw_body=b"", timeout=6)
                board_res = json.loads(rb.decode("utf-8", "ignore")) if rb else {"status": st}
            except Exception as e:
                board_res = {"ok": False, "error": f"通知开发板开蓝牙失败: {e}"}
            self.send_json(200, {"ok": bool(board_res.get("ok", False)), "ble": info, "board": board_res})
            return

        if path == "/api/muse/ble/stop":
            mb.get_muse_bridge().stop_ble_pairing()
            try:
                board_request("/api/muse/ble/stop", method="POST", raw_body=b"", timeout=4)
            except Exception:
                pass
            self.send_json(200, {"ok": True})
            return

        if path == "/api/muse/ble/rx":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                pkt = base64.b64decode(body.get("data", "")) if body.get("data") else b""
                mtu = int(body.get("mtu", 185) or 185)
                if pkt:
                    mb.get_muse_bridge().ble_rx(pkt, mtu=mtu)
                # Immediately return any fast TX reply packets if already queued
                tx = mb.get_muse_bridge().ble_poll_tx(wait_s=0.12)
                self.send_json(200, {"ok": True, **tx})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/muse/ble/disconnect":
            mb.get_muse_bridge().ble_disconnect()
            self.send_json(200, {"ok": True})
            return

        # 4d. Remote virtual touch / key proxy for ESP32-P4 Screen Mirror in Web Console
        if path == "/api/gw/touch":
            try:
                qs_str = parsed.query or ""
                st, _, b = board_request(f"/api/touch?{qs_str}", method="POST", raw_body=b"", timeout=3)
                self.send_json(st, {"ok": st == 200})
            except Exception as e:
                self.send_json(502, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/key":
            try:
                qs_str = parsed.query or ""
                st, _, b = board_request(f"/api/key?{qs_str}", method="POST", raw_body=b"", timeout=3)
                self.send_json(st, {"ok": st == 200})
            except Exception as e:
                self.send_json(502, {"ok": False, "error": str(e)})
            return

        # 5. Direct PC Web Console Chat
        if path == "/api/gw/chat":
            try:
                body = json.loads(raw.decode("utf-8"))
            except Exception:
                self.send_json(400, {"ok": False})
                return
            prompt = (body.get("prompt") or "").strip()
            with_board_cam = bool(body.get("with_board_cam", False))
            push_to_board = bool(body.get("push_to_board", True))

            img_data_url = ""
            if with_board_cam:
                try:
                    _, _, jpg = board_request("/api/live.jpg?sfx=1", method="GET", timeout=8)
                    if len(jpg) > 256:
                        img_data_url = "data:image/jpeg;base64," + base64.b64encode(jpg).decode("ascii")
                except Exception as e:
                    print("[WARN] Could not grab board live photo:", e)

            status, resp_json, lat_ms, image_file, tools_used = run_multimodal_turn(
                user_text=prompt or "请描述摄像头画面里看到了什么。",
                img_data_url=img_data_url,
                source="电脑网页",
                use_memory=True,
            )
            reply = extract_reply_text(resp_json) if 200 <= status < 300 else ""
            if push_to_board and reply:
                try:
                    short_msg = reply.replace("\n", " ")[:55]
                    q = urllib.parse.urlencode({"msg": short_msg})
                    board_request(f"/api/control?{q}", method="POST", timeout=3)
                except Exception:
                    pass
            self.send_json(
                200,
                {
                    "ok": 200 <= status < 300,
                    "status": status,
                    "reply": reply,
                    "latency_ms": lat_ms,
                    "image_file": image_file,
                    "tools": tools_used,
                },
            )
            return

        # 6. Music Player Controls (PC speakers / ESP32-P4 8-ohm speaker / Online search)
        if path == "/api/gw/music":
            try:
                body = json.loads(raw.decode("utf-8"))
            except Exception:
                self.send_json(400, {"ok": False})
                return
            eng = me.get_music_engine()
            act = (body.get("action") or "play").lower()
            if act == "play":
                msg = eng.play(
                    query=body.get("query", ""),
                    target=body.get("target", "pc"),
                    idx=body.get("idx"),
                    board_push_fn=push_wav_to_board,
                )
            else:
                msg = eng.control(act, body.get("value"))
            self.send_json(200, {"ok": True, "msg": msg, "music": eng.get_state()})
            return

        # 7. Clear conversation memory
        if path == "/api/gw/clear":
            with STATE_LOCK:
                HISTORY.clear()
            self.send_json(200, {"ok": True})
            return

        # 8. One-click bind ESP32-P4 to PC Gateway
        if path == "/api/gw/bind_board":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
            except Exception:
                body = {}
            mode = body.get("mode", "gateway")
            with STATE_LOCK:
                cfg = dict(CONFIG)
            lan_ip = detect_lan_ip(cfg.get("board_ip", "172.20.10.2"))

            if mode == "gateway":
                board_cfg = {
                    "chat_url": f"http://{lan_ip}:{PORT}/v1/chat/completions",
                    "model": cfg.get("cloud_model", "deepseek-flash"),
                    "api_key": "__KEEP__",
                    "stt_url": f"http://{lan_ip}:{PORT}/v1/audio/transcriptions",
                    "stt_model": "pc-gateway-stt",
                    "tts_url": f"http://{lan_ip}:{PORT}/v1/audio/speech" if cfg.get("tts_enabled", True) else "",
                    "tts_model": "win-zh-tts",
                    "tts_voice": "Huihui",
                    "native_audio": False,
                    "auto_speak": bool(cfg.get("tts_enabled", True)),
                }
            else:
                board_cfg = {
                    "chat_url": cfg.get("cloud_chat_url", DEFAULT_CONFIG["cloud_chat_url"]),
                    "model": cfg.get("cloud_model", "deepseek-flash"),
                    "api_key": cfg.get("cloud_api_key") or "__KEEP__",
                    "stt_url": "",
                    "stt_model": "",
                    "tts_url": "",
                    "tts_model": "",
                    "tts_voice": "",
                    "native_audio": False,
                    "auto_speak": False,
                }
            try:
                st, _, resp = board_request("/api/ai/config", method="POST", json_body=board_cfg, timeout=6)
                self.send_json(200, {"ok": st == 200, "mode": mode, "lan_ip": lan_ip, "board_resp": resp.decode("utf-8", "replace")})
            except Exception as e:
                self.send_json(502, {"ok": False, "error": f"连接开发板 {cfg['board_ip']} 失败: {e}"})
            return

        # 9. Toggle ESP32-P4 Hands-Free Auto-Voice Wakeup
        if path == "/api/gw/board_handsfree":
            try:
                body = json.loads(raw.decode("utf-8"))
                en = 1 if body.get("enable") else 0
                board_request(f"/api/ai/handsfree?enable={en}", method="POST", timeout=4)
                self.send_json(200, {"ok": True, "enable": bool(en)})
            except Exception as e:
                self.send_json(502, {"ok": False, "error": str(e)})
            return

        # 10. Forward quick board controls
        if path == "/api/gw/board_ctrl":
            try:
                body = json.loads(raw.decode("utf-8"))
                q = urllib.parse.urlencode({k: v for k, v in body.items() if k in ("mode", "brightness", "msg")})
                board_request(f"/api/control?{q}", method="POST", timeout=4)
                self.send_json(200, {"ok": True})
            except Exception as e:
                self.send_json(502, {"ok": False, "error": str(e)})
            return

        # 11. Forward ESP32-C6 Co-Processor SDIO OTA (.bin) upload to ESP32-P4
        if path == "/api/gw/c6/ota":
            if not raw or len(raw) < 65536 or len(raw) > 3 * 1024 * 1024:
                self.send_json(400, {"ok": False, "error": "ESP32-C6 固件大小需在 64KB~3MB 之间"})
                return
            if raw[0] != 0xE9:
                self.send_json(400, {"ok": False, "error": "无效的 ESP32 固件文件（缺少 0xE9 魔数头）"})
                return
            try:
                st, _, resp = board_request(
                    "/api/c6/ota",
                    method="POST",
                    raw_body=raw,
                    content_type="application/octet-stream",
                    timeout=180,
                )
                try:
                    data = json.loads(resp.decode("utf-8", "replace"))
                except Exception:
                    data = {"ok": (200 <= st < 300), "note": resp.decode("utf-8", "replace")[:200]}
                self.send_json(200 if (200 <= st < 300) else 502, data)
            except Exception as e:
                self.send_json(502, {"ok": False, "error": f"转发 C6 OTA 到 ESP32-P4 失败: {e}"})
            return

        # 12. Jarvis Proactive OS (4-Device Scene Macros, Long-Term Memory, Watchers, Presence, Confirm & Telemetry)
        if path == "/api/gw/scene":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                res = pos.get_proactive_os().run_scene(body.get("scene", ""), body.get("source", "web"))
                self.send_json(200 if res.get("ok") else 400, res)
            except Exception as e:
                self.send_json(500, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/confirm":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                res = pos.get_proactive_os().confirm_action(body.get("confirm_id", ""), bool(body.get("approved", False)))
                self.send_json(200 if res.get("ok") else 400, res)
            except Exception as e:
                self.send_json(500, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/event":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                res = pos.get_proactive_os().handle_presence_event(body.get("event", ""), int(body.get("face_id", 0) or 0))
                self.send_json(200 if res.get("ok") else 400, res)
            except Exception as e:
                self.send_json(500, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/memory":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                act = body.get("action", "add")
                eng = pos.get_proactive_os()
                if act == "delete":
                    eng.delete_memory(body.get("id", 0))
                else:
                    eng.add_memory(body.get("fact", ""), body.get("category", "习惯"))
                self.send_json(200, {"ok": True, "memories": eng.list_memories()})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/watcher":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                act = body.get("action", "add")
                eng = pos.get_proactive_os()
                if act == "delete":
                    eng.delete_watcher(body.get("id", 0))
                else:
                    eng.add_watcher(
                        body.get("kind", "timer"),
                        body.get("name", "提醒"),
                        body.get("target", ""),
                        body.get("delay_min", 10),
                    )
                self.send_json(200, {"ok": True, "watchers": eng.list_watchers()})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/settings":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                st = pos.get_proactive_os().update_settings(body)
                self.send_json(200, {"ok": True, "settings": st})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        if path == "/api/gw/proactive/notify":
            try:
                body = json.loads(raw.decode("utf-8")) if raw else {}
                ok = pos.get_proactive_os().notify_board(
                    body.get("title", "小P 提醒"),
                    body.get("message", ""),
                    body.get("type", "info"),
                )
                self.send_json(200, {"ok": True, "board_delivered": ok})
            except Exception as e:
                self.send_json(400, {"ok": False, "error": str(e)})
            return

        self.send_json(404, {"error": "not found"})


def existing_gateway(port):
    # Older gateway versions also serve this control page.
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=2)
    try:
        conn.request("GET", "/index.html", headers={"Connection": "close"})
        response = conn.getresponse()
        return response.status == 200 and b"P4-Jarvis" in response.read(131072)[:1024]
    except (OSError, http.client.HTTPException):
        return False
    finally:
        conn.close()


class GatewayServer(ThreadingHTTPServer):
    def server_bind(self):
        if os.name == "nt":
            self.allow_reuse_address = False
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        super().server_bind()


def _handle_muse_gadget_command(cmd, params, timeout=None):
    """Execute official Meta Muse `link.invoke` commands directly on this Windows PC & Huawei MatePad Pro."""
    print(f"[MUSE-CMD] -> {cmd}({json.dumps(params, ensure_ascii=False)})")
    with STATE_LOCK:
        cfg = dict(CONFIG)
    try:
        if cmd == "pc.control":
            res, _, _ = execute_agent_tool("control_pc", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "pc.play_douyin":
            q = (params.get("query") or "").strip()
            if q:
                url = "https://www.douyin.com/search/" + urllib.parse.quote(q)
                res, _, _ = execute_agent_tool("control_pc", {"action": "open_url", "target": url}, cfg)
                return {"ok": True, "result": f"已在用户电脑浏览器打开抖音并搜索「{q}」({res})"}
            res, _, _ = execute_agent_tool("control_pc", {"action": "open_app", "target": "抖音"}, cfg)
            return {"ok": True, "result": f"已在用户电脑打开抖音 ({res})"}

        if cmd == "pc.play_bilibili":
            q = (params.get("query") or "").strip()
            if not q:
                res, _, _ = execute_agent_tool("control_pc", {"action": "open_url", "target": "https://www.bilibili.com"}, cfg)
                return {"ok": True, "result": res}
            bvs = aa.fetch_bilibili_bvs(q, limit=3)
            if bvs:
                url = f"https://www.bilibili.com/video/{bvs[0]}/"
                res, _, _ = execute_agent_tool("control_pc", {"action": "open_url", "target": url}, cfg)
                return {"ok": True, "result": f"已在用户电脑浏览器直接打开并播放 B站视频 ({url}, {res})"}
            url = "https://search.bilibili.com/all?keyword=" + urllib.parse.quote(q)
            res, _, _ = execute_agent_tool("control_pc", {"action": "open_url", "target": url}, cfg)
            return {"ok": True, "result": f"已在用户电脑浏览器打开 B站搜索「{q}」({res})"}

        if cmd == "pc.wechat_send":
            res, _, _ = execute_agent_tool("wechat_send", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "pc.wechat_call":
            res, _, _ = execute_agent_tool("wechat_call", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "tablet.control":
            act = (params.get("action") or "").strip()
            tgt = (params.get("target") or "").strip()
            if act == "search_bilibili_play" and tgt:
                res = aa.tool_control_phone("play_bilibili", tgt)
                return {"ok": True, "result": res}
            res, _, _ = execute_agent_tool("control_phone", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "pc.music":
            res, _, _ = execute_agent_tool("play_music", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "pc.weather":
            res, _, _ = execute_agent_tool("get_weather", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "pc.see_screen":
            q = (params.get("question") or "请详细列出当前电脑屏幕打开的页面、所有可见商品名称与价格、规格选项以及【加入购物车】等关键按钮的位置和状态。").strip()
            push_board_stage(cfg, "正在识别电脑屏幕商品中...", state=2)
            durl, _, msg = ta.tool_capture_pc_screen(save_capture_bytes)
            if not durl:
                return {"ok": False, "error": f"截屏失败: {msg}"}
            vis_desc, eye_src = describe_image_with_vision_eye(durl, q, cfg)
            return {"ok": True, "result": vis_desc or msg, "eye": eye_src}

        if cmd == "pc.autonomous_task":
            task_desc = (params.get("task") or "").strip()
            if not task_desc:
                return {"ok": False, "error": "缺少 task 描述"}
            push_board_stage(cfg, "正在自主视觉操控电脑执行任务中...", state=2)
            with STATE_LOCK:
                old_eng = CONFIG.get("engine_mode")
                old_url = CONFIG.get("cloud_chat_url")
                old_mod = CONFIG.get("cloud_model")
                CONFIG["engine_mode"] = "xiaop"
                CONFIG["cloud_chat_url"] = "https://api.deepseek.com/chat/completions"
                CONFIG["cloud_model"] = "deepseek-flash"
            try:
                st_sub, rj_sub, _, _, sub_tools = run_multimodal_turn(
                    task_desc, source="Muse视觉执行", use_memory=False
                )
            finally:
                with STATE_LOCK:
                    CONFIG["engine_mode"] = old_eng
                    CONFIG["cloud_chat_url"] = old_url
                    CONFIG["cloud_model"] = old_mod
            reply_sub = extract_reply_text(rj_sub) if isinstance(rj_sub, dict) else ""
            return {"ok": (200 <= st_sub < 300), "result": reply_sub or "已完成多步视觉操作。", "tools": sub_tools}

        if cmd == "pc.vision_click":
            desc = (params.get("target_description") or "").strip()
            dbl = bool(params.get("double_click", False))
            push_board_stage(cfg, _describe_tool_stage("pc.vision_click", params), state=2)
            durl, _, msg = ta.tool_capture_pc_screen(save_capture_bytes)
            if not durl:
                return {"ok": False, "error": f"截屏失败: {msg}"}
            # CRITICAL FIX: Use the EXACT screenshot dimensions (ta.LAST_SCREEN_SIZE = 1280x800),
            # NOT physical GetSystemMetrics (2560x1600), because control_pc(click) scales from LAST_SCREEN_SIZE!
            sw = int(ta.LAST_SCREEN_SIZE[0] or 1280)
            sh = int(ta.LAST_SCREEN_SIZE[1] or 800)
            loc = locate_ui_icon_via_vision(durl, sw, sh, desc, cfg)
            if loc and isinstance(loc, (tuple, list)) and len(loc) == 2:
                cx, cy = int(loc[0]), int(loc[1])
                act = "double_click" if dbl else "click"
                res, _, _ = execute_agent_tool("control_pc", {"action": act, "x": cx, "y": cy}, cfg, user_text=desc)
                return {"ok": True, "result": f"已通过视觉定位到「{desc}」({cx}, {cy})/{sw}x{sh} 并执行点击 ({res})"}
            return {"ok": False, "error": f"当前电脑屏幕上未找到「{desc}」"}

        if cmd == "board.mcp":
            res, _, _ = execute_agent_tool("board_mcp", params, cfg)
            return {"ok": True, "result": res}

        if cmd == "board.control":
            res, _, _ = execute_agent_tool("control_board", params, cfg)
            return {"ok": True, "result": res}

        return {"ok": False, "error": f"Unknown command: {cmd}"}
    except Exception as e:
        return {"ok": False, "error": str(e)}


E2E_BENCH_HISTORY = []


def _record_e2e_entry(entry):
    with STATE_LOCK:
        E2E_BENCH_HISTORY.append(entry)
        if len(E2E_BENCH_HISTORY) > 20:
            del E2E_BENCH_HISTORY[:-20]


def _wav_to_pcm16_16k(wav_bytes):
    if not wav_bytes or len(wav_bytes) < 48:
        return b""
    if wav_bytes[:4] == b"RIFF" and wav_bytes[8:12] == b"WAVE":
        pos = 12
        n = len(wav_bytes)
        while pos + 8 <= n:
            cid = wav_bytes[pos:pos + 4]
            csz = struct.unpack_from("<I", wav_bytes, pos + 4)[0]
            pos += 8
            if cid == b"data":
                pcm = wav_bytes[pos:pos + csz]
                return pcm[:len(pcm) & ~1]
            pos += csz + (csz & 1)
    return wav_bytes[:len(wav_bytes) & ~1]


def _write_chunked_tlv(wfile, ftype, payload):
    if isinstance(payload, str):
        payload = payload.encode("utf-8")
    elif not isinstance(payload, (bytes, bytearray)):
        payload = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    frame = struct.pack("<BI", ftype & 0xFF, len(payload)) + payload
    chunk = f"{len(frame):x}\r\n".encode("ascii") + frame + b"\r\n"
    wfile.write(chunk)
    wfile.flush()


def _send_pcm_chunks(wfile, pcm_bytes, chunk_size=8192):
    for i in range(0, len(pcm_bytes), chunk_size):
        seg = pcm_bytes[i:i + chunk_size]
        if len(seg) >= 2:
            _write_chunked_tlv(wfile, 0x03, seg[:len(seg) & ~1])


def _needs_tool_or_control(user_text, cfg):
    if (cfg.get("engine_mode") or "xiaop").strip().lower() == "muse":
        return True
    if not cfg.get("agent_tools_enabled", True):
        return False
    t = (user_text or "").strip()
    tool_kw = (
        "打开", "关闭", "关掉", "退出", "搜索", "搜一下", "查一下", "天气", "气温", "新闻",
        "微信", "QQ", "qq", "淘宝", "京东", "抖音", "哔哩", "B站", "b站", "播放", "听歌", "放一首",
        "拍照", "拍张", "看屏幕", "看看", "桌面", "音量", "亮度", "返回", "切到", "切回", "切换",
        "模式", "提醒", "哨兵", "记住", "几点", "星期", "日期", "购物", "买", "打电话", "发消息",
        "平板", "电脑", "上一个", "下一个", "暂停", "继续", "静音", "锁屏",
    )
    return any(k in t for k in tool_kw)


def _stream_llm_clauses(user_text, cfg, on_delta, on_clause):
    """True SSE token-by-token streaming against local Ollama / OpenAI-compatible LLM,
    flushing each completed clause immediately to TTS so speaker opens in <800ms!"""
    chat_url = cfg.get("cloud_chat_url", DEFAULT_CONFIG["cloud_chat_url"])
    model = cfg.get("cloud_model", DEFAULT_CONFIG["cloud_model"])
    api_key = cfg.get("cloud_api_key", "")
    msgs = build_cloud_messages(user_text, "", "", cfg, use_memory=True)

    payload = {
        "model": model,
        "messages": msgs,
        "stream": True,
        "temperature": 0.6,
        "max_tokens": min(int(cfg.get("max_tokens", 512) or 512), 512),
    }
    if "127.0.0.1:11434" in chat_url or "localhost:11434" in chat_url:
        payload["keep_alive"] = "30m"

    u = urllib.parse.urlparse(chat_url)
    is_https = (u.scheme == "https")
    host = u.hostname
    port = u.port or (443 if is_https else 80)
    req_path = u.path or "/v1/chat/completions"
    if u.query:
        req_path += "?" + u.query

    headers = {"Content-Type": "application/json", "Accept": "text/event-stream"}
    if api_key and not ("127.0.0.1:11434" in chat_url or "localhost:11434" in chat_url):
        headers["Authorization"] = f"Bearer {api_key}"

    conn = (
        http.client.HTTPSConnection(host, port, timeout=35, context=_SSL_CTX)
        if is_https
        else http.client.HTTPConnection(host, port, timeout=35)
    )
    t_llm0 = time.time()
    ttft_ms = 0
    full_reply = []
    clause_buf = ""
    try:
        conn.request("POST", req_path, body=json.dumps(payload, ensure_ascii=False).encode("utf-8"), headers=headers)
        resp = conn.getresponse()
        if resp.status != 200:
            return None, 0, int((time.time() - t_llm0) * 1000)

        while True:
            raw_line = resp.readline()
            if not raw_line:
                break
            line = raw_line.decode("utf-8", "ignore").strip()
            if not line or not line.startswith("data:"):
                continue
            data_str = line[5:].strip()
            if data_str == "[DONE]":
                break
            try:
                chunk = json.loads(data_str)
            except Exception:
                continue
            choices = chunk.get("choices") or []
            if not choices:
                continue
            delta = (choices[0].get("delta") or {}).get("content") or ""
            if not delta:
                continue
            if ttft_ms == 0:
                ttft_ms = int((time.time() - t_llm0) * 1000)
            full_reply.append(delta)
            clause_buf += delta
            if on_delta:
                on_delta(delta)

            # Flush clause as soon as natural punctuation arrives -> minimal TTFA!
            split_idx = -1
            for sep in ("。", "！", "？", "；", "\n", "!", "?"):
                p = clause_buf.find(sep)
                if p != -1 and (split_idx == -1 or p < split_idx):
                    split_idx = p
            if split_idx == -1 and len(clause_buf) >= 10:
                for sep in ("，", ",", "：", ":"):
                    p = clause_buf.find(sep)
                    if p != -1 and p >= 6:
                        split_idx = p
                        break
            if split_idx != -1:
                ready = clause_buf[:split_idx + 1].strip()
                clause_buf = clause_buf[split_idx + 1:]
                if ready and on_clause:
                    on_clause(ready)

        tail = clause_buf.strip()
        if tail and on_clause:
            on_clause(tail)
        text = "".join(full_reply).strip()
        llm_ms = int((time.time() - t_llm0) * 1000)
        if text:
            append_history("ESP32-P4 大屏", "user", user_text)
            append_history("ESP32-P4 大屏", "assistant", text, model=model + "(流式)", latency_ms=llm_ms)
        return text, ttft_ms, llm_ms
    finally:
        try:
            conn.close()
        except Exception:
            pass


def handle_streaming_voice_turn(handler, wav_bytes, handsfree=False):
    t0 = time.time()
    with STATE_LOCK:
        cfg = dict(CONFIG)
    tts_en = bool(cfg.get("tts_enabled", True))
    tts_rate = int(cfg.get("tts_rate", 2))

    # Send HTTP/1.1 chunked binary TLV header immediately
    handler.close_connection = True
    handler.wfile.write(
        b"HTTP/1.1 200 OK\r\n"
        b"Content-Type: application/octet-stream\r\n"
        b"Transfer-Encoding: chunked\r\n"
        b"Connection: close\r\n"
        b"Cache-Control: no-cache\r\n\r\n"
    )
    handler.wfile.flush()

    try:
        # Stage 1: Ultra-fast Local SenseVoice STT (~100ms)
        t_stt0 = time.time()
        st_stt, stt_j = transcribe_wav_fast(wav_bytes, handsfree=handsfree)
        stt_ms = int((time.time() - t_stt0) * 1000)
        prompt = (stt_j.get("text") or "").strip() if st_stt == 200 else ""

        if handsfree and (prompt == "__IGNORE__" or not prompt):
            _write_chunked_tlv(handler.wfile, 0x01, {"action": "ignore", "prompt": "", "stt_ms": stt_ms})
            handler.wfile.write(b"0\r\n\r\n")
            handler.wfile.flush()
            return

        if handsfree and prompt == "__WAKE__":
            greet = cfg.get("wake_greeting", "我在呢，请说！")
            _write_chunked_tlv(handler.wfile, 0x01, {"action": "wake", "prompt": "你好，小P", "stt_ms": stt_ms})
            _write_chunked_tlv(handler.wfile, 0x02, greet)
            t_tts0 = time.time()
            pcm = _wav_to_pcm16_16k(synthesize_windows_wav(greet, rate=tts_rate)) if tts_en else b""
            tts1_ms = int((time.time() - t_tts0) * 1000)
            if pcm:
                _send_pcm_chunks(handler.wfile, pcm)
            ttfa_ms = int((time.time() - t0) * 1000)
            _write_chunked_tlv(handler.wfile, 0x04, {
                "reply": greet, "stt_ms": stt_ms, "ttft_ms": 0, "llm_ms": 0,
                "tts_first_ms": tts1_ms, "ttfa_ms": ttfa_ms, "model": "极速唤醒",
            })
            handler.wfile.write(b"0\r\n\r\n")
            handler.wfile.flush()
            _record_e2e_entry({
                "ts": datetime.datetime.now().strftime("%H:%M:%S"),
                "mode": "WAKE-STREAM", "prompt": "你好，小P", "reply": greet,
                "stt_ms": stt_ms, "ttft_ms": 0, "llm_ms": 0, "tts_first_ms": tts1_ms, "ttfa_ms": ttfa_ms,
            })
            return

        if not prompt:
            err_t = "没听清你说的话，请靠近麦克风再试一次。"
            _write_chunked_tlv(handler.wfile, 0x01, {"action": "ok", "prompt": "（未识别）", "stt_ms": stt_ms})
            _write_chunked_tlv(handler.wfile, 0x02, err_t)
            _write_chunked_tlv(handler.wfile, 0x04, {"reply": err_t, "stt_ms": stt_ms, "ttft_ms": 0, "llm_ms": 0, "tts_first_ms": 0, "model": "stt"})
            handler.wfile.write(b"0\r\n\r\n")
            handler.wfile.flush()
            return

        _write_chunked_tlv(handler.wfile, 0x01, {"action": "ok", "prompt": prompt, "stt_ms": stt_ms})

        # Stage 2 + 3: Pipelined Streaming LLM -> Clause-Level PCM TTS
        first_tts_ms = [0]
        ttfa_ms_box = [0]
        model_label = cfg.get("cloud_model", "xiaop-7b")
        mode_tag = "STREAM"

        def _speak_clause(clause_txt):
            if not tts_en or not clause_txt:
                return
            ts0 = time.time()
            pcm = _wav_to_pcm16_16k(synthesize_windows_wav(clause_txt, rate=tts_rate))
            tms = int((time.time() - ts0) * 1000)
            if pcm:
                if first_tts_ms[0] == 0:
                    first_tts_ms[0] = tms
                    ttfa_ms_box[0] = int((time.time() - t0) * 1000)
                _send_pcm_chunks(handler.wfile, pcm)

        reply_text = ""
        ttft_ms = 0
        llm_ms = 0

        if not _needs_tool_or_control(prompt, cfg):
            streamed_reply, ttft_ms, llm_ms = _stream_llm_clauses(
                prompt, cfg,
                on_delta=lambda d: _write_chunked_tlv(handler.wfile, 0x02, d),
                on_clause=_speak_clause,
            )
            if streamed_reply:
                reply_text = streamed_reply

        if not reply_text:
            mode_tag = "AGENT-STREAM"
            t_ag0 = time.time()
            st_m, resp_j, ms_m, _, _ = run_multimodal_turn(
                user_text=prompt, img_data_url="", aud_data_url="",
                source="ESP32-P4 大屏", use_memory=True,
            )
            llm_ms = ms_m or int((time.time() - t_ag0) * 1000)
            ttft_ms = llm_ms
            if st_m == 200 and resp_j.get("choices"):
                reply_text = (resp_j["choices"][0].get("message") or {}).get("content") or ""
            if not reply_text:
                reply_text = "指令已执行完毕。"
            _write_chunked_tlv(handler.wfile, 0x02, reply_text)
            # Split into clauses so first clause streams immediately!
            for seg in re.split(r"(?<=[。！？；\n!?])", reply_text):
                seg = seg.strip()
                if seg:
                    _speak_clause(seg)

        total_ms = int((time.time() - t0) * 1000)
        ttfa = ttfa_ms_box[0] or total_ms
        _write_chunked_tlv(handler.wfile, 0x04, {
            "reply": reply_text,
            "stt_ms": stt_ms,
            "ttft_ms": ttft_ms,
            "llm_ms": llm_ms,
            "tts_first_ms": first_tts_ms[0],
            "ttfa_ms": ttfa,
            "total_ms": total_ms,
            "model": model_label,
        })
        handler.wfile.write(b"0\r\n\r\n")
        handler.wfile.flush()

        _record_e2e_entry({
            "ts": datetime.datetime.now().strftime("%H:%M:%S"),
            "mode": mode_tag, "prompt": prompt, "reply": reply_text,
            "stt_ms": stt_ms, "ttft_ms": ttft_ms, "llm_ms": llm_ms,
            "tts_first_ms": first_tts_ms[0], "ttfa_ms": ttfa, "total_ms": total_ms,
        })
        print(f"[E2E-STREAM] {mode_tag} TTFA={ttfa}ms (ASR={stt_ms}ms TTFT={ttft_ms}ms TTS1={first_tts_ms[0]}ms Total={total_ms}ms) -> {reply_text[:40]}")
    except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
        print("[E2E-STREAM] Client closed stream early (barge-in or cancel)")
    except Exception as e:
        print(f"[E2E-STREAM] Error: {e}")


def run_live_e2e_benchmark():
    """Run a real end-to-end streaming benchmark on local RTX 4060 (TTS->WAV -> SenseVoice ASR -> Stream LLM -> Clause TTS)."""
    try:
        with STATE_LOCK:
            cfg = dict(CONFIG)
        tts_rate = int(cfg.get("tts_rate", 2))
        probe_text = "用一句话简短介绍一下小P智行中控。"
        probe_wav = synthesize_windows_wav(probe_text, rate=tts_rate)
        if len(probe_wav) < 128:
            return {"ok": False, "error": "TTS probe WAV generation failed"}

        t0 = time.time()
        t_stt0 = time.time()
        st_s, stt_j = transcribe_wav_fast(probe_wav, handsfree=False)
        stt_ms = int((time.time() - t_stt0) * 1000)
        prompt = (stt_j.get("text") or "").strip() if st_s == 200 else probe_text
        if not prompt:
            prompt = probe_text

        first_tts_ms = [0]
        ttfa_box = [0]

        def _bench_clause(cl):
            if first_tts_ms[0] == 0 and cl:
                ts0 = time.time()
                pcm = _wav_to_pcm16_16k(synthesize_windows_wav(cl, rate=tts_rate))
                first_tts_ms[0] = int((time.time() - ts0) * 1000)
                if pcm:
                    ttfa_box[0] = int((time.time() - t0) * 1000)

        reply, ttft_ms, llm_ms = _stream_llm_clauses(prompt, cfg, on_delta=None, on_clause=_bench_clause)
        if not reply:
            return {"ok": False, "error": "Streaming LLM returned empty (check Ollama/API)"}

        total_ms = int((time.time() - t0) * 1000)
        ttfa = ttfa_box[0] or (stt_ms + ttft_ms + first_tts_ms[0])
        entry = {
            "ok": True,
            "ts": datetime.datetime.now().strftime("%H:%M:%S"),
            "mode": "BENCH-STREAM",
            "model": cfg.get("cloud_model", "xiaop-7b"),
            "prompt": prompt,
            "reply": reply,
            "stt_ms": stt_ms,
            "ttft_ms": ttft_ms,
            "llm_ms": llm_ms,
            "tts_first_ms": first_tts_ms[0],
            "ttfa_ms": ttfa,
            "total_ms": total_ms,
        }
        _record_e2e_entry(entry)
        return entry
    except Exception as e:
        return {"ok": False, "error": str(e)}


def main(open_ui=False, demo=False):
    global DEMO_MODE
    DEMO_MODE = bool(demo)
    url = f"http://127.0.0.1:{PORT}"
    try:
        server = GatewayServer(("0.0.0.0", PORT), GatewayHandler)
    except OSError as exc:
        if open_ui and existing_gateway(PORT):
            print("XiaoP is already running. Opening its control panel.")
            webbrowser.open(url)
            return
        raise SystemExit(f"Cannot start XiaoP on port {PORT}: {exc}") from exc

    sw.get_speech_worker()
    me.get_music_engine()
    lstt.warmup_async()
    mb.get_muse_bridge().set_command_handler(_handle_muse_gadget_command)
    if CONFIG.get("muse_sdk_token"):
        mb.get_muse_bridge().configure(CONFIG.get("muse_sdk_token", ""), CONFIG.get("muse_vm_id", ""))

    # Attach Jarvis Proactive OS Engine (Telemetry Pusher + SQLite Memory + Watchers + 4-Device Scenes)
    def _pro_get_cfg():
        with STATE_LOCK:
            return dict(CONFIG)

    def _pro_ctrl_pc(action, target):
        res, _, _ = execute_agent_tool("control_pc", {"action": action, "target": target}, _pro_get_cfg())
        return res

    def _pro_ctrl_tab(action, target):
        return aa.tool_control_phone(action, target)

    def _pro_wechat_send(contact, message):
        res, _, _ = execute_agent_tool("wechat_send", {"contact": contact, "message": message}, _pro_get_cfg())
        return res

    def _pro_play_music(action, query):
        res, _, _ = execute_agent_tool("play_music", {"action": action, "query": query}, _pro_get_cfg())
        return res

    pos.get_proactive_os().attach_hooks(
        get_config=_pro_get_cfg,
        get_weather=lambda city: ta.tool_get_weather(city),
        wechat_send=_pro_wechat_send,
        control_pc=_pro_ctrl_pc,
        control_tablet=_pro_ctrl_tab,
        play_music=_pro_play_music,
    )
    lan_ip = detect_lan_ip(CONFIG.get("board_ip", "172.20.10.2"))

    # Auto-discover & auto-heal ESP32-P4 board binding whenever board IP or PC LAN IP changes
    def _discover_board_ip(cur_lan):
        if not cur_lan or cur_lan == "127.0.0.1":
            return None
        parts = cur_lan.split(".")
        if len(parts) != 4:
            return None
        prefix = ".".join(parts[:3])
        cands = []
        if prefix == "172.20.10":
            cands = [f"172.20.10.{i}" for i in range(2, 15) if f"172.20.10.{i}" != cur_lan]
        else:
            try:
                arp_out = subprocess.check_output(["arp", "-a"], text=True, errors="ignore", timeout=2)
                for m in re.findall(r"\b(\d+\.\d+\.\d+\.\d+)\b", arp_out):
                    if m.startswith(prefix + ".") and m != cur_lan and not m.endswith(".255") and not m.endswith(".1"):
                        if m not in cands:
                            cands.append(m)
            except Exception:
                pass
        if not cands:
            return None

        found_ip = [None]
        def _probe(ip_str):
            if found_ip[0]:
                return
            try:
                st_p, _, raw_p = _fast_http_request(f"http://{ip_str}/api/profiler", method="GET", timeout=1.2, keep_alive=False, retry=False)
                if st_p == 200 and raw_p and b"core0_cpu_pct" in raw_p:
                    found_ip[0] = ip_str
            except Exception:
                pass

        threads = [threading.Thread(target=_probe, args=(ip,), daemon=True) for ip in cands[:24]]
        for t in threads:
            t.start()
        for t in threads:
            t.join(timeout=1.6)
        return found_ip[0]

    def _auto_sync_board_loop():
        time.sleep(1.5)
        miss_count = 0
        while True:
            online = False
            try:
                with STATE_LOCK:
                    cfg = dict(CONFIG)
                bip = (cfg.get("board_ip") or "").strip()
                cur_lan = detect_lan_ip(bip or "172.20.10.2")
                if bip and cur_lan and cur_lan != "127.0.0.1":
                    st, _, raw_b = board_request("/api/ai/config", method="GET", timeout=2.5)
                    if st == 200 and raw_b:
                        online = True
                        miss_count = 0
                        bcfg = json.loads(raw_b.decode("utf-8", "ignore"))
                        cur_chat = bcfg.get("chat_url") or ""
                        cur_stt  = bcfg.get("stt_url") or ""
                        expected_chat = f"http://{cur_lan}:{PORT}/v1/chat/completions"
                        expected_stt  = f"http://{cur_lan}:{PORT}/v1/audio/transcriptions"
                        need_heal = (
                            not cur_stt
                            or cur_stt != expected_stt
                            or "127.0.0.1" in cur_chat
                            or (f":{PORT}/" in cur_chat and cur_chat != expected_chat)
                        )
                        if need_heal:
                            heal_cfg = {
                                "chat_url": expected_chat,
                                "model": cfg.get("cloud_model", "xiaop-7b"),
                                "api_key": "__KEEP__",
                                "stt_url": expected_stt,
                                "stt_model": "pc-gateway-stt",
                                "tts_url": f"http://{cur_lan}:{PORT}/v1/audio/speech" if cfg.get("tts_enabled", True) else "",
                                "tts_model": "win-zh-tts",
                                "tts_voice": "Huihui",
                                "native_audio": False,
                                "auto_speak": bool(cfg.get("tts_enabled", True)),
                            }
                            board_request("/api/ai/config", method="POST", json_body=heal_cfg, timeout=4)
                            print(f"[AUTO-BIND] Auto-healed ESP32-P4 ({bip}) -> PC Gateway {expected_chat}")
            except Exception:
                miss_count += 1
                if miss_count >= 2:
                    cur_lan = detect_lan_ip("172.20.10.1")
                    new_ip = _discover_board_ip(cur_lan)
                    if new_ip:
                        with STATE_LOCK:
                            CONFIG["board_ip"] = new_ip
                            save_config(CONFIG)
                        print(f"[AUTO-DISCOVER] Relocated ESP32-P4 on LAN -> {new_ip}!")
                        miss_count = 0
                        continue
            time.sleep(18.0 if online else 6.0)

    if not DEMO_MODE:
        threading.Thread(target=_auto_sync_board_loop, daemon=True, name="auto-bind-board").start()

    if open_ui:
        webbrowser.open(url)
    print("=" * 68)
    mode_tag = " [VIRTUAL ESP32-P4 DEMO MODE]" if DEMO_MODE else ""
    print(f"  小P (P4-Jarvis) 极速 AI Agent 网关 + 音乐点歌台已启动！{mode_tag}")
    print(f"  电脑浏览器访问 : http://127.0.0.1:{PORT}")
    print(f"  开发板专属 API : http://{lan_ip}:{PORT}/v1/chat/completions")
    print(f"  当前主大脑模型 : {CONFIG.get('cloud_model')} (effort={CONFIG.get('reasoning_effort', 'high')})")
    print(f"  已挂载 AI 技能 : 流式语音(537ms TTFA) | 自动寻板 | Proactive OS | 双核Profiler")
    print(f"  开发板目标 IP  : {'Virtual ESP32-P4 Simulator (--demo)' if DEMO_MODE else CONFIG.get('board_ip')}")
    print("=" * 68)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n正在关闭 AI 中转网关...")
        server.server_close()


if __name__ == "__main__":
    main(open_ui="--open-ui" in sys.argv[1:], demo="--demo" in sys.argv[1:])
