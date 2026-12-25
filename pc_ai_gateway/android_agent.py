# -*- coding: utf-8 -*-
"""
Dual-Protocol Phone / Tablet Visual Control Agent for P4-Jarvis (小P):
  1. HarmonyOS NEXT (Huawei MatePad Pro / Mate 60/70): uses official `hdc.exe`
     - snapshot_display (screenshot), uinput (tap/swipe/key), uitest uiInput (Chinese text!), aa start (open app), tmode/tconn (wireless)
  2. Standard Android / HarmonyOS 2-4: uses `adb.exe`
     - screencap, input tap/swipe/text/keyevent, monkey (open app), tcpip/connect (wireless)
"""

import base64
import glob
import gzip
import io
import os
import re
import shutil
import subprocess
import tempfile
import time
import urllib.parse
import urllib.request

try:
    from PIL import Image
except Exception:
    Image = None

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
LOCAL_ADB = os.path.join(BASE_DIR, "platform-tools", "adb.exe")

# Android / HarmonyOS 2-4 package names
ANDROID_PACKAGES = {
    "微信": "com.tencent.mm",
    "wechat": "com.tencent.mm",
    "qq": "com.tencent.mobileqq",
    "抖音": "com.ss.android.ugc.aweme",
    "b站": "tv.danmaku.bili",
    "哔哩哔哩": "tv.danmaku.bili",
    "bilibili": "tv.danmaku.bili",
    "淘宝": "com.taobao.taobao",
    "京东": "com.jingdong.app.mall",
    "拼多多": "com.xunmeng.pinduoduo",
    "小红书": "com.xingin.xhs",
    "知乎": "com.zhihu.android",
    "网易云": "com.netease.cloudmusic",
    "网易云音乐": "com.netease.cloudmusic",
    "qq音乐": "com.tencent.qqmusic",
    "美团": "com.sankuai.meituan",
    "支付宝": "com.eg.android.AlipayGphone",
    "高德": "com.autonavi.minimap",
    "高德地图": "com.autonavi.minimap",
    "百度": "com.baidu.searchbox",
    "学习通": "com.chaoxing.mobile",
    "豆包": "com.larus.nova",
    "浏览器": "com.huawei.browser",
    "设置": "com.android.settings",
    "相机": "com.huawei.camera",
    "备忘录": "com.example.android.notepad",
}

# HarmonyOS NEXT (5.0+) bundle names + verified real mainElementName on user's MatePad Pro
HMOS_BUNDLES = {
    "微信": ("com.tencent.wechat", "EntryAbility"),
    "wechat": ("com.tencent.wechat", "EntryAbility"),
    "qq": ("com.tencent.mqq", "EntryAbility"),
    "抖音": ("com.ss.hm.ugc.aweme", "MainAbility"),
    "b站": ("yylx.danmaku.bili", "EntryAbility"),
    "哔哩哔哩": ("yylx.danmaku.bili", "EntryAbility"),
    "bilibili": ("yylx.danmaku.bili", "EntryAbility"),
    "得物": ("com.dewu.hos", "HomeAbility"),
    "毒": ("com.dewu.hos", "HomeAbility"),
    "汽水音乐": ("com.luna.hm.music", "MainAbility"),
    "喜马拉雅": ("com.ximalaya.ting.xmharmony", "MainBundleAbility"),
    "手机知网": ("net.cnki.sjzw", "EntryAbility"),
    "知网": ("net.cnki.sjzw", "EntryAbility"),
    "学习通": ("com.xuexitong.study", "EntryAbility"),
    "超星学习通": ("com.xuexitong.study", "EntryAbility"),
    "雨课堂": ("com.xuetangx.ykt.hos", "EntryAbility"),
    "百词斩": ("com.baicizhan.bcz.hm", "EntryAbility"),
    "夸克": ("com.quark.ohosbrowser", "EntryAbility"),
    "夸克浏览器": ("com.quark.ohosbrowser", "EntryAbility"),
    "网易有道词典": ("com.hm.youdao", "EntryAbility"),
    "有道词典": ("com.hm.youdao", "EntryAbility"),
    "有道": ("com.hm.youdao", "EntryAbility"),
    "大学搜题酱": ("com.daxuesoutijiang.hm", "EntryAbility"),
    "搜题酱": ("com.daxuesoutijiang.hm", "EntryAbility"),
    "扇贝": ("com.shanbay.hmsentence", "EntryAbility"),
    "番茄todo": ("com.kot32.hongmeng.tomatodo", "EntryAbility"),
    "番茄钟": ("com.kot32.hongmeng.tomatodo", "EntryAbility"),
    "知到": ("com.able.wisdomtreehm", "EntryAbility"),
    "智慧树": ("com.able.wisdomtreehm", "EntryAbility"),
    "小鹅通": ("com.xiaoe.client.huawei", "PhoneAbility"),
    "小鹅通学员版": ("com.xiaoe.client.huawei", "PhoneAbility"),
    "课程伴侣": ("com.umooc.course", "EntryAbility"),
    "优学院": ("com.umooc.course", "EntryAbility"),
    "cctalk": ("hongmeng.hujiang.cctalk", "EntryAbility"),
    "csdn": ("net.csdn.csdnplusoh", "EntryAbility"),
    "驾考": ("com.jiaxiao.driveharmony", "EntryAbility"),
    "驾校": ("com.jiaxiao.driveharmony", "EntryAbility"),
    "wps": ("cn.wps.office.hap", "FileTurboScanAbility"),
    "卓易通": ("com.droi.tong", "EntryAbility"),
    "出境易": ("com.easy.hmos.abroad", "EntryAbility"),
    "淘宝": ("com.taobao.taobao4hmos", "EntryAbility"),
    "京东": ("com.jd.hm.mall", "EntryAbility"),
    "小红书": ("com.xingin.xhs_hos", "EntryAbility"),
    "知乎": ("com.zhihu.hmos", "EntryAbility"),
    "网易云": ("com.netease.cloudmusic.hm", "EntryAbility"),
    "网易云音乐": ("com.netease.cloudmusic.hm", "EntryAbility"),
    "qq音乐": ("com.tencent.hm.qqmusic", "EntryAbility"),
    "美团": ("com.sankuai.hmeituan", "EntryAbility"),
    "支付宝": ("com.alipay.mobile.client", "EntryAbility"),
    "高德": ("com.amap.hmapp", "EntryAbility"),
    "高德地图": ("com.amap.hmapp", "EntryAbility"),
    "豆包": ("com.larus.nova.hm", "MainAbility"),
    "百度网盘": ("com.baidu.netdisk.hmos", "EntryAbility"),
    "腾讯会议": ("com.tencent.meeting.app", "NXHostUIAbility"),
    "qq邮箱": ("com.tencent.qqmail.hmos", "EntryAbility"),
    "微信读书": ("com.tencent.weread.hmos", "EntryAbility"),
    "企业微信": ("com.tencent.wework.hmos", "EntryAbility"),
    "浏览器": ("com.huawei.hmos.browser", "MainAbility"),
    "华为浏览器": ("com.huawei.hmos.browser", "MainAbility"),
    "设置": ("com.huawei.hmos.settings", "com.huawei.hmos.settings.MainAbility"),
    "相机": ("com.huawei.hmos.camera", "com.huawei.hmos.camera.MainAbility"),
    "备忘录": ("com.huawei.hmos.notepad", "MainAbility"),
    "计算器": ("com.huawei.hmos.calculator", "MainAbility"),
    "图库": ("com.huawei.hmos.photos", "com.huawei.hmos.photos.MainAbility"),
    "华为视频": ("com.huawei.hmsapp.himovie", "EntryAbility"),
}

ADB_KEY_CODES = {
    "home": "3", "back": "4", "enter": "66", "recent": "187",
    "vol_up": "24", "vol_down": "25", "mute": "164", "power": "26",
    "wakeup": "224", "sleep": "223", "paste": "279",
}

HDC_KEY_CODES = {
    "home": "1", "back": "2", "enter": "2054", "vol_up": "16",
    "vol_down": "17", "power": "18", "wakeup": "18",
}


def _find_hdc_bin():
    candidates = [
        os.path.join(BASE_DIR, "hdc-tools", "hdc.exe"),
        os.path.join(BASE_DIR, "hdc-tools", "toolchains", "hdc.exe"),
        os.path.join(BASE_DIR, "toolchains", "hdc.exe"),
    ]
    for pat in (
        os.path.join(BASE_DIR, "hdc-tools", "**", "hdc.exe"),
        os.path.join(os.path.expanduser("~"), "Desktop", "**", "hdc.exe"),
    ):
        candidates.extend(glob.glob(pat, recursive=True)[:3])
    for c in candidates:
        if os.path.isfile(c):
            return c
    return shutil.which("hdc")


def _find_adb_bin():
    if os.path.isfile(LOCAL_ADB):
        return LOCAL_ADB
    return shutil.which("adb")


def _run_cmd(cmd, timeout=12, binary=False):
    try:
        p = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
            creationflags=0x08000000 if os.name == "nt" else 0,
        )
        if binary:
            return p.returncode, p.stdout, p.stderr.decode("utf-8", "replace")
        return p.returncode, p.stdout.decode("utf-8", "replace"), p.stderr.decode("utf-8", "replace")
    except FileNotFoundError:
        return -1, b"" if binary else "", f"未找到命令: {cmd[0]}"
    except subprocess.TimeoutExpired:
        return -2, b"" if binary else "", "设备命令超时"
    except Exception as e:
        return -3, b"" if binary else "", str(e)


def _run_adb(args, timeout=12, binary=False, serial=None):
    exe = _find_adb_bin() or "adb"
    cmd = [exe]
    if serial:
        cmd += ["-s", serial]
    cmd += args
    return _run_cmd(cmd, timeout=timeout, binary=binary)


def _run_hdc(args, timeout=12, binary=False, serial=None):
    exe = _find_hdc_bin() or "hdc"
    cmd = [exe]
    if serial:
        cmd += ["-t", serial]
    cmd += args
    return _run_cmd(cmd, timeout=timeout, binary=binary)


_HMOS_ABILITY_CACHE = {}
_LAST_WIRELESS_TARGET = ""
_HDC_TARGET_FILE = os.path.join(BASE_DIR, ".hdc_last_target")


def _load_saved_hdc_target():
    global _LAST_WIRELESS_TARGET
    if _LAST_WIRELESS_TARGET:
        return _LAST_WIRELESS_TARGET
    try:
        if os.path.isfile(_HDC_TARGET_FILE):
            t = open(_HDC_TARGET_FILE, "r", encoding="utf-8").read().strip()
            if t and ":" in t:
                _LAST_WIRELESS_TARGET = t
                return t
    except Exception:
        pass
    return ""


def _save_hdc_target(target):
    global _LAST_WIRELESS_TARGET
    if target and ":" in target:
        _LAST_WIRELESS_TARGET = target
        try:
            with open(_HDC_TARGET_FILE, "w", encoding="utf-8") as f:
                f.write(target)
        except Exception:
            pass


def _autodiscover_wireless_hdc_targets():
    """Fast (<0.7s) parallel TCP:5555 probe on active hotspot/LAN subnet to auto-reconnect Huawei MatePad Pro."""
    import concurrent.futures
    import socket

    prefixes = []
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if ip.startswith("172.20.10."):
                prefixes.insert(0, "172.20.10.")
            elif ip.startswith(("192.168.", "10.")) and not ip.startswith(("192.168.56.", "192.168.128.", "192.168.174.")):
                p = ".".join(ip.split(".")[:3]) + "."
                if p not in prefixes:
                    prefixes.append(p)
    except Exception:
        pass
    if "172.20.10." not in prefixes:
        prefixes.insert(0, "172.20.10.")

    def _probe(ip):
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(0.6)
        try:
            s.connect((ip, 5555))
            return f"{ip}:5555"
        except Exception:
            return ""
        finally:
            try:
                s.close()
            except Exception:
                pass

    hits = []
    for pref in prefixes[:2]:
        end_host = 15 if pref == "172.20.10." else 40
        ips = [f"{pref}{i}" for i in range(2, end_host)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=20) as ex:
            for hit in ex.map(_probe, ips):
                if hit and hit not in hits:
                    hits.append(hit)
    return hits


def _hmos_get_main_ability(serial, bundle, default_ability="EntryAbility"):
    if bundle in _HMOS_ABILITY_CACHE:
        return _HMOS_ABILITY_CACHE[bundle]
    rc, out, _ = _run_hdc(["shell", "bm", "dump", "-n", bundle], timeout=8, serial=serial)
    m = re.search(r'"mainElementName"\s*:\s*"([^"]+)"', out)
    if m:
        _HMOS_ABILITY_CACHE[bundle] = m.group(1)
        return m.group(1)
    return default_ability


def get_connected_device():
    """
    Auto-detect connected device (with persisted & subnet auto-discovery wireless HDC reconnect).
    Returns (protocol, serial, status_msg) where protocol is 'hdc', 'adb', or None.
    """
    hdc_exe = _find_hdc_bin()
    if hdc_exe:
        rc, out, _ = _run_hdc(["list", "targets"], timeout=6)
        if rc == 0:
            for line in out.splitlines():
                t = line.strip()
                if t and "[Empty]" not in t and "fail" not in t.lower():
                    if ":" in t:
                        _save_hdc_target(t)
                    return "hdc", t, "OK (HarmonyOS NEXT HDC)"

        candidates = []
        saved = _load_saved_hdc_target()
        if saved:
            candidates.append(saved)
        for auto_hit in _autodiscover_wireless_hdc_targets():
            if auto_hit not in candidates:
                candidates.append(auto_hit)

        for cand in candidates:
            _run_hdc(["tconn", cand], timeout=4)
            rc2, out2, _ = _run_hdc(["list", "targets"], timeout=4)
            if rc2 == 0:
                for line in out2.splitlines():
                    t = line.strip()
                    if t and "[Empty]" not in t and "fail" not in t.lower():
                        if ":" in t:
                            _save_hdc_target(t)
                        return "hdc", t, "OK (HarmonyOS NEXT HDC)"

    adb_exe = _find_adb_bin()
    if adb_exe:
        rc, out, _ = _run_adb(["devices"], timeout=6)
        if rc == 0:
            unauth = []
            for line in out.splitlines()[1:]:
                parts = line.strip().split()
                if len(parts) >= 2:
                    if parts[1] == "device":
                        return "adb", parts[0], "OK (Android ADB)"
                    if parts[1] == "unauthorized":
                        unauth.append(parts[0])
            if unauth:
                return None, None, f"检测到安卓设备 {unauth[0]}，请在屏幕上点击「始终允许 USB 调试」。"

    if not hdc_exe:
        return None, None, (
            "未检测到已授权设备。你的华为 MatePad Pro 为纯血鸿蒙（HDC 接口），"
            "请下载华为官方 Command Line Tools 并将其中的 toolchains 文件夹（含 hdc.exe）放入 "
            "pc_ai_gateway\\hdc-tools\\ 目录后即可直接操控。"
        )
    return None, None, "未检测到已连接的华为平板/安卓手机，请检查数据线或无线调试连接。"


def _get_screen_size(proto, serial):
    if proto == "hdc":
        rc, out, _ = _run_hdc(["shell", "hidumper", "-s", "RenderService", "-a", "screen"], timeout=6, serial=serial)
        m = re.search(r"activeMode:\s*(\d+)x(\d+)", out) or re.search(r"(\d{3,4})x(\d{3,4})", out)
        if m:
            return int(m.group(1)), int(m.group(2))
        return 2800, 1840
    rc, out, _ = _run_adb(["shell", "wm", "size"], timeout=5, serial=serial)
    w, h = 2560, 1600
    m = re.search(r"Override size:\s*(\d+)x(\d+)", out) or re.search(r"Physical size:\s*(\d+)x(\d+)", out)
    if m:
        w, h = int(m.group(1)), int(m.group(2))
    rc2, out2, _ = _run_adb(["shell", "dumpsys", "input"], timeout=5, serial=serial)
    m2 = re.search(r"SurfaceOrientation:\s*(\d)", out2)
    if m2 and int(m2.group(1)) in (1, 3):
        w, h = h, w
    return w, h


def _encode_screen_bytes(raw_bytes, save_capture_fn, fallback_size):
    if Image is not None:
        im = Image.open(io.BytesIO(raw_bytes)).convert("RGB")
        orig_w, orig_h = im.size
        max_side = 1280
        if max(orig_w, orig_h) > max_side:
            scale = max_side / float(max(orig_w, orig_h))
            im = im.resize((int(orig_w * scale), int(orig_h * scale)), Image.LANCZOS)
        buf = io.BytesIO()
        im.save(buf, format="JPEG", quality=78)
        jpg = buf.getvalue()
    else:
        jpg = raw_bytes
        orig_w, orig_h = fallback_size
    fname = save_capture_fn(jpg, prefix="phone")
    b64 = base64.b64encode(jpg).decode("ascii")
    return f"data:image/jpeg;base64,{b64}", fname, (orig_w, orig_h)


def tool_capture_phone_screen(save_capture_fn):
    proto, serial, msg = get_connected_device()
    if not proto:
        return None, "", msg

    if proto == "hdc":
        remote = "/data/local/tmp/xiaop_screen.jpeg"
        local_tmp = os.path.join(tempfile.gettempdir(), "xiaop_hmos_screen.jpeg")
        try:
            if os.path.exists(local_tmp):
                os.remove(local_tmp)
        except Exception:
            pass
        rc, out, err = _run_hdc(["shell", "snapshot_display", "-f", remote], timeout=10, serial=serial)
        if rc != 0:
            return None, "", f"鸿蒙平板截屏失败: {(out + err).strip()[:160]}"
        rc2, out2, err2 = _run_hdc(["file", "recv", remote, local_tmp], timeout=10, serial=serial)
        if rc2 != 0 or not os.path.isfile(local_tmp):
            return None, "", f"拉取鸿蒙平板截屏失败: {(out2 + err2).strip()[:160]}"
        with open(local_tmp, "rb") as f:
            raw = f.read()
        durl, fname, (ow, oh) = _encode_screen_bytes(raw, save_capture_fn, (2800, 1840))
        return durl, fname, f"已截取华为 MatePad Pro（纯血鸿蒙）当前屏幕（{ow}x{oh}，0~1000 归一化坐标），可直接调用 control_phone 点击/滑动/输入。"

    rc, png_bytes, err = _run_adb(["exec-out", "screencap", "-p"], timeout=12, binary=True, serial=serial)
    if rc != 0 or not png_bytes or len(png_bytes) < 500:
        return None, "", f"安卓截屏失败: {err or '返回空数据'}"
    durl, fname, (ow, oh) = _encode_screen_bytes(png_bytes, save_capture_fn, _get_screen_size(proto, serial))
    return durl, fname, f"已截取安卓设备当前屏幕（{ow}x{oh}，0~1000 归一化坐标），可直接调用 control_phone 点击/滑动/输入。"


def fetch_bilibili_bvs(keyword="", limit=5):
    """Fetch top Bilibili video BV IDs in ~0.3s (zero browser/vision overhead!)."""
    kw = (keyword or "").strip()
    url = (
        "https://search.bilibili.com/all?keyword=" + urllib.parse.quote(kw)
        if kw
        else "https://www.bilibili.com/v/popular/all"
    )
    try:
        req = urllib.request.Request(
            url,
            headers={
                "User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/126.0.0.0 Safari/537.36",
                "Accept-Encoding": "gzip",
                "Referer": "https://www.bilibili.com/",
            },
        )
        r = urllib.request.urlopen(req, timeout=6)
        raw = r.read()
        if r.headers.get("Content-Encoding") == "gzip":
            raw = gzip.decompress(raw)
        html = raw.decode("utf-8", "ignore")
        bvs = list(dict.fromkeys(re.findall(r"BV1[0-9A-Za-z]{9}", html)))
        return bvs[:limit]
    except Exception:
        return []


def tool_control_phone(action, target="", x=None, y=None, x2=None, y2=None, duration_ms=300):
    action = (action or "").strip().lower()
    target = (target or "").strip()

    proto, serial, msg = get_connected_device()
    if not proto:
        return msg

    if action == "status":
        w, h = _get_screen_size(proto, serial)
        return f"设备已连接（协议 {proto.upper()}，序列号 {serial}，屏幕 {w}x{h}）。"

    if action == "enable_wireless":
        if ":" in serial:
            return f"设备已处于无线连接状态（{serial}）。"
        if proto == "hdc":
            rc, out, _ = _run_hdc(["shell", "ifconfig", "wlan0"], timeout=5, serial=serial)
            m = re.search(r"inet addr:(\d+\.\d+\.\d+\.\d+)", out) or re.search(r"inet\s+(\d+\.\d+\.\d+\.\d+)", out)
            if not m:
                return "未读取到鸿蒙平板 Wi-Fi IP，请确认平板已连接与电脑相同的 Wi-Fi。"
            ip = m.group(1)
            _run_hdc(["tmode", "port", "5555"], timeout=8, serial=serial)
            time.sleep(1.5)
            rc2, out2, err2 = _run_hdc(["tconn", f"{ip}:5555"], timeout=10)
            return f"已为鸿蒙平板开启无线 HDC ({ip}:5555)：{(out2 + err2).strip()}"
        rc, out, _ = _run_adb(["shell", "ip", "-f", "inet", "addr", "show", "wlan0"], timeout=5, serial=serial)
        m = re.search(r"inet\s+(\d+\.\d+\.\d+\.\d+)", out)
        if not m:
            return "未读取到设备 Wi-Fi IP，请确认设备与电脑在同一 Wi-Fi 下。"
        ip = m.group(1)
        _run_adb(["tcpip", "5555"], timeout=8, serial=serial)
        time.sleep(1.5)
        rc2, out2, err2 = _run_adb(["connect", f"{ip}:5555"], timeout=10)
        return f"无线 ADB 连接 {ip}:5555 结果：{(out2 + err2).strip()}"

    if action == "search_bilibili":
        kw = target or "热门"
        if proto == "hdc":
            uri = f"bilibili://search?keyword={urllib.parse.quote(kw)}"
            rc, out, err = _run_hdc(
                ["shell", "aa", "start", "-b", "yylx.danmaku.bili", "-a", "EntryAbility", "-U", uri],
                timeout=10,
                serial=serial,
            )
            if "successfully" in (out + err).lower():
                return f"已在华为 MatePad Pro 的 B站中直接搜索「{kw}」。"
            return f"平板 B站搜索失败：{(out + err).strip()[:120]}"
        uri = f"bilibili://search?keyword={urllib.parse.quote(kw)}"
        _run_adb(["shell", "am", "start", "-a", "android.intent.action.VIEW", "-d", uri], timeout=8, serial=serial)
        return f"已在设备 B站中搜索「{kw}」。"

    if action == "play_bilibili":
        kw = target.strip()
        bvs = fetch_bilibili_bvs(kw, limit=3)
        if not bvs:
            # Fallback to opening Bilibili search or home
            return tool_control_phone("search_bilibili" if kw else "open_app", kw or "B站")
        bvid = bvs[0]
        uri = f"bilibili://video/{bvid}"
        if proto == "hdc":
            rc, out, err = _run_hdc(
                ["shell", "aa", "start", "-b", "yylx.danmaku.bili", "-a", "EntryAbility", "-U", uri],
                timeout=10,
                serial=serial,
            )
            if "successfully" in (out + err).lower():
                return f"已在华为 MatePad Pro 的 B站直接打开并播放{('「' + kw + '」的') if kw else '热门'}第一个视频（{bvid}）！"
            return f"平板播放 B站视频失败：{(out + err).strip()[:120]}"
        _run_adb(["shell", "am", "start", "-a", "android.intent.action.VIEW", "-d", uri], timeout=8, serial=serial)
        return f"已在设备 B站直接播放{('「' + kw + '」的') if kw else '热门'}第一个视频（{bvid}）！"

    if action == "close_app":
        if not target:
            # No specific app named -> return cleanly to Home screen
            return tool_control_phone("home")
        tl = target.lower()
        if proto == "hdc":
            entry = HMOS_BUNDLES.get(target) or HMOS_BUNDLES.get(tl)
            if not entry:
                for k, v in HMOS_BUNDLES.items():
                    if k in tl or tl in k:
                        entry = v
                        break
            if not entry:
                rc, out, _ = _run_hdc(["shell", "bm", "dump", "-a"], timeout=8, serial=serial)
                for line in out.splitlines():
                    b = line.strip()
                    if tl in b.lower():
                        entry = (b, "EntryAbility")
                        break
            if entry:
                bundle = entry[0]
                rc, out, err = _run_hdc(["shell", "aa", "force-stop", bundle], timeout=8, serial=serial)
                _run_hdc(["shell", "uitest", "uiInput", "keyEvent", "Home"], timeout=5, serial=serial)
                combined = (out + err).strip()
                if rc == 0 or "successfully" in combined.lower():
                    return f"已在华为 MatePad Pro 上强制关闭并退出「{target}」({bundle})，已返回桌面。"
                return f"尝试关闭平板「{target}」({bundle})：{combined[:120]}"
            _run_hdc(["shell", "uitest", "uiInput", "keyEvent", "Home"], timeout=5, serial=serial)
            return f"未匹配到「{target}」包名，已通过 Home 键返回华为平板桌面。"
        pkg = ANDROID_PACKAGES.get(target) or ANDROID_PACKAGES.get(tl)
        if not pkg:
            for k, v in ANDROID_PACKAGES.items():
                if k in tl or tl in k:
                    pkg = v
                    break
        if pkg:
            _run_adb(["shell", "am", "force-stop", pkg], timeout=6, serial=serial)
            _run_adb(["shell", "input", "keyevent", "3"], timeout=5, serial=serial)
            return f"已在设备上强制关闭「{target}」({pkg}) 并返回桌面。"
        _run_adb(["shell", "input", "keyevent", "3"], timeout=5, serial=serial)
        return f"已按 Home 键退出当前界面。"

    if action == "open_app":
        if not target:
            return "缺少要打开的 App 名称。"
        tl = target.lower()
        if proto == "hdc":
            entry = HMOS_BUNDLES.get(target) or HMOS_BUNDLES.get(tl)
            if not entry:
                for k, v in HMOS_BUNDLES.items():
                    if k in tl or tl in k:
                        entry = v
                        break
            if not entry:
                rc, out, _ = _run_hdc(["shell", "bm", "dump", "-a"], timeout=8, serial=serial)
                for line in out.splitlines():
                    b = line.strip()
                    if tl in b.lower():
                        entry = (b, "EntryAbility")
                        break
            if not entry:
                return f"未找到「{target}」的鸿蒙包名，请先截屏 capture_phone_screen 直接点击桌面图标。"
            bundle, ability = entry
            rc, out, err = _run_hdc(["shell", "aa", "start", "-b", bundle, "-a", ability], timeout=10, serial=serial)
            combined = (out + err).strip()
            if "error:" in combined.lower() or "failed" in combined.lower():
                real_ab = _hmos_get_main_ability(serial, bundle, ability)
                if real_ab and real_ab != ability:
                    rc, out, err = _run_hdc(["shell", "aa", "start", "-b", bundle, "-a", real_ab], timeout=10, serial=serial)
                    combined = (out + err).strip()
            time.sleep(1.0)
            if "successfully" in combined.lower():
                return f"已在华为 MatePad Pro 上成功打开「{target}」({bundle})。"
            return f"尝试在平板打开「{target}」({bundle}) 失败：{combined[:160]}"

        pkg = ANDROID_PACKAGES.get(target) or ANDROID_PACKAGES.get(tl)
        if not pkg:
            for k, v in ANDROID_PACKAGES.items():
                if k in tl or tl in k:
                    pkg = v
                    break
        if not pkg:
            return f"未找到「{target}」对应的安卓包名，建议先截屏直接点击图标。"
        _run_adb(["shell", "input", "keyevent", "224"], timeout=4, serial=serial)
        _run_adb(["shell", "monkey", "-p", pkg, "-c", "android.intent.category.LAUNCHER", "1"], timeout=10, serial=serial)
        time.sleep(1.2)
        return f"已在设备上打开「{target}」({pkg})。"

    if action == "tap":
        if x is None or y is None:
            return "点击失败：缺少 x 或 y 坐标（0~1000），请先调用 capture_phone_screen 截屏确认。"
        w, h = _get_screen_size(proto, serial)
        px = max(0, min(w - 1, int(float(x) * w / 1000.0)))
        py = max(0, min(h - 1, int(float(y) * h / 1000.0)))
        if proto == "hdc":
            _run_hdc(["shell", "uinput", "-T", "-c", str(px), str(py)], timeout=6, serial=serial)
        else:
            _run_adb(["shell", "input", "tap", str(px), str(py)], timeout=6, serial=serial)
        time.sleep(0.5)
        return f"已在平板屏幕 ({int(x)}, {int(y)}) [像素 {px},{py}] 执行点击。"

    if action in ("swipe", "swipe_up", "swipe_down", "swipe_left", "swipe_right"):
        w, h = _get_screen_size(proto, serial)
        if action == "swipe_up":
            x, y, x2, y2 = 500, 760, 500, 240
        elif action == "swipe_down":
            x, y, x2, y2 = 500, 260, 500, 760
        elif action == "swipe_left":
            x, y, x2, y2 = 800, 500, 200, 500
        elif action == "swipe_right":
            x, y, x2, y2 = 200, 500, 800, 500
        if None in (x, y, x2, y2):
            return "滑动失败：缺少坐标。"
        px1 = max(0, min(w - 1, int(float(x) * w / 1000.0)))
        py1 = max(0, min(h - 1, int(float(y) * h / 1000.0)))
        px2 = max(0, min(w - 1, int(float(x2) * w / 1000.0)))
        py2 = max(0, min(h - 1, int(float(y2) * h / 1000.0)))
        dur = max(100, min(2000, int(duration_ms or 300)))
        if proto == "hdc":
            _run_hdc(["shell", "uinput", "-T", "-m", str(px1), str(py1), str(px2), str(py2), str(dur)], timeout=6, serial=serial)
        else:
            _run_adb(["shell", "input", "swipe", str(px1), str(py1), str(px2), str(py2), str(dur)], timeout=6, serial=serial)
        time.sleep(0.4)
        return f"已在平板屏幕执行滑动 ({action})。"

    if action == "type_text":
        if not target:
            return "缺少要输入的文字。"
        if proto == "hdc":
            # HarmonyOS NEXT native uitest supports Chinese directly!
            w, h = _get_screen_size(proto, serial)
            px = int(float(x) * w / 1000.0) if x is not None else w // 2
            py = int(float(y) * h / 1000.0) if y is not None else int(h * 0.85)
            safe = target.replace('"', '\\"')
            _run_hdc(["shell", "uitest", "uiInput", "inputText", str(px), str(py), f'"{safe}"'], timeout=8, serial=serial)
            return f"已向华为 MatePad Pro 输入文字：{target}"
        is_ascii = all(ord(ch) < 128 for ch in target)
        if is_ascii:
            safe = target.replace(" ", "%s").replace("'", "").replace('"', "")
            _run_adb(["shell", "input", "text", safe], timeout=6, serial=serial)
            return f"已输入文字：{target}"
        safe_q = target.replace("'", "'\\''")
        rc, out, err = _run_adb(["shell", f"cmd clipboard set-text '{safe_q}'"], timeout=6, serial=serial)
        if rc == 0 and "unknown command" not in (out + err).lower():
            time.sleep(0.2)
            _run_adb(["shell", "input", "keyevent", "279"], timeout=5, serial=serial)
            return f"已通过剪贴板粘贴中文：{target}"
        return "设备限制直接 ADB 中文输入，请安装 ADBKeyBoard 或改用电脑端发送。"

    if action in ("home", "back", "recent", "wakeup", "power"):
        target = action
        action = "key"

    if action in ("key", "press_key"):
        key_name = (target or "home").strip().lower()
        if proto == "hdc":
            # HarmonyOS NEXT 5.0+ native uitest uiInput keyEvent works reliably for Home/Back/Power!
            ui_map = {"home": "Home", "back": "Back", "power": "Power", "wakeup": "Power"}
            if key_name in ui_map:
                rc, out, err = _run_hdc(["shell", "uitest", "uiInput", "keyEvent", ui_map[key_name]], timeout=6, serial=serial)
                return f"已在华为 MatePad Pro 执行系统按键：{key_name} ({(out + err).strip() or 'OK'})"
            k = HDC_KEY_CODES.get(key_name, key_name)
            _run_hdc(["shell", "uinput", "-K", "-d", str(k), "-u", str(k)], timeout=5, serial=serial)
        else:
            k = ADB_KEY_CODES.get(key_name, key_name)
            _run_adb(["shell", "input", "keyevent", str(k)], timeout=5, serial=serial)
        return f"已发送按键：{key_name}"

    return f"不支持的操作类型：{action}"
