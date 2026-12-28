"""
Jarvis Proactive OS Engine for Windows PC AI Gateway (port 8765)
100% Python stdlib (sqlite3 + ctypes + subprocess + http.client) — zero external dependencies!

Features:
  1. Real-Time Windows Hardware Telemetry (CPU %, RAM GB/%, NVIDIA RTX GPU %/VRAM/Temp, Net Up/Down KB/s, Active Window)
     + automatic 1.5s push to ESP32-P4 10.1" AIDA64 Sub-Screen (/api/pc/telemetry)
  2. SQLite Long-Term Personal Memory DB (jarvis_memory.db) injected into every LLM turn + auto "记住..." learning
  3. Proactive Background Watchers (Timer reminders, GPU training completion watcher, Process exit watcher)
  4. 4-Device Stream Deck Scene Macros (work / relax / goodnight / care_msg with 10.1" Confirm-to-Send safety card)
  5. Visual Presence Guard Bridge (master_arrived welcome briefing, left_desk Win+L auto-lock, stranger_alert log)
"""

import ctypes
import datetime
import http.client
import json
import os
import re
import sqlite3
import subprocess
import threading
import time
import uuid

if os.name == "nt":
    import ctypes.wintypes as wt
else:
    class _WtStub:
        DWORD = ctypes.c_uint32
        WCHAR = ctypes.c_wchar
    wt = _WtStub

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DB_PATH = os.path.join(BASE_DIR, "jarvis_memory.db")
CREATE_NO_WINDOW = 0x08000000 if os.name == "nt" else 0


# ==================== Win32 Real Hardware Telemetry Helpers ====================

class _FILETIME(ctypes.Structure):
    _fields_ = [("dwLowDateTime", wt.DWORD), ("dwHighDateTime", wt.DWORD)]


class _MEMORYSTATUSEX(ctypes.Structure):
    _fields_ = [
        ("dwLength", wt.DWORD),
        ("dwMemoryLoad", wt.DWORD),
        ("ullTotalPhys", ctypes.c_ulonglong),
        ("ullAvailPhys", ctypes.c_ulonglong),
        ("ullTotalPageFile", ctypes.c_ulonglong),
        ("ullAvailPageFile", ctypes.c_ulonglong),
        ("ullTotalVirtual", ctypes.c_ulonglong),
        ("ullAvailVirtual", ctypes.c_ulonglong),
        ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
    ]


class _MIB_IFROW(ctypes.Structure):
    _fields_ = [
        ("wszName", wt.WCHAR * 256),
        ("dwIndex", wt.DWORD),
        ("dwType", wt.DWORD),
        ("dwMtu", wt.DWORD),
        ("dwSpeed", wt.DWORD),
        ("dwPhysAddrLen", wt.DWORD),
        ("bPhysAddr", ctypes.c_ubyte * 8),
        ("dwAdminStatus", wt.DWORD),
        ("dwOperStatus", wt.DWORD),
        ("dwLastChange", wt.DWORD),
        ("dwInOctets", wt.DWORD),
        ("dwInUcastPkts", wt.DWORD),
        ("dwInNUcastPkts", wt.DWORD),
        ("dwInDiscards", wt.DWORD),
        ("dwInErrors", wt.DWORD),
        ("dwInUnknownProtos", wt.DWORD),
        ("dwOutOctets", wt.DWORD),
        ("dwOutUcastPkts", wt.DWORD),
        ("dwOutNUcastPkts", wt.DWORD),
        ("dwOutDiscards", wt.DWORD),
        ("dwOutErrors", wt.DWORD),
        ("dwOutQLen", wt.DWORD),
        ("dwDescrLen", wt.DWORD),
        ("bDescr", ctypes.c_ubyte * 256),
    ]


def _ft_to_int(ft):
    return (ft.dwHighDateTime << 32) | ft.dwLowDateTime


def _get_net_octets():
    if os.name != "nt":
        return 0, 0
    try:
        iphlpapi = ctypes.windll.iphlpapi
        size = wt.DWORD(0)
        iphlpapi.GetIfTable(None, ctypes.byref(size), False)
        if size.value <= 0 or size.value > 512 * 1024:
            return 0, 0
        buf = ctypes.create_string_buffer(size.value)
        if iphlpapi.GetIfTable(buf, ctypes.byref(size), False) != 0:
            return 0, 0
        num = ctypes.cast(buf, ctypes.POINTER(wt.DWORD)).contents.value
        in_tot = 0
        out_tot = 0
        row_sz = ctypes.sizeof(_MIB_IFROW)
        base_addr = ctypes.addressof(buf) + 4
        for i in range(min(num, 64)):
            row = _MIB_IFROW.from_address(base_addr + i * row_sz)
            if row.dwType == 24:  # software loopback
                continue
            in_tot += int(row.dwInOctets)
            out_tot += int(row.dwOutOctets)
        return in_tot, out_tot
    except Exception:
        return 0, 0


def _get_foreground_title():
    if os.name != "nt":
        return ""
    try:
        u32 = ctypes.windll.user32
        hwnd = u32.GetForegroundWindow()
        if not hwnd:
            return ""
        buf = ctypes.create_unicode_buffer(128)
        u32.GetWindowTextW(hwnd, buf, 128)
        return (buf.value or "").strip()[:44]
    except Exception:
        return ""


def _query_nvidia_gpu():
    try:
        out = subprocess.check_output(
            [
                "nvidia-smi",
                "--query-gpu=name,utilization.gpu,memory.used,memory.total,temperature.gpu",
                "--format=csv,noheader,nounits",
            ],
            stderr=subprocess.DEVNULL,
            timeout=1.5,
            creationflags=CREATE_NO_WINDOW,
        ).decode("utf-8", errors="replace").strip()
        if not out:
            return None
        line = out.splitlines()[0]
        parts = [p.strip() for p in line.split(",")]
        if len(parts) >= 5:
            name = parts[0].replace("NVIDIA GeForce ", "").strip()[:36]
            return {
                "gpu_name": name,
                "gpu_pct": int(float(parts[1])),
                "gpu_vram_used_mb": int(float(parts[2])),
                "gpu_vram_total_mb": int(float(parts[3])),
                "gpu_temp_c": int(float(parts[4])),
            }
    except Exception:
        pass
    return None


def _win_lock_pc():
    if os.name == "nt":
        try:
            ctypes.windll.user32.LockWorkStation()
            return True
        except Exception:
            return False
    return False


def _win_mute_toggle():
    if os.name == "nt":
        try:
            # VK_VOLUME_MUTE = 0xAD
            ctypes.windll.user32.keybd_event(0xAD, 0, 0, 0)
            ctypes.windll.user32.keybd_event(0xAD, 0, 2, 0)
            return True
        except Exception:
            return False
    return False


def _win_monitor_sleep():
    if os.name == "nt":
        try:
            # HWND_BROADCAST=0xFFFF, WM_SYSCOMMAND=0x0112, SC_MONITORPOWER=0xF170, 2=Off
            ctypes.windll.user32.SendMessageW(0xFFFF, 0x0112, 0xF170, 2)
            return True
        except Exception:
            return False
    return False


def _is_process_running(proc_name):
    if not proc_name:
        return False
    try:
        out = subprocess.check_output(
            ["tasklist", "/FI", f"IMAGENAME eq {proc_name}"],
            stderr=subprocess.DEVNULL,
            timeout=2.0,
            creationflags=CREATE_NO_WINDOW,
        ).decode("gbk", errors="replace").lower()
        return proc_name.lower() in out
    except Exception:
        return False


# ==================== Proactive OS Core Engine ====================

class ProactiveOSEngine:
    def __init__(self):
        self._lock = threading.RLock()
        self._hooks = {}
        self._prev_cpu = None
        self._prev_net = None
        self._last_gpu_ts = 0.0
        self._gpu_cache = {
            "gpu_name": "GPU 检测中",
            "gpu_pct": 0,
            "gpu_vram_used_mb": 0,
            "gpu_vram_total_mb": 0,
            "gpu_temp_c": 0,
        }
        self.telemetry = {
            "cpu_pct": 0,
            "cpu_temp_c": 0,
            "gpu_pct": 0,
            "gpu_temp_c": 0,
            "gpu_vram_used_mb": 0,
            "gpu_vram_total_mb": 0,
            "ram_pct": 0,
            "ram_used_gb": 0.0,
            "ram_total_gb": 0.0,
            "net_down_kbps": 0.0,
            "net_up_kbps": 0.0,
            "gpu_name": "GPU",
            "active_app": "",
            "board_push_ok": False,
        }
        self.settings = {
            "telemetry_push_enabled": True,
            "auto_lock_on_leave": False,
            "care_contact": "宝宝",
            "care_city": "郑州",
        }
        self.pending_confirms = {}  # confirm_id -> {id, kind, contact, text, created_at}
        self._board_backoff_until = 0.0
        self._gpu_busy_seen = {}    # watcher_id -> {"peaked": bool, "idle_since": float}
        self._sleep_music_timer = None
        self._init_db()
        self._started = False

    def _conn(self):
        c = sqlite3.connect(DB_PATH, timeout=5.0)
        c.row_factory = sqlite3.Row
        return c

    def _init_db(self):
        with self._conn() as conn:
            conn.execute("""
                CREATE TABLE IF NOT EXISTS memories (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    category TEXT NOT NULL DEFAULT '习惯',
                    fact TEXT NOT NULL UNIQUE,
                    created_at TEXT NOT NULL
                )
            """)
            conn.execute("""
                CREATE TABLE IF NOT EXISTS watchers (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    kind TEXT NOT NULL,
                    name TEXT NOT NULL,
                    target TEXT NOT NULL DEFAULT '',
                    trigger_ts REAL NOT NULL DEFAULT 0,
                    status TEXT NOT NULL DEFAULT 'active',
                    created_at TEXT NOT NULL
                )
            """)
            conn.execute("""
                CREATE TABLE IF NOT EXISTS events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    kind TEXT NOT NULL,
                    detail TEXT NOT NULL,
                    created_at TEXT NOT NULL
                )
            """)
            cnt = conn.execute("SELECT COUNT(*) FROM memories").fetchone()[0]
            if cnt == 0:
                now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
                starters = [
                    ("联系人", "重要联系人「宝宝」在郑州，降温时喜欢收到贴心加衣提醒"),
                    ("偏好", "常听曲目：天空之城；常用软件：雨课堂、微信、哔哩哔哩、抖音、淘宝"),
                    ("设备", "桌面拥有 Windows 电脑、华为 MatePad Pro 平板和 10.1 寸 ESP32-P4 小P 中枢"),
                ]
                for cat, fact in starters:
                    conn.execute(
                        "INSERT OR IGNORE INTO memories(category, fact, created_at) VALUES(?,?,?)",
                        (cat, fact, now),
                    )
            conn.commit()

    def attach_hooks(self, **hooks):
        """
        Expected hooks from server.py:
          get_config() -> dict
          get_weather(city) -> str
          wechat_send(contact, message) -> str
          control_pc(action, target) -> str
          control_tablet(action, target) -> str
          play_music(action, query) -> str
          board_post(path, json_dict) -> bool
          add_history(role, text, source) -> None
        """
        self._hooks.update(hooks)
        if not self._started:
            self._started = True
            threading.Thread(target=self._background_loop, name="ProactiveOS", daemon=True).start()

    # -------------------- 1. Real-Time PC Telemetry --------------------

    def sample_telemetry(self):
        now = time.time()
        cpu_pct = self.telemetry["cpu_pct"]
        if os.name == "nt":
            try:
                idle, kernel, user = _FILETIME(), _FILETIME(), _FILETIME()
                if ctypes.windll.kernel32.GetSystemTimes(
                    ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)
                ):
                    i_v, k_v, u_v = _ft_to_int(idle), _ft_to_int(kernel), _ft_to_int(user)
                    if self._prev_cpu is not None:
                        di = i_v - self._prev_cpu[0]
                        dk = k_v - self._prev_cpu[1]
                        du = u_v - self._prev_cpu[2]
                        tot = dk + du
                        if tot > 0:
                            cpu_pct = max(0, min(100, int(round((tot - di) * 100.0 / tot))))
                    self._prev_cpu = (i_v, k_v, u_v)
            except Exception:
                pass

        ram_pct = self.telemetry["ram_pct"]
        ram_used_gb = self.telemetry["ram_used_gb"]
        ram_total_gb = self.telemetry["ram_total_gb"]
        if os.name == "nt":
            try:
                ms = _MEMORYSTATUSEX()
                ms.dwLength = ctypes.sizeof(_MEMORYSTATUSEX)
                if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(ms)):
                    ram_pct = int(ms.dwMemoryLoad)
                    ram_total_gb = round(ms.ullTotalPhys / (1024.0 ** 3), 1)
                    ram_used_gb = round((ms.ullTotalPhys - ms.ullAvailPhys) / (1024.0 ** 3), 1)
            except Exception:
                pass

        down_kbps = 0.0
        up_kbps = 0.0
        in_b, out_b = _get_net_octets()
        if self._prev_net is not None and (in_b > 0 or out_b > 0):
            dt = max(0.2, now - self._prev_net[2])
            di = (in_b - self._prev_net[0]) & 0xFFFFFFFF
            do = (out_b - self._prev_net[1]) & 0xFFFFFFFF
            if di < 500 * 1024 * 1024:
                down_kbps = round(di / 1024.0 / dt, 1)
            if do < 500 * 1024 * 1024:
                up_kbps = round(do / 1024.0 / dt, 1)
        self._prev_net = (in_b, out_b, now)

        if now - self._last_gpu_ts >= 2.0:
            self._last_gpu_ts = now
            g = _query_nvidia_gpu()
            if g:
                self._gpu_cache = g

        app = _get_foreground_title()

        with self._lock:
            self.telemetry.update({
                "cpu_pct": cpu_pct,
                "cpu_temp_c": 0,
                "gpu_pct": self._gpu_cache["gpu_pct"],
                "gpu_temp_c": self._gpu_cache["gpu_temp_c"],
                "gpu_vram_used_mb": self._gpu_cache["gpu_vram_used_mb"],
                "gpu_vram_total_mb": self._gpu_cache["gpu_vram_total_mb"],
                "gpu_name": self._gpu_cache["gpu_name"],
                "ram_pct": ram_pct,
                "ram_used_gb": ram_used_gb,
                "ram_total_gb": ram_total_gb,
                "net_down_kbps": down_kbps,
                "net_up_kbps": up_kbps,
                "active_app": app,
                "mem_count": len(self.list_memories()),
                "watcher_count": len([w for w in self.list_watchers() if w["status"] == "active"]),
            })
            return dict(self.telemetry)

    def _post_to_board(self, path, payload, timeout=1.0):
        get_cfg = self._hooks.get("get_config")
        if not get_cfg:
            return False
        cfg = get_cfg() or {}
        ip = (cfg.get("board_ip") or "").strip()
        if not ip:
            return False
        conn = None
        try:
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            conn = http.client.HTTPConnection(ip, 80, timeout=timeout)
            conn.request("POST", path, body=body, headers={"Content-Type": "application/json", "Connection": "close"})
            resp = conn.getresponse()
            resp.read()
            return 200 <= resp.status < 300
        except Exception:
            return False
        finally:
            if conn:
                try:
                    conn.close()
                except Exception:
                    pass

    def notify_board(self, title, message, alert_type="info", confirm_id=""):
        payload = {
            "type": alert_type,
            "title": title[:60],
            "message": message[:240],
            "confirm_id": confirm_id,
        }
        ok = self._post_to_board("/api/proactive/notify", payload, timeout=2.0)
        self.log_event(f"notify:{alert_type}", f"{title} — {message[:120]}")
        return ok

    # -------------------- 2. SQLite Long-Term Memory --------------------

    def list_memories(self):
        with self._conn() as conn:
            rows = conn.execute("SELECT id, category, fact, created_at FROM memories ORDER BY id DESC LIMIT 40").fetchall()
            return [dict(r) for r in rows]

    def add_memory(self, fact, category="习惯"):
        fact = (fact or "").strip()
        if not fact:
            return False
        now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
        with self._conn() as conn:
            conn.execute(
                "INSERT OR REPLACE INTO memories(category, fact, created_at) VALUES(?,?,?)",
                ((category or "习惯")[:16], fact[:200], now),
            )
            conn.commit()
        return True

    def delete_memory(self, mem_id):
        with self._conn() as conn:
            conn.execute("DELETE FROM memories WHERE id = ?", (int(mem_id),))
            conn.commit()
        return True

    def auto_extract_memory(self, user_text):
        """Auto-save explicit user preferences like '记住我喜欢...' / '记住宝宝在郑州'."""
        t = (user_text or "").strip()
        m = re.match(r"^(?:请|帮我|以后)?记住[：:，,\s]*(.{4,120})$", t)
        if m:
            fact = m.group(1).strip("。!！")
            if fact:
                self.add_memory(fact, category="对话记忆")
                self.log_event("memory_learn", f"自动记住: {fact}")
                return fact
        return None

    def get_memory_prompt_block(self):
        mems = self.list_memories()[:12]
        if not mems:
            return ""
        lines = [f"- [{m['category']}] {m['fact']}" for m in mems]
        return "\n【小P 长期个人记忆库（回答与关心联系人时主动善用，无需逐条复述）】\n" + "\n".join(lines)

    # -------------------- 3. Proactive Background Watchers --------------------

    def list_watchers(self):
        with self._conn() as conn:
            rows = conn.execute("SELECT id, kind, name, target, trigger_ts, status, created_at FROM watchers ORDER BY id DESC LIMIT 20").fetchall()
            return [dict(r) for r in rows]

    def add_watcher(self, kind, name, target="", delay_min=0):
        now_s = time.time()
        trig = (now_s + max(0.1, float(delay_min)) * 60.0) if kind == "timer" else 0.0
        now_str = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
        with self._conn() as conn:
            cur = conn.execute(
                "INSERT INTO watchers(kind, name, target, trigger_ts, status, created_at) VALUES(?,?,?,?,?,?)",
                (kind, (name or "后台哨兵")[:60], (target or "")[:80], trig, "active", now_str),
            )
            wid = cur.lastrowid
            conn.commit()
        self.log_event("watcher_add", f"[{kind}] {name} ({target or f'{delay_min}分钟'})")
        return wid

    def delete_watcher(self, wid):
        with self._conn() as conn:
            conn.execute("DELETE FROM watchers WHERE id = ?", (int(wid),))
            conn.commit()
        self._gpu_busy_seen.pop(int(wid), None)
        return True

    def _check_watchers(self):
        now = time.time()
        with self._conn() as conn:
            rows = conn.execute("SELECT id, kind, name, target, trigger_ts FROM watchers WHERE status='active'").fetchall()

        fired = []
        for r in rows:
            wid, kind, name, target, trig = r["id"], r["kind"], r["name"], r["target"], r["trigger_ts"]
            if kind == "timer" and trig > 0 and now >= trig:
                fired.append((wid, f"定时提醒：{name}", f"设定的「{name}」时间已到，请注意查看！"))
            elif kind == "gpu_idle":
                gpu_pct = self.telemetry.get("gpu_pct", 0)
                st = self._gpu_busy_seen.setdefault(wid, {"peaked": False, "idle_since": 0.0})
                if gpu_pct >= 35:
                    st["peaked"] = True
                    st["idle_since"] = 0.0
                elif st["peaked"] and gpu_pct <= 10:
                    if st["idle_since"] == 0.0:
                        st["idle_since"] = now
                    elif (now - st["idle_since"]) >= 25.0:
                        fired.append((wid, f"GPU 任务完成：{name}", f"显卡占用已从高负载回落至 {gpu_pct}%，训练/渲染任务大概率已完成！"))
            elif kind == "process" and target:
                running = _is_process_running(target)
                st = self._gpu_busy_seen.setdefault(wid, {"seen": False})
                if running:
                    st["seen"] = True
                elif st["seen"] and not running:
                    fired.append((wid, f"进程执行完成：{name}", f"电脑后台进程 {target} 已运行结束！"))

        for wid, title, msg in fired:
            with self._conn() as conn:
                conn.execute("UPDATE watchers SET status='done' WHERE id=?", (wid,))
                conn.commit()
            self._gpu_busy_seen.pop(wid, None)
            self.notify_board(title, msg, alert_type="info")

    # -------------------- 4. 4-Device Stream Deck Scene Macros --------------------

    def run_scene(self, scene_id, source="web"):
        scene_id = (scene_id or "").strip().lower()
        steps = []

        if scene_id == "work":
            ctrl_pc = self._hooks.get("control_pc")
            play_music = self._hooks.get("play_music")
            if ctrl_pc:
                try:
                    steps.append(ctrl_pc("open_app", "vscode") or "已尝试启动 VS Code")
                except Exception as e:
                    steps.append(f"IDE: {e}")
            if play_music:
                try:
                    steps.append(play_music("play", "天空之城") or "已播放专注轻音乐")
                except Exception:
                    pass
            self._post_to_board("/api/proactive/notify", {
                "type": "info",
                "title": "工作科研模式已就绪",
                "message": "已启动电脑开发环境 + 25 分钟专注番茄钟 + 轻音乐护航，祝你高效产出！",
            }, timeout=1.5)
            summary = "已执行【一键工作/科研模式】：" + "；".join(str(s)[:40] for s in steps)

        elif scene_id == "relax":
            ctrl_tab = self._hooks.get("control_tablet")
            if ctrl_tab:
                try:
                    steps.append(ctrl_tab("open_app", "哔哩哔哩") or "华为平板已打开B站")
                except Exception as e:
                    steps.append(f"平板: {e}")
            _win_mute_toggle()
            steps.append("电脑已切换静音")
            # Put board in ambient StandBy clock via MCP
            self._post_to_board("/mcp", {
                "jsonrpc": "2.0", "id": 91, "method": "tools/call",
                "params": {"name": "self.screen.set_standby", "arguments": {"enable": True}},
            }, timeout=1.5)
            summary = "已执行【一键摸鱼刷剧模式】：" + "；".join(str(s)[:40] for s in steps)

        elif scene_id == "goodnight":
            ctrl_tab = self._hooks.get("control_tablet")
            play_music = self._hooks.get("play_music")
            if play_music:
                try:
                    steps.append(play_music("play", "天空之城") or "已播助眠轻音乐")
                except Exception:
                    pass
                # Auto-stop sleep music after 15 minutes
                if self._sleep_music_timer:
                    self._sleep_music_timer.cancel()
                def _stop_sleep():
                    try:
                        pm = self._hooks.get("play_music")
                        if pm:
                            pm("pause", "")
                    except Exception:
                        pass
                self._sleep_music_timer = threading.Timer(15 * 60, _stop_sleep)
                self._sleep_music_timer.daemon = True
                self._sleep_music_timer.start()
                steps.append("15分钟后自动停播")
            if ctrl_tab:
                try:
                    ctrl_tab("key", "power")
                    steps.append("华为平板已锁屏")
                except Exception:
                    pass
            self._post_to_board("/mcp", {
                "jsonrpc": "2.0", "id": 92, "method": "tools/call",
                "params": {"name": "self.screen.set_standby", "arguments": {"enable": True}},
            }, timeout=1.5)
            # Delay monitor sleep by 2s so HTTP response returns cleanly first
            threading.Timer(2.0, _win_monitor_sleep).start()
            steps.append("电脑屏幕2秒后息屏")
            summary = "已执行【一键晚安模式】：晚安好梦！" + "；".join(str(s)[:36] for s in steps)

        elif scene_id == "care_msg":
            contact = self.settings.get("care_contact", "宝宝")
            city = self.settings.get("care_city", "郑州")
            get_weather = self._hooks.get("get_weather")
            wtxt = ""
            if get_weather:
                try:
                    wtxt = str(get_weather(city) or "")
                except Exception:
                    wtxt = ""
            short_w = wtxt.replace("\n", " ").strip()[:80]
            draft = (
                f"宝宝，刚看了下{city}今天天气（{short_w}），"
                f"出门记得多加件衣服别着凉，多喝热水，照顾好自己呀~"
            ) if short_w else (
                f"宝宝，{city}最近早晚温差大，出门记得多加衣服保暖，别着凉了，记得按时吃饭呀~"
            )
            cid = uuid.uuid4().hex[:10]
            with self._lock:
                self.pending_confirms[cid] = {
                    "id": cid,
                    "kind": "wechat_send",
                    "contact": contact,
                    "message": draft,
                    "created_at": datetime.datetime.now().strftime("%H:%M:%S"),
                }
            self.notify_board(
                f"确认发送微信给「{contact}」？",
                draft,
                alert_type="confirm",
                confirm_id=cid,
            )
            summary = f"已拟好给「{contact}」的天气关心消息并推送到大屏确认（confirm_id={cid}）"
            self.log_event("scene:care_msg", draft)
            return {"ok": True, "scene": scene_id, "summary": summary, "confirm_id": cid, "draft": draft}

        else:
            return {"ok": False, "error": f"未知场景: {scene_id}"}

        self.log_event(f"scene:{scene_id}", summary)
        return {"ok": True, "scene": scene_id, "summary": summary}

    def confirm_action(self, confirm_id, approved):
        with self._lock:
            item = self.pending_confirms.pop(confirm_id, None)
        if not item:
            return {"ok": False, "error": "该确认请求不存在或已处理"}
        if not approved:
            self.log_event("confirm_cancel", f"已取消发送给「{item['contact']}」")
            return {"ok": True, "approved": False, "summary": "已取消发送"}
        if item["kind"] == "wechat_send":
            ws = self._hooks.get("wechat_send")
            res = ws(item["contact"], item["message"]) if ws else "未挂载微信发送工具"
            self.log_event("confirm_sent", f"已发送微信给「{item['contact']}」: {str(res)[:80]}")
            return {"ok": True, "approved": True, "summary": str(res)}
        return {"ok": True, "approved": True}

    # -------------------- 5. Visual Presence Guard Events --------------------

    def handle_presence_event(self, event, face_id=0):
        event = (event or "").strip()
        if event == "master_arrived":
            city = self.settings.get("care_city", "郑州")
            get_weather = self._hooks.get("get_weather")
            wtxt = ""
            if get_weather:
                try:
                    wtxt = str(get_weather(city) or "").replace("\n", " ")[:60]
                except Exception:
                    pass
            active_w = len([w for w in self.list_watchers() if w["status"] == "active"])
            who = f"主人 ID#{face_id}" if face_id else "主人"
            msg = f"欢迎回来，{who}！" + (f"{city}天气：{wtxt}。" if wtxt else "") + (
                f"当前有 {active_w} 个后台哨兵值守中。" if active_w else "桌面一切就绪，随时听你差遣！"
            )
            self.notify_board("视觉迎宾简报", msg, alert_type="info")
            return {"ok": True, "briefing": msg}

        if event == "left_desk":
            locked = False
            if self.settings.get("auto_lock_on_leave"):
                locked = _win_lock_pc()
            self.log_event("presence:left_desk", "离座防窥触发" + ("（已自动锁电脑屏）" if locked else "（仅大屏休眠）"))
            return {"ok": True, "pc_locked": locked}

        if event == "stranger_alert":
            self.log_event("presence:stranger", "离座期间检测到陌生人靠近桌面，板端已静默抓拍存档！")
            return {"ok": True}

        return {"ok": False, "error": f"Unknown event: {event}"}

    def log_event(self, kind, detail):
        now = datetime.datetime.now().strftime("%m-%d %H:%M:%S")
        with self._conn() as conn:
            conn.execute("INSERT INTO events(kind, detail, created_at) VALUES(?,?,?)", (kind[:32], detail[:220], now))
            conn.execute("DELETE FROM events WHERE id NOT IN (SELECT id FROM events ORDER BY id DESC LIMIT 40)")
            conn.commit()

    def get_snapshot(self):
        with self._conn() as conn:
            ev_rows = conn.execute("SELECT id, kind, detail, created_at FROM events ORDER BY id DESC LIMIT 12").fetchall()
        with self._lock:
            return {
                "ok": True,
                "telemetry": dict(self.telemetry),
                "settings": dict(self.settings),
                "memories": self.list_memories(),
                "watchers": self.list_watchers(),
                "pending_confirms": list(self.pending_confirms.values()),
                "events": [dict(r) for r in ev_rows],
            }

    def update_settings(self, data):
        with self._lock:
            for k in ("telemetry_push_enabled", "auto_lock_on_leave"):
                if k in data:
                    self.settings[k] = bool(data[k])
            for k in ("care_contact", "care_city"):
                if k in data and str(data[k]).strip():
                    self.settings[k] = str(data[k]).strip()[:24]
        return dict(self.settings)

    def _background_loop(self):
        # Initial baseline sample
        self.sample_telemetry()
        time.sleep(1.0)
        while True:
            try:
                t = self.sample_telemetry()
                now = time.time()
                if self.settings.get("telemetry_push_enabled", True) and now >= self._board_backoff_until:
                    ok = self._post_to_board("/api/pc/telemetry", t, timeout=0.9)
                    with self._lock:
                        self.telemetry["board_push_ok"] = ok
                    if not ok:
                        # Board offline -> probe quietly every 12s instead of hammering every 1.5s
                        self._board_backoff_until = now + 12.0
                self._check_watchers()
            except Exception:
                pass
            time.sleep(1.5)


_INSTANCE = None


def get_proactive_os():
    global _INSTANCE
    if _INSTANCE is None:
        _INSTANCE = ProactiveOSEngine()
    return _INSTANCE
