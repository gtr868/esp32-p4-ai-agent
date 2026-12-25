#!/usr/bin/env python3
"""
小P (P4-Jarvis) 音乐点歌与播放引擎
支持:
  1. 5 首内置舒缓钢琴/八音盒纯音乐 WAV（首次启动自动生成，16kHz 清晰和声，零版权/零网络延迟）
  2. 自动扫描 pc_ai_gateway/music/ 和 Windows 用户的 ~/Music 里的任意本地 MP3/WAV/M4A
  3. Windows 原生 winmm.dll (MCI) 后台直出电脑音响播放（支持播放/暂停/恢复/停止/切歌/音量）
  4. 支持一键推送到 ESP32-P4 开发板 8Ω 2W 喇叭播放
  5. 点播任意流行歌/歌手（如"周杰伦的晴天"）时自动打开网易云音乐/B站在线搜索播放
"""

import ctypes
import glob
import math
import os
import queue
import struct
import threading
import urllib.parse
import wave
import webbrowser

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
MUSIC_DIR = os.path.join(BASE_DIR, "music")
os.makedirs(MUSIC_DIR, exist_ok=True)

NOTE_FREQ = {
    "R": 0.0,
    "C3": 130.81, "D3": 146.83, "E3": 164.81, "F3": 174.61, "G3": 196.00, "A3": 220.00, "B3": 246.94,
    "C4": 261.63, "D4": 293.66, "E4": 329.63, "F4": 349.23, "G4": 392.00, "G#4": 415.30, "A4": 440.00, "B4": 493.88,
    "C5": 523.25, "D5": 587.33, "D#5": 622.25, "E5": 659.25, "F5": 698.46, "F#5": 739.99, "G5": 783.99, "A5": 880.00, "B5": 987.77,
    "C6": 1046.50,
}

# Built-in musical box / warm piano melodies (melody_note, bass_note, beats)
BUILTIN_TRACKS = [
    (
        "01_天空之城_八音盒.wav",
        "天空之城 (八音盒)",
        108,
        [
            ("A4", "A3", 0.5), ("B4", "A3", 0.5), ("C5", "A3", 1.5), ("B4", "E3", 0.5), ("C5", "A3", 1.0), ("E5", "A3", 1.0),
            ("B4", "E3", 3.0), ("E4", "E3", 0.5), ("E4", "E3", 0.5),
            ("A4", "F3", 1.5), ("G4", "F3", 0.5), ("A4", "F3", 1.0), ("C5", "C3", 1.0),
            ("G4", "C3", 3.0), ("E4", "C3", 1.0),
            ("F4", "D3", 1.5), ("E4", "D3", 0.5), ("F4", "D3", 0.5), ("C5", "D3", 1.5),
            ("E4", "A3", 2.0), ("R", "A3", 0.5), ("C5", "A3", 0.5), ("C5", "A3", 0.5), ("C5", "A3", 0.5),
            ("B4", "E3", 1.5), ("G#4", "E3", 0.5), ("G#4", "E3", 1.0), ("B4", "E3", 1.0),
            ("B4", "E3", 3.0), ("A4", "A3", 0.5), ("B4", "A3", 0.5),
            ("C5", "A3", 1.5), ("B4", "E3", 0.5), ("C5", "A3", 1.0), ("E5", "A3", 1.0),
            ("B4", "E3", 3.0), ("E4", "E3", 1.0),
            ("A4", "F3", 1.5), ("G4", "F3", 0.5), ("A4", "F3", 1.0), ("C5", "C3", 1.0),
            ("G4", "C3", 3.0), ("E4", "C3", 1.0),
            ("F4", "D3", 1.0), ("C5", "D3", 0.5), ("B4", "E3", 1.5), ("C5", "A3", 1.0),
            ("D5", "D3", 1.0), ("E5", "E3", 1.0), ("C5", "A3", 2.0),
            ("C5", "F3", 0.5), ("B4", "E3", 0.5), ("A4", "A3", 1.0), ("A4", "A3", 0.5), ("G#4", "E3", 1.0), ("A4", "A3", 2.5),
        ],
    ),
    (
        "02_卡农_舒缓钢琴.wav",
        "卡农 (舒缓钢琴)",
        96,
        [
            ("E5", "C3", 2.0), ("D5", "G3", 2.0), ("C5", "A3", 2.0), ("B4", "E3", 2.0),
            ("A4", "F3", 2.0), ("G4", "C3", 2.0), ("A4", "F3", 2.0), ("B4", "G3", 2.0),
            ("C5", "C3", 1.0), ("E5", "C3", 1.0), ("G5", "G3", 1.0), ("D5", "G3", 1.0),
            ("E5", "A3", 1.0), ("C5", "A3", 1.0), ("B4", "E3", 1.0), ("G4", "E3", 1.0),
            ("A4", "F3", 1.0), ("C5", "F3", 1.0), ("G4", "C3", 1.0), ("E4", "C3", 1.0),
            ("F4", "F3", 1.0), ("A4", "F3", 1.0), ("G4", "G3", 1.0), ("B4", "G3", 1.0),
            ("C5", "C3", 0.5), ("B4", "C3", 0.5), ("C5", "C3", 0.5), ("E5", "C3", 0.5),
            ("D5", "G3", 0.5), ("C5", "G3", 0.5), ("B4", "G3", 0.5), ("D5", "G3", 0.5),
            ("C5", "A3", 0.5), ("B4", "A3", 0.5), ("A4", "A3", 0.5), ("C5", "A3", 0.5),
            ("B4", "E3", 1.0), ("G4", "E3", 1.0),
            ("A4", "F3", 1.0), ("C5", "C3", 1.0), ("D5", "G3", 1.0), ("C5", "C3", 3.0),
        ],
    ),
    (
        "03_致爱丽丝_钢琴.wav",
        "致爱丽丝 (经典钢琴)",
        124,
        [
            ("E5", "R", 0.5), ("D#5", "R", 0.5), ("E5", "R", 0.5), ("D#5", "R", 0.5), ("E5", "R", 0.5), ("B4", "R", 0.5),
            ("D5", "R", 0.5), ("C5", "R", 0.5), ("A4", "A3", 1.5),
            ("C4", "A3", 0.5), ("E4", "A3", 0.5), ("A4", "A3", 0.5), ("B4", "E3", 1.5),
            ("E4", "E3", 0.5), ("G#4", "E3", 0.5), ("B4", "E3", 0.5), ("C5", "A3", 1.5),
            ("E4", "A3", 0.5), ("E5", "R", 0.5), ("D#5", "R", 0.5), ("E5", "R", 0.5), ("D#5", "R", 0.5), ("E5", "R", 0.5), ("B4", "R", 0.5),
            ("D5", "R", 0.5), ("C5", "R", 0.5), ("A4", "A3", 1.5),
            ("C4", "A3", 0.5), ("E4", "A3", 0.5), ("A4", "A3", 0.5), ("B4", "E3", 1.5),
            ("E4", "E3", 0.5), ("C5", "E3", 0.5), ("B4", "E3", 0.5), ("A4", "A3", 2.0),
            ("B4", "G3", 0.5), ("C5", "G3", 0.5), ("D5", "G3", 0.5), ("E5", "C3", 1.5),
            ("G4", "C3", 0.5), ("F5", "G3", 0.5), ("E5", "G3", 0.5), ("D5", "G3", 1.5),
            ("F4", "G3", 0.5), ("E5", "A3", 0.5), ("D5", "A3", 0.5), ("C5", "A3", 1.5),
            ("E4", "E3", 0.5), ("D5", "E3", 0.5), ("C5", "E3", 0.5), ("B4", "E3", 2.0),
            ("E5", "A3", 0.5), ("D#5", "A3", 0.5), ("E5", "A3", 0.5), ("B4", "E3", 0.5), ("D5", "E3", 0.5), ("C5", "A3", 0.5), ("A4", "A3", 2.5),
        ],
    ),
    (
        "04_小星星变奏_助眠.wav",
        "小星星变奏曲 (助眠)",
        104,
        [
            ("C5", "C3", 1.0), ("C5", "C3", 1.0), ("G5", "G3", 1.0), ("G5", "G3", 1.0),
            ("A5", "F3", 1.0), ("A5", "F3", 1.0), ("G5", "C3", 2.0),
            ("F5", "F3", 1.0), ("F5", "F3", 1.0), ("E5", "C3", 1.0), ("E5", "C3", 1.0),
            ("D5", "G3", 1.0), ("D5", "G3", 1.0), ("C5", "C3", 2.0),
            ("G5", "C3", 1.0), ("G5", "C3", 1.0), ("F5", "F3", 1.0), ("F5", "F3", 1.0),
            ("E5", "C3", 1.0), ("E5", "C3", 1.0), ("D5", "G3", 2.0),
            ("G5", "C3", 1.0), ("G5", "C3", 1.0), ("F5", "F3", 1.0), ("F5", "F3", 1.0),
            ("E5", "C3", 1.0), ("E5", "C3", 1.0), ("D5", "G3", 2.0),
            ("C5", "C3", 1.0), ("C5", "C3", 1.0), ("G5", "G3", 1.0), ("G5", "G3", 1.0),
            ("A5", "F3", 1.0), ("A5", "F3", 1.0), ("G5", "C3", 2.0),
            ("F5", "F3", 1.0), ("F5", "F3", 1.0), ("E5", "C3", 1.0), ("E5", "C3", 1.0),
            ("D5", "G3", 1.0), ("D5", "G3", 1.0), ("C5", "C3", 3.0),
        ],
    ),
    (
        "05_梦中的婚礼_轻音乐.wav",
        "梦中的婚礼 (浪漫钢琴)",
        106,
        [
            ("D5", "G3", 0.5), ("G5", "G3", 0.5), ("A5", "G3", 0.5), ("B5", "G3", 0.5), ("A5", "G3", 1.0), ("G5", "G3", 1.0),
            ("E5", "C3", 1.0), ("G5", "C3", 1.0), ("F#5", "D3", 2.0),
            ("D5", "G3", 0.5), ("G5", "G3", 0.5), ("A5", "G3", 0.5), ("B5", "G3", 0.5), ("C6", "C3", 1.0), ("B5", "G3", 1.0),
            ("A5", "D3", 3.0), ("R", "D3", 1.0),
            ("B5", "E3", 1.0), ("A5", "E3", 0.5), ("G5", "E3", 0.5), ("F#5", "D3", 1.0), ("E5", "C3", 1.0),
            ("D5", "G3", 1.0), ("E5", "C3", 1.0), ("G5", "G3", 2.0),
            ("A5", "D3", 1.0), ("G5", "G3", 0.5), ("F#5", "D3", 0.5), ("E5", "C3", 1.0), ("F#5", "D3", 1.0),
            ("G5", "G3", 3.5),
        ],
    ),
]


def _render_music_box_wav(out_path, bpm, notes, sr=16000):
    beat_sec = 60.0 / float(bpm)
    samples = []
    for mel, bass, beats in notes:
        dur = beats * beat_sec
        n = int(dur * sr)
        f1 = NOTE_FREQ.get(mel, 0.0)
        f2 = NOTE_FREQ.get(bass, 0.0)
        for i in range(n):
            t = i / float(sr)
            # Smooth bell / piano ADSR decay
            atk = min(1.0, t / 0.012)
            rel = min(1.0, max(0.0, (dur - t) / 0.035))
            env1 = atk * math.exp(-t * 2.6) * rel
            env2 = atk * math.exp(-t * 1.8) * rel
            v = 0.0
            if f1 > 0:
                v += env1 * (0.58 * math.sin(2 * math.pi * f1 * t)
                             + 0.22 * math.sin(2 * math.pi * 2 * f1 * t) * math.exp(-t * 4.5)
                             + 0.08 * math.sin(2 * math.pi * 3 * f1 * t) * math.exp(-t * 7.0))
            if f2 > 0:
                v += env2 * (0.30 * math.sin(2 * math.pi * f2 * t)
                             + 0.10 * math.sin(2 * math.pi * 2 * f2 * t))
            s = max(-32000, min(32000, int(v * 23000)))
            samples.append(s)

    # Gentle 90ms echo tail for warm room acoustics
    delay = int(0.09 * sr)
    for i in range(delay, len(samples)):
        mixed = int(samples[i] + 0.22 * samples[i - delay])
        samples[i] = max(-32700, min(32700, mixed))

    raw = struct.pack(f"<{len(samples)}h", *samples)
    with wave.open(out_path, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(raw)


def ensure_builtin_music():
    for fname, _title, bpm, notes in BUILTIN_TRACKS:
        p = os.path.join(MUSIC_DIR, fname)
        if not os.path.exists(p):
            try:
                _render_music_box_wav(p, bpm, notes)
            except Exception as e:
                print(f"[MUSIC] Failed to synth {fname}: {e}")


class MusicEngine:
    """Thread-safe Windows MCI local music player + online search helper."""

    def __init__(self):
        ensure_builtin_music()
        self._lock = threading.Lock()
        self._cmd_q = queue.Queue()
        self._tracks = []
        self._cur_idx = 0
        self._playing = False
        self._paused = False
        self._now_title = ""
        self._now_source = ""
        self._volume = 80
        self._alias = "p4jarvis_bgm"
        self.scan_tracks()
        self._thread = threading.Thread(target=self._mci_loop, daemon=True)
        self._thread.start()

    def scan_tracks(self):
        found = []
        title_map = {fn: title for fn, title, _, _ in BUILTIN_TRACKS}
        exts = ("*.wav", "*.mp3", "*.m4a")
        search_dirs = [MUSIC_DIR, os.path.expanduser(r"~\Music")]
        seen = set()
        for d in search_dirs:
            if not os.path.isdir(d):
                continue
            for ext in exts:
                for p in sorted(glob.glob(os.path.join(d, ext))):
                    ap = os.path.abspath(p)
                    if ap in seen:
                        continue
                    seen.add(ap)
                    bn = os.path.basename(ap)
                    title = title_map.get(bn, os.path.splitext(bn)[0])
                    found.append({"id": len(found), "title": title, "path": ap, "builtin": bn in title_map})
        with self._lock:
            self._tracks = found
            if self._cur_idx >= len(found):
                self._cur_idx = 0

    def _mci(self, cmd):
        buf = ctypes.create_unicode_buffer(256)
        err = ctypes.windll.winmm.mciSendStringW(cmd, buf, 255, 0)
        return err, buf.value

    def _mci_loop(self):
        while True:
            try:
                op, arg, ev, res_box = self._cmd_q.get(timeout=0.5)
            except queue.Empty:
                # Check if current track finished playing
                with self._lock:
                    was_playing = self._playing and not self._paused
                if was_playing:
                    err, mode = self._mci(f"status {self._alias} mode")
                    if err == 0 and mode.lower() == "stopped":
                        # Auto-advance to next track!
                        self._play_index_on_mci((self._cur_idx + 1) % max(1, len(self._tracks)))
                continue

            try:
                if op == "play_idx":
                    res_box["msg"] = self._play_index_on_mci(arg)
                elif op == "pause":
                    self._mci(f"pause {self._alias}")
                    with self._lock:
                        self._paused = True
                    res_box["msg"] = "音乐已暂停"
                elif op == "resume":
                    self._mci(f"resume {self._alias}")
                    with self._lock:
                        self._paused = False
                        self._playing = True
                    res_box["msg"] = "已恢复播放"
                elif op == "stop":
                    self._mci(f"stop {self._alias}")
                    self._mci(f"close {self._alias}")
                    with self._lock:
                        self._playing = False
                        self._paused = False
                    res_box["msg"] = "音乐已停止"
                elif op == "volume":
                    v = max(0, min(100, int(arg)))
                    self._mci(f"setaudio {self._alias} volume to {v * 10}")
                    with self._lock:
                        self._volume = v
                    res_box["msg"] = f"音乐音量已调至 {v}%"
            except Exception as e:
                res_box["msg"] = f"播放异常: {e}"
            finally:
                if ev:
                    ev.set()

    def _play_index_on_mci(self, idx):
        with self._lock:
            if not self._tracks:
                return "曲库为空"
            idx = idx % len(self._tracks)
            tr = self._tracks[idx]
            vol = self._volume

        self._mci(f"stop {self._alias}")
        self._mci(f"close {self._alias}")
        err, _ = self._mci(f'open "{tr["path"]}" alias {self._alias}')
        if err != 0:
            return f"无法打开音频文件: {tr['title']}"
        self._mci(f"setaudio {self._alias} volume to {vol * 10}")
        err2, _ = self._mci(f"play {self._alias}")
        if err2 != 0:
            return f"播放失败: {tr['title']}"

        with self._lock:
            self._cur_idx = idx
            self._playing = True
            self._paused = False
            self._now_title = tr["title"]
            self._now_source = "电脑音响"
        print(f"[MUSIC] Playing on PC: {tr['title']}")
        return f"正在为你播放《{tr['title']}》"

    def _run_mci_sync(self, op, arg=None):
        ev = threading.Event()
        box = {}
        self._cmd_q.put((op, arg, ev, box))
        ev.wait(timeout=4.0)
        return box.get("msg", "已执行")

    def get_state(self):
        with self._lock:
            return {
                "playing": self._playing,
                "paused": self._paused,
                "current_idx": self._cur_idx,
                "now_title": self._now_title,
                "now_source": self._now_source,
                "volume": self._volume,
                "tracks": [{"id": t["id"], "title": t["title"], "builtin": t["builtin"]} for t in self._tracks],
            }

    def match_local_track(self, query):
        q = (query or "").strip().lower()
        if not q or any(k in q for k in ("随便", "随机", "听歌", "放歌", "音乐", "轻音乐", "钢琴", "助眠", "纯音乐")):
            with self._lock:
                if not self._tracks:
                    return None
                if "钢琴" in q or "卡农" in q:
                    for i, t in enumerate(self._tracks):
                        if "卡农" in t["title"] or "钢琴" in t["title"]:
                            return i
                if "助眠" in q or "星星" in q:
                    for i, t in enumerate(self._tracks):
                        if "星星" in t["title"]:
                            return i
                if "八音盒" in q or "天空" in q:
                    for i, t in enumerate(self._tracks):
                        if "天空" in t["title"]:
                            return i
                return (self._cur_idx + (1 if self._playing else 0)) % len(self._tracks)

        with self._lock:
            for i, t in enumerate(self._tracks):
                if q in t["title"].lower() or any(part in t["title"].lower() for part in q.split() if len(part) >= 2):
                    return i
        return None

    def track_path(self, idx):
        with self._lock:
            return self._tracks[idx]["path"] if 0 <= idx < len(self._tracks) else None

    def play(self, query="", target="pc", idx=None, board_push_fn=None):
        self.scan_tracks()
        if idx is not None:
            match_idx = int(idx)
        else:
            match_idx = self.match_local_track(query)

        if match_idx is not None:
            with self._lock:
                tr = self._tracks[match_idx % len(self._tracks)]
            if target == "board" and board_push_fn is not None and tr["path"].lower().endswith(".wav"):
                try:
                    with open(tr["path"], "rb") as f:
                        wav_data = f.read()
                    ok, info = board_push_fn(wav_data)
                    if ok:
                        with self._lock:
                            self._cur_idx = match_idx % len(self._tracks)
                            self._now_title = tr["title"]
                            self._now_source = "开发板 8Ω 喇叭"
                        return f"已推送《{tr['title']}》到 ESP32-P4 开发板 8Ω 喇叭播放"
                    return f"推送开发板失败({info})，已改用电脑音响：" + self._run_mci_sync("play_idx", match_idx)
                except Exception as e:
                    return f"推送开发板异常({e})，已改用电脑音响：" + self._run_mci_sync("play_idx", match_idx)
            return self._run_mci_sync("play_idx", match_idx)

        # Online pop song/artist search on NetEase Cloud Music + Bilibili
        q_clean = (query or "").strip()
        enc = urllib.parse.quote(q_clean)
        url = f"https://music.163.com/#/search/m/?s={enc}"
        try:
            webbrowser.open(url)
            with self._lock:
                self._now_title = f"在线搜索: {q_clean}"
                self._now_source = "网易云音乐网页"
            print(f"[MUSIC] Opened online music search: {q_clean}")
            return f"已在电脑浏览器打开网易云音乐搜索《{q_clean}》，点击即可收听全曲！"
        except Exception as e:
            return f"打开在线音乐失败: {e}"

    def control(self, action, value=None):
        act = (action or "").lower()
        if act == "pause":
            return self._run_mci_sync("pause")
        if act == "resume":
            return self._run_mci_sync("resume")
        if act == "stop":
            return self._run_mci_sync("stop")
        if act == "next":
            with self._lock:
                nxt = (self._cur_idx + 1) % max(1, len(self._tracks))
            return self._run_mci_sync("play_idx", nxt)
        if act == "prev":
            with self._lock:
                prv = (self._cur_idx - 1) % max(1, len(self._tracks))
            return self._run_mci_sync("play_idx", prv)
        if act == "volume" and value is not None:
            return self._run_mci_sync("volume", value)
        return "不支持的音乐控制动作"


_MUSIC = None
_MUSIC_LOCK = threading.Lock()


def get_music_engine():
    global _MUSIC
    with _MUSIC_LOCK:
        if _MUSIC is None:
            _MUSIC = MusicEngine()
        return _MUSIC
