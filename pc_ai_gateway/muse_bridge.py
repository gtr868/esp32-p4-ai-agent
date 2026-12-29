# -*- coding: utf-8 -*-
r"""
Official Meta Muse Cloud Bridge for P4-Jarvis (小P ↔ Muse Dual-Engine Switch).
Uses Meta's open-source `musegadget` SDK (configured via `MUSE_SDK_SRC` env var or sibling `muse-gadget-sdk/linux/src`)
to authenticate with the user's `mgst_` SDK token, connect to their Muse VM over Noise XX WebSocket,
and send text / ESP32-P4 camera image turns seamlessly!
"""

import asyncio
import base64
import os
import sys
import threading
import time
import types

# Lightweight Windows compatibility shim for POSIX-only `fcntl` imported by musegadget.config
if os.name == "nt" and "fcntl" not in sys.modules:
    _fcntl_shim = types.ModuleType("fcntl")
    _fcntl_shim.LOCK_EX = 2
    _fcntl_shim.LOCK_SH = 1
    _fcntl_shim.LOCK_UN = 8
    _fcntl_shim.LOCK_NB = 4
    _fcntl_shim.flock = lambda *a, **kw: None
    sys.modules["fcntl"] = _fcntl_shim

# On Windows, Python uses the OS certificate store instead of a Linux CA bundle file,
# so `ssl.get_default_verify_paths().cafile` is None and musegadget.tls rejects it.
# Point SSL_CERT_FILE to certifi's up-to-date Mozilla CA bundle before importing musegadget.
if os.name == "nt" and not os.environ.get("SSL_CERT_FILE"):
    try:
        import certifi
        _ca_pem = certifi.where()
        if _ca_pem and os.path.isfile(_ca_pem):
            os.environ["SSL_CERT_FILE"] = _ca_pem
    except Exception:
        pass

_PROJECT_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MUSE_SDK_SRC = os.environ.get(
    "MUSE_SDK_SRC",
    os.path.join(_PROJECT_ROOT, "muse-gadget-sdk", "linux", "src"),
)
if not os.path.isdir(MUSE_SDK_SRC):
    MUSE_SDK_SRC = os.path.abspath(os.path.join(_PROJECT_ROOT, "..", "muse-gadget-sdk", "linux", "src"))
if os.path.isdir(MUSE_SDK_SRC) and MUSE_SDK_SRC not in sys.path:
    sys.path.insert(0, MUSE_SDK_SRC)


def sdk_available():
    try:
        import musegadget.link_client  # noqa: F401
        import musegadget.muse_api  # noqa: F401
        import musegadget.muse_turn  # noqa: F401
        return True
    except Exception:
        return False


MUSE_GADGET_GUIDE = (
    "# P4-Jarvis Windows PC & Huawei MatePad Pro Controller\n\n"
    "This gadget is connected directly to the user's REAL Windows 11 desktop PC, "
    "their wireless Huawei MatePad Pro tablet, and their ESP32-P4 10.1-inch desktop companion.\n\n"
    "## CRITICAL RULES\n"
    "- When the user asks to open Douyin, Bilibili, WeChat, QQ, Taobao, Doubao, or any app/website "
    "on their computer, ALWAYS call `pc.control`, `pc.play_douyin`, or `pc.play_bilibili` on this device "
    "instead of using your own cloud browser!\n"
    "- When the user asks to browse Taobao/JD/web pages, freely pick/compare products, add items to cart, or perform multi-step visual PC GUI tasks (e.g. 逛淘宝、挑选商品、加入购物车、点详情选规格), ALWAYS call `pc.autonomous_task(task='<complete user goal>')`! It runs a full multi-step visual screen-control agent that sees the screen, freely selects best items, clicks SKU, adds to cart, and reports back.\n"
    "- When you need to inspect what is currently on the user's PC screen, call `pc.see_screen`.\n"
    "- When the user asks to send a WeChat message or make a WeChat voice/video call, ALWAYS call "
    "`pc.wechat_send` or `pc.wechat_call`.\n"
    "- When the user explicitly asks to control their tablet/MatePad/phone (平板/手机) — or when told the current gear is locked to tablet (平板) — ALWAYS call `tablet.control`.\n"
    "- To close or exit an app on the tablet (e.g. 关闭B站 / 退出抖音 / 关掉微信), ALWAYS call `tablet.control(action='close_app', target='<app name>')` — NEVER just guess back/home!\n"
    "- When the user asks about ESP-WHO face detection/recognition (人脸识别/录入人脸/看看镜头前是谁) or ESP32-P4 hardware MCP controls (brightness, volume, RF radar scan, device status), ALWAYS call `board.mcp`.\n"
    "- Keep final replies concise and natural in Chinese.\n"
)

MUSE_COMMAND_SPECS = {
    "pc.control": {
        "description": (
            "Control the user's REAL Windows 11 PC: open desktop apps (抖音, 哔哩哔哩, 微信, QQ, 豆包, 网易云音乐, 淘宝, 浏览器, 计算器, etc.), "
            "open URLs in the PC browser, click screen coordinates, type text, press keyboard shortcuts, scroll, or adjust volume."
        ),
        "required": {
            "action": {
                "type": "string",
                "description": "One of: open_app, open_url, type_text, press_key, click, double_click, scroll, volume_up, volume_down, mute, lock_screen, minimize_all.",
            },
        },
        "optional": {
            "target": {"type": "string", "description": "App name (e.g. 抖音, 哔哩哔哩, 微信, 豆包), URL (https://...), text to type, or key name (enter, space, down, up, ctrl+w)."},
            "x": {"type": "integer", "description": "Screen X coordinate for click/double_click."},
            "y": {"type": "integer", "description": "Screen Y coordinate for click/double_click."},
            "press_enter": {"type": "boolean", "description": "Press Enter after type_text."},
        },
        "timeout_ms": 30000,
    },
    "pc.play_douyin": {
        "description": "Open Douyin (抖音) on the user's REAL Windows PC and optionally search for a specific topic or video (e.g. '保时捷汽车').",
        "required": {},
        "optional": {
            "query": {"type": "string", "description": "Optional search keyword on Douyin (leave empty to just open Douyin homepage)."},
        },
        "timeout_ms": 20000,
    },
    "pc.play_bilibili": {
        "description": "Search Bilibili (B站/哔哩哔哩) and directly open & play the top matching video on the user's REAL Windows PC browser.",
        "required": {
            "query": {"type": "string", "description": "Video title, song, or topic to search and play on Bilibili."},
        },
        "optional": {},
        "timeout_ms": 20000,
    },
    "pc.wechat_send": {
        "description": "Send a real WeChat (微信) text message to a contact on the user's Windows PC.",
        "required": {
            "contact": {"type": "string", "description": "WeChat contact name or remark (e.g. 宝宝, 秦瑞)."},
            "message": {"type": "string", "description": "Exact text message content to send."},
        },
        "optional": {},
        "timeout_ms": 30000,
    },
    "pc.wechat_call": {
        "description": "Start a real WeChat (微信) video or voice call with a contact on the user's Windows PC.",
        "required": {
            "contact": {"type": "string", "description": "WeChat contact name or remark."},
        },
        "optional": {
            "call_type": {"type": "string", "description": "'video' (default) or 'voice'."},
        },
        "timeout_ms": 35000,
    },
    "tablet.control": {
        "description": "Control the user's wireless HarmonyOS Huawei MatePad Pro tablet (平板): open apps (open_app), force-close/exit apps (close_app: 哔哩哔哩, 抖音, 微信, etc.), play Bilibili video, tap, swipe, go back/home.",
        "required": {
            "action": {"type": "string", "description": "One of: open_app, close_app, search_bilibili_play, tap, swipe, back, home, type_text, press_key."},
        },
        "optional": {
            "target": {"type": "string", "description": "App name (e.g. 哔哩哔哩, B站, 抖音, 微信), search keyword, or text."},
            "x": {"type": "integer", "description": "X coordinate."},
            "y": {"type": "integer", "description": "Y coordinate."},
        },
        "timeout_ms": 30000,
    },
    "pc.music": {
        "description": "Play, pause, resume, skip, or stop music on the user's PC or ESP32-P4 speaker.",
        "required": {
            "action": {"type": "string", "description": "One of: play, pause, resume, next, prev, stop."},
        },
        "optional": {
            "query": {"type": "string", "description": "Song name or artist when action is 'play'."},
            "target": {"type": "string", "description": "'pc' (default) or 'board'."},
        },
        "timeout_ms": 20000,
    },
    "pc.weather": {
        "description": "Get current live weather for a Chinese city (e.g. 郑州, 北京, 上海).",
        "required": {
            "city": {"type": "string", "description": "City name in Chinese."},
        },
        "optional": {},
        "timeout_ms": 15000,
    },
    "pc.see_screen": {
        "description": "Take a live screenshot of the user's Windows PC and describe visible webpages, product listings, prices, popups, and clickable buttons.",
        "required": {},
        "optional": {
            "question": {"type": "string", "description": "What to inspect on the screen (e.g. '列出当前淘宝页面上的牙膏商品名称、价格和是否有加入购物车按钮')."},
        },
        "timeout_ms": 30000,
    },
    "pc.autonomous_task": {
        "description": (
            "Run a full multi-step visual Computer-Use Agent on the user's Windows PC to autonomously browse websites (Taobao/Tmall/JD/Bilibili), "
            "compare and freely pick recommended products by price/reviews/needs, open product pages, choose SKU options, add multiple items to shopping cart, "
            "and verify completion. ALWAYS use this for shopping, picking products, or adding items to cart!"
        ),
        "required": {
            "task": {"type": "string", "description": "Full natural-language goal (e.g. '用Edge打开淘宝搜索防蛀含氟牙膏，自由挑选3款20元左右高性价比防蛀牙膏并依次加入购物车，最后汇报每款名称和价格')."},
        },
        "optional": {},
        "timeout_ms": 115000,
    },
    "pc.vision_click": {
        "description": "Capture the user's REAL Windows PC screen, visually locate any UI element (button, first video, search box, incoming call accept/hangup button) by description, and click it.",
        "required": {
            "target_description": {"type": "string", "description": "Clear description of the button/element to click on the PC screen (e.g. '页面中第一个视频封面', '绿色接听按钮')."},
        },
        "optional": {
            "double_click": {"type": "boolean", "description": "True to double-click instead of single click."},
        },
        "timeout_ms": 30000,
    },
    "board.mcp": {
        "description": (
            "Invoke any Xiaozhi JSON-RPC 2.0 MCP hardware tool on the ESP32-P4 board, including ESP-WHO Face Detection & Recognition "
            "(self.vision.set_face_ai, self.vision.enroll_face, self.vision.get_face_status, self.vision.clear_faces), "
            "screen brightness (self.screen.set_brightness), speaker volume (self.audio_speaker.set_volume), "
            "camera capture (self.camera.take_photo), RF/4G radar scan (self.rf_radar.scan), and status (self.get_device_status)."
        ),
        "required": {
            "tool_name": {"type": "string", "description": "Xiaozhi MCP tool name (e.g. self.vision.enroll_face, self.vision.get_face_status, self.vision.set_face_ai, self.rf_radar.scan)."},
        },
        "optional": {
            "arguments": {"type": "object", "description": "JSON arguments object for the MCP tool."},
        },
        "timeout_ms": 15000,
    },
    "board.control": {
        "description": "Control the ESP32-P4 10.1-inch desktop display brightness (15-100) or speaker volume (0-100).",
        "required": {},
        "optional": {
            "brightness": {"type": "integer", "description": "Screen brightness 15..100."},
            "volume": {"type": "integer", "description": "Speaker volume 0..100."},
        },
        "timeout_ms": 10000,
    },
}


class MuseBridge:
    def __init__(self):
        self._lock = threading.Lock()
        self._token = ""
        self._vm_id_pref = ""
        self._pairing_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "muse_pairing.json")
        self._status = "未配置 Muse SDK Token（请在网页端填入 gadgets.muse.ai 的 mgst_ Token）"
        self._connected = False
        self._muse_name = ""
        self._loop = None
        self._thread = None
        self._stop_ev = None
        self._session = None
        self._event_q = None
        self._connected_ev = None
        self._ble_pairing = None
        self._cmd_handler = None
        self._recent_cmds = []

    def set_command_handler(self, fn):
        self._cmd_handler = fn

    def pop_recent_cmds(self):
        with self._lock:
            out = list(self._recent_cmds)
            self._recent_cmds.clear()
            return out

    def get_pairing_status(self):
        if self._ble_pairing:
            return self._ble_pairing.get_status()
        return {"active": False, "ble_name": "", "status": ""}

    def start_ble_pairing(self, sdk_token=""):
        tok = (sdk_token or self._token or "").strip()
        if not tok:
            return False, "请先保存 mgst_ SDK Token！"
        if not sdk_available():
            return False, "Meta Muse SDK 不可用"
        if self._ble_pairing:
            try:
                self._ble_pairing.stop()
            except Exception:
                pass
        self._ble_pairing = MuseBlePairingBridge(self, tok)
        return True, self._ble_pairing.get_status()

    def stop_ble_pairing(self):
        if self._ble_pairing:
            try:
                self._ble_pairing.stop()
            except Exception:
                pass
            self._ble_pairing = None
        return True

    def ble_rx(self, packet_bytes, mtu=185):
        if self._ble_pairing:
            self._ble_pairing.on_rx(packet_bytes, mtu=mtu)
            return True
        return False

    def ble_poll_tx(self, wait_s=0.35):
        if self._ble_pairing:
            return self._ble_pairing.poll_tx(wait_s=wait_s)
        return {"packets": [], "disconnect": False, "done": False, "active": False}

    def ble_disconnect(self):
        if self._ble_pairing:
            self._ble_pairing.on_disconnect()
        return True

    def _load_pairing(self):
        import json
        if not os.path.isfile(self._pairing_path):
            return None
        try:
            with open(self._pairing_path, "r", encoding="utf-8") as f:
                data = json.load(f)
            if isinstance(data, dict) and data.get("access_token"):
                return data
        except Exception:
            pass
        return None

    def _write_pairing_quiet(self, record):
        import json
        with open(self._pairing_path, "w", encoding="utf-8") as f:
            json.dump(record, f, ensure_ascii=False, indent=2)

    def save_pairing(self, record):
        self._write_pairing_quiet(record)
        self.restart()

    def get_status(self):
        with self._lock:
            return {
                "sdk_available": sdk_available(),
                "has_token": bool(self._token),
                "has_pairing": bool(self._load_pairing()),
                "connected": self._connected,
                "muse_name": self._muse_name,
                "status": self._status,
                "ble_pairing": self.get_pairing_status(),
            }

    def configure(self, token, vm_id=""):
        token = (token or "").strip()
        vm_id = (vm_id or "").strip()
        with self._lock:
            changed = (token != self._token) or (vm_id != self._vm_id_pref)
            self._token = token
            self._vm_id_pref = vm_id
            if not token:
                self._status = "未配置 Muse SDK Token"
                self._connected = False
        if changed:
            self.restart()

    def restart(self):
        if self._loop and self._stop_ev:
            try:
                self._loop.call_soon_threadsafe(self._stop_ev.set)
            except Exception:
                pass
        with self._lock:
            tok = self._token
        if tok and sdk_available():
            self._ensure_thread()

    def _ensure_thread(self):
        if self._thread and self._thread.is_alive():
            return
        self._thread = threading.Thread(target=self._run_loop, daemon=True)
        self._thread.start()

    def _set_state(self, status, connected=None, muse_name=None):
        with self._lock:
            self._status = status
            if connected is not None:
                self._connected = connected
            if muse_name is not None:
                self._muse_name = muse_name

    def _run_loop(self):
        loop = asyncio.new_event_loop()
        asyncio.set_event_loop(loop)
        self._loop = loop
        try:
            loop.run_until_complete(self._supervisor())
        except Exception as e:
            self._set_state(f"Muse 后台异常: {e}", connected=False)
        finally:
            loop.close()

    async def _supervisor(self):
        from musegadget import link_client, muse_api

        while True:
            with self._lock:
                tok = self._token
                pref_vm = self._vm_id_pref
            if not tok:
                self._set_state("未配置 Muse SDK Token", connected=False)
                await asyncio.sleep(2.0)
                continue

            self._stop_ev = asyncio.Event()
            self._event_q = asyncio.Queue(maxsize=256)
            self._connected_ev = asyncio.Event()
            self._set_state("正在连接 Meta Muse 云端查找 VM...", connected=False)

            try:
                pairing = self._load_pairing()
                if not pairing:
                    if tok.startswith("mgst_"):
                        self._set_state(
                            "SSL 证书已就绪，已保存 mgst_ SDK 令牌；但 Meta 官方协议要求先用手机 Muse App 蓝牙配对一次换取设备令牌（点上方切回「小P」可立即正常使用）",
                            connected=False,
                        )
                        await self._wait_restart(30.0)
                        continue
                    # Allow user to paste a raw device access_token directly if they already paired elsewhere
                    pairing = {"access_token": tok, "node_id": "gadget-p40001", "noise_host": "hatch.metaaivm.com"}

                access_tok = pairing.get("access_token", "")
                refresh_tok = pairing.get("refresh_token", "")
                node_id = pairing.get("node_id") or "gadget-p40001"
                api_root_url = muse_api.api_root(pairing.get("api_url_v2", ""))

                # Proactive 3-hour token rotation (Meta device access tokens expire after ~4 hours)
                saved_at = int(pairing.get("access_token_saved_at") or 0)
                if refresh_tok and (time.time() - saved_at >= 3 * 3600):
                    self._set_state("正在自动续期 Meta Muse 设备令牌...", connected=False)
                    refreshed, rcode = await asyncio.to_thread(
                        muse_api.refresh_device_token, refresh_tok, node_id, api_root_url, tok if tok.startswith("mgst_") else None
                    )
                    if refreshed and refreshed.get("access_token"):
                        pairing.update({
                            "access_token": refreshed["access_token"],
                            "refresh_token": refreshed["refresh_token"],
                            "access_token_saved_at": int(time.time()),
                        })
                        self._write_pairing_quiet(pairing)
                        access_tok = pairing["access_token"]
                        refresh_tok = pairing["refresh_token"]
                        print("[MUSE] Proactively rotated device token (200 OK)")

                vms, code = await asyncio.to_thread(muse_api.fetch_vms_with_status, access_tok, api_root_url)
                if code == 401 and refresh_tok:
                    refreshed, rcode = await asyncio.to_thread(
                        muse_api.refresh_device_token, refresh_tok, node_id, api_root_url, tok if tok.startswith("mgst_") else None
                    )
                    if refreshed and refreshed.get("access_token"):
                        pairing.update({
                            "access_token": refreshed["access_token"],
                            "refresh_token": refreshed["refresh_token"],
                            "access_token_saved_at": int(time.time()),
                        })
                        self._write_pairing_quiet(pairing)
                        access_tok = pairing["access_token"]
                        vms, code = await asyncio.to_thread(muse_api.fetch_vms_with_status, access_tok, api_root_url)
                if code == 401:
                    self._set_state("Muse 设备令牌已失效 (HTTP 401)，需要重新用手机 Muse App 配对", connected=False)
                    await self._wait_restart(15.0)
                    continue
                if not vms:
                    self._set_state(f"未找到可用 Muse VM (HTTP {code})，请确认 Meta Muse 账号已开通 VM 且代理畅通", connected=False)
                    await self._wait_restart(6.0)
                    continue

                vm = vms[0]
                target_vm = pref_vm or pairing.get("preferred_vm_id", "")
                if target_vm:
                    for cand in vms:
                        if muse_api.vm_session_id(cand) == target_vm or cand.get("vm_id") == target_vm:
                            vm = cand
                            break
                else:
                    vm = next((v for v in vms if v.get("is_default")), vms[0])
                vm_id = muse_api.vm_session_id(vm) or vm.get("vm_id") or ""
                noise_host = pairing.get("noise_host") or "hatch.metaaivm.com"
                vm_token = vm.get("vm_auth_token") or access_tok

                def _run_cmd(cmd, params, timeout=None):
                    if cmd == "device.guide":
                        return {"ok": True, "guide": MUSE_GADGET_GUIDE}
                    with self._lock:
                        self._recent_cmds.append(cmd)
                        if len(self._recent_cmds) > 16:
                            self._recent_cmds = self._recent_cmds[-16:]
                    if callable(self._cmd_handler):
                        try:
                            return self._cmd_handler(cmd, params or {}, timeout)
                        except Exception as ex:
                            return {"ok": False, "error": str(ex)}
                    return {"ok": False, "error": f"unhandled command: {cmd}"}

                device = link_client.DeviceDescription(
                    node_id=node_id,
                    display_name="P4-Jarvis Windows PC & MatePad 桌面伴侣",
                    version="1.2.0",
                    model_id="p4-jarvis-pc-bridge",
                    model_name="P4-Jarvis Windows PC & MatePad Controller",
                    guide=MUSE_GADGET_GUIDE,
                    commands=MUSE_COMMAND_SPECS,
                )
                session = link_client.LinkSession(
                    noise_host=noise_host,
                    vm_id=vm_id,
                    vm_auth_token=vm_token,
                    device=device,
                    run_command=_run_cmd,
                )
                self._session = session
                run_task = asyncio.create_task(session.run(self._stop_ev))

                try:
                    await session.wait_registered(timeout=20.0)
                except Exception as reg_err:
                    # If the cloud VM went to sleep overnight (HTTP 502 -> Outcome.UNREACHABLE), wake it automatically!
                    outcome = await asyncio.gather(run_task, return_exceptions=True)
                    out0 = outcome[0] if outcome else None
                    if out0 == link_client.Outcome.UNREACHABLE:
                        self._set_state("Meta Muse 云端 VM 休眠中，正在尝试唤醒...", connected=False)
                        wake_ans = await asyncio.to_thread(muse_api.wake_vm, access_tok, vm_id, api_root_url)
                        print(f"[MUSE] Cloud VM asleep -> wake_vm({vm_id[:8]}) returned {wake_ans}")
                        self._session = None
                        if wake_ans.status in (401, 403, 404):
                            self._set_state("Muse 云端 VM 已休眠（打开手机 Muse App 一下即可唤醒，网关将自动秒连）", connected=False)
                            await self._wait_restart(12.0)
                        else:
                            await self._wait_restart(5.0)
                        continue
                    raise reg_err

                mname = session.muse_name or "Meta Muse"
                self._set_state(f"已连接 {mname} (VM {vm_id[:8]})", connected=True, muse_name=mname)
                self._connected_ev.set()

                outcome = await run_task
                self._session = None
                if outcome == link_client.Outcome.UNREACHABLE:
                    self._set_state("Muse 云端 VM 已休眠，正在自动唤醒重连...", connected=False)
                    await asyncio.to_thread(muse_api.wake_vm, access_tok, vm_id, api_root_url)
                    await self._wait_restart(4.0)
                    continue
                self._set_state("Muse 连接已断开，准备重连...", connected=False)
            except Exception as e:
                self._session = None
                err_s = str(e) or type(e).__name__
                self._set_state(f"Muse 连接失败: {err_s[:120]}", connected=False)
            await self._wait_restart(5.0)

    async def _sub_reader(self, session):
        try:
            await session.wait_registered(timeout=20.0)
            async for ev in session.subscribe_chat():
                if self._event_q is not None:
                    try:
                        self._event_q.put_nowait(ev)
                    except asyncio.QueueFull:
                        try:
                            self._event_q.get_nowait()
                            self._event_q.put_nowait(ev)
                        except Exception:
                            pass
        except asyncio.CancelledError:
            return
        except Exception:
            return

    async def _wait_restart(self, sec):
        if self._stop_ev:
            try:
                await asyncio.wait_for(self._stop_ev.wait(), timeout=sec)
            except asyncio.TimeoutError:
                pass
        else:
            await asyncio.sleep(sec)

    async def _ask_async(self, prompt, img_data_url="", timeout=55.0):
        from musegadget.link_client import acknowledgement
        from musegadget.muse_turn import MuseTurn

        if not self._session or not self._connected:
            if self._connected_ev:
                try:
                    await asyncio.wait_for(self._connected_ev.wait(), timeout=10.0)
                except asyncio.TimeoutError:
                    pass
        if not self._session or not self._connected:
            st = self.get_status()["status"]
            return False, f"Muse 尚未连上云端（{st}）。"

        turn = MuseTurn()
        changed = asyncio.Event()
        opened = asyncio.Event()
        buffered = []
        acked = False

        def _extract_reply(t):
            parts = []
            for r in t.replies.values():
                txt = (getattr(r, "text", "") or "").strip()
                if txt:
                    parts.append(txt)
            return "\n".join(parts)

        async def _follower():
            async for ev in self._session.subscribe_chat(None, opened=opened):
                if not acked:
                    if len(buffered) < 64:
                        buffered.append(ev)
                else:
                    turn.feed(ev)
                    changed.set()

        follower = asyncio.create_task(_follower())
        try:
            try:
                await asyncio.wait_for(opened.wait(), timeout=6.0)
            except asyncio.TimeoutError:
                pass

            ack = None
            if img_data_url and "," in img_data_url:
                raw_img = base64.b64decode(img_data_url.split(",", 1)[1])
                ack = await self._session.send_image(
                    raw_img,
                    "image/jpeg",
                    message=(prompt or "请用简明中文描述这张图片里的内容"),
                    filename="p4_camera.jpg",
                )
            else:
                ack = await self._session.send_chat(prompt or "你好", device="mcu-wearable")

            turn.acknowledge(acknowledgement(ack))
            acked = True
            for ev in buffered:
                turn.feed(ev)
            buffered.clear()
            changed.set()

            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                now = time.monotonic()
                text = _extract_reply(turn)
                if turn.settled(now) or (text and turn.complete(now)):
                    return True, (text.strip() or "Muse 已收到你的消息，但没有返回文本。")
                if follower.done():
                    break
                changed.clear()
                rem = max(0.05, min(0.5, deadline - time.monotonic()))
                try:
                    await asyncio.wait_for(changed.wait(), timeout=rem)
                except asyncio.TimeoutError:
                    pass

            text = _extract_reply(turn)
            return True, (text.strip() or "Muse 已收到你的消息，但回答超时。")
        finally:
            if not follower.done():
                follower.cancel()
                try:
                    await asyncio.wait_for(follower, timeout=1.0)
                except BaseException:
                    pass

    def ask(self, prompt, img_data_url="", timeout=55.0):
        with self._lock:
            tok = self._token
        if not tok:
            return False, "尚未配置 Meta Muse SDK Token！请先在电脑网页控制台（http://127.0.0.1:8765）填入你的 mgst_ Token 并保存，或一键切回「小P」模式。"
        if not sdk_available():
            return False, "Meta Muse Python SDK 未就绪，请检查 muse-gadget-sdk 目录。"
        self._ensure_thread()
        for _ in range(20):
            if self._loop:
                break
            time.sleep(0.05)
        if not self._loop:
            return False, "Muse 事件循环尚未就绪。"
        fut = asyncio.run_coroutine_threadsafe(self._ask_async(prompt, img_data_url, timeout), self._loop)
        try:
            return fut.result(timeout=timeout + 3.0)
        except Exception as e:
            err_txt = str(e) or type(e).__name__
            return False, f"Muse 执行超时或暂未返回 ({err_txt})，如涉及多步网页搜索可在手机 Muse App 查看进度。"


class _HttpRelayTransport:
    def __init__(self):
        import queue
        self._tx_q = queue.Queue(maxsize=256)
        self._mtu = 185
        self._disconnect_at = 0.0
        self._lock = threading.Lock()

    def set_mtu(self, mtu):
        if mtu and mtu >= 23:
            with self._lock:
                self._mtu = int(mtu)

    def mtu(self):
        with self._lock:
            return self._mtu

    def send_packets(self, packets):
        for pkt in packets:
            try:
                self._tx_q.put(bytes(pkt), timeout=2.0)
            except Exception:
                pass

    def disconnect(self, delay):
        with self._lock:
            self._disconnect_at = time.time() + max(0.0, float(delay))

    def pop_packets(self, wait_s=0.35):
        import queue
        pkts = []
        try:
            first = self._tx_q.get(timeout=wait_s)
            pkts.append(first)
        except queue.Empty:
            pass
        while len(pkts) < 16:
            try:
                pkts.append(self._tx_q.get_nowait())
            except queue.Empty:
                break
        disc = False
        with self._lock:
            if self._disconnect_at and time.time() >= self._disconnect_at:
                disc = True
                self._disconnect_at = 0.0
        return pkts, disc


class _RelayOnlineNetwork:
    def is_online(self):
        return True

    def cached_online(self):
        return True

    def current_connection_entry(self):
        return {"ssid": "中厅充电", "rssi": -40, "secure": False}


class MuseBlePairingBridge:
    """Runs official Meta `SetupController` + `PairingSession` on PC,
    relaying raw BLE GATT RX/TX packets over LAN Wi-Fi 6 to ESP32-P4 NimBLE."""

    def __init__(self, bridge, sdk_token):
        import json
        from musegadget import __version__, identity, muse_api
        from musegadget.ble_setup import ProvisionFailed, SetupController
        from musegadget.pairing import PairingSession

        self._bridge = bridge
        self._sdk_token = sdk_token
        self._lock = threading.Lock()
        self._active = True
        self._done = False
        self._status = "正在等待手机 Meta Muse App 连接蓝牙..."
        self._rx_count = 0

        id_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "muse_identity.json")
        mac = ""
        if os.path.isfile(id_path):
            try:
                mac = json.load(open(id_path, encoding="utf-8")).get("mac", "")
            except Exception:
                mac = ""
        if not mac:
            mac = identity.generate_mac()
            with open(id_path, "w", encoding="utf-8") as f:
                json.dump({"mac": mac}, f, indent=2)

        self._ident = identity.Identity(mac)
        self._ble_name = f"MuseGadget-{self._ident.suffix.upper()}"
        self._transport = _HttpRelayTransport()
        self._pairing = PairingSession(
            node_id=self._ident.setup_node_id,
            device_id=self._ident.device_id,
            mac=self._ident.mac,
            firmware_version=__version__,
            sdk_token=self._sdk_token,
        )

        def _provision(credentials, commit):
            self._set_status("收到手机下发的凭证，正在向 Meta 云端验证...")
            api_url = credentials.api_url if credentials.api_url.startswith("https://") else ""
            api_url_v2 = credentials.api_url_v2 if credentials.api_url_v2.startswith("https://") else ""
            vms, status_code = muse_api.fetch_vms_with_status(
                credentials.access_token, muse_api.api_root(api_url_v2),
            )
            if not vms:
                self._set_status(f"云端验证失败 (HTTP {status_code}, {len(vms)} VMs)，请确认代理与 Muse 账号")
                raise ProvisionFailed("auth_failed")
            record = {
                "access_token": credentials.access_token,
                "refresh_token": credentials.refresh_token,
                "token_type": "device",
                "username": credentials.username,
                "api_url": api_url,
                "api_url_v2": api_url_v2,
                "noise_host": credentials.noise_host or "hatch.metaaivm.com",
                "access_token_saved_at": int(time.time()),
                "node_id": self._ident.setup_node_id,
                "preferred_vm_id": getattr(credentials, "preferred_vm_id", "") or "",
            }
            def _save():
                self._bridge.save_pairing(record)
                return True
            if not commit(_save):
                raise ProvisionFailed("error_storage")

        def _on_complete():
            with self._lock:
                self._done = True
                self._status = "✅ 蓝牙配对成功！已永久保存设备令牌，正在连接 Meta Muse 云端..."
            self._bridge._set_state("蓝牙配对完成，正在连接 Meta Muse 云端...", connected=False)
            self._bridge.restart()

        self._controller = SetupController(
            pairing=self._pairing,
            identity=self._ident,
            version=__version__,
            transport=self._transport,
            network=_RelayOnlineNetwork(),
            provision=_provision,
            on_complete=_on_complete,
        )
        self._controller.start()

    def _set_status(self, text):
        with self._lock:
            self._status = text
        print(f"[MUSE-BLE] {text}")

    def get_status(self):
        with self._lock:
            return {
                "active": self._active,
                "done": self._done,
                "ble_name": self._ble_name,
                "rx_count": self._rx_count,
                "status": self._status,
            }

    def on_rx(self, packet_bytes, mtu=185):
        self._transport.set_mtu(mtu)
        with self._lock:
            self._rx_count += 1
            if self._rx_count == 1:
                self._status = "手机 Muse App 已连接！正在加密握手配对..."
        self._controller.on_write(packet_bytes)

    def on_disconnect(self):
        self._controller.on_disconnect()
        with self._lock:
            if not self._done:
                self._status = "手机已断开连接，等待重新配对..."

    def poll_tx(self, wait_s=0.35):
        pkts, disc = self._transport.pop_packets(wait_s=wait_s)
        with self._lock:
            done = self._done
            active = self._active
        return {
            "packets": [base64.b64encode(p).decode("ascii") for p in pkts],
            "disconnect": disc,
            "done": done,
            "active": active,
        }

    def stop(self):
        with self._lock:
            self._active = False
        try:
            self._controller.stop()
        except Exception:
            pass


_BRIDGE = MuseBridge()


def get_muse_bridge():
    return _BRIDGE
