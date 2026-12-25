#!/usr/bin/env python3
"""
Persistent Warm Windows Speech Worker:
  1. Warm TTS (System.Speech.Synthesis): ~15-50ms per reply (vs 1900ms cold PowerShell!)
  2. Instant pre-cached Wakeup Greeting WAV (0ms!)
  3. Local Offline zh-CN Wake-Word Recognizer (MS-2052-80-DESK): ~80-150ms offline wakeup detection!
"""

import json
import os
import subprocess
import tempfile
import threading
import time

PS_WORKER_SCRIPT = r"""
[Console]::InputEncoding  = [System.Text.Encoding]::UTF8
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
Add-Type -AssemblyName System.Speech

$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(
    16000,
    [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,
    [System.Speech.AudioFormat.AudioChannel]::Mono
)

$synth = New-Object System.Speech.Synthesis.SpeechSynthesizer
foreach ($v in $synth.GetInstalledVoices()) {
    if ($v.VoiceInfo.Culture.Name -like 'zh*') {
        $synth.SelectVoice($v.VoiceInfo.Name)
        break
    }
}
$synth.Volume = 100
$synth.Rate = 1

$sr = $null
try {
    $sr = New-Object System.Speech.Recognition.SpeechRecognitionEngine([System.Globalization.CultureInfo]::GetCultureInfo("zh-CN"))
    $choices = New-Object System.Speech.Recognition.Choices
    $phrases = @(
        "你好小P", "你好小皮", "你好小批", "你好小痞", "你好小屁", "你好小佩", "你好小平",
        "小P", "小皮", "小批", "小痞", "小P你好", "小皮你好", "小P在吗", "小皮在吗",
        "小P同学", "小皮同学", "嗨小P", "嘿小P", "你好贾维斯", "贾维斯", "在吗小P"
    )
    $choices.Add($phrases)
    $gb = New-Object System.Speech.Recognition.GrammarBuilder
    $gb.Culture = [System.Globalization.CultureInfo]::GetCultureInfo("zh-CN")
    $gb.Append($choices)
    $wakeGrammar = New-Object System.Speech.Recognition.Grammar($gb)
    $wakeGrammar.Name = "wake"
    $sr.LoadGrammar($wakeGrammar)
} catch {
    $sr = $null
}

[Console]::WriteLine('{"ready":true,"has_sr":' + $(if ($sr) { 'true' } else { 'false' }) + '}')
[Console]::Out.Flush()

while ($true) {
    $line = [Console]::ReadLine()
    if ($null -eq $line) { break }
    $line = $line.Trim()
    if ($line.Length -eq 0) { continue }
    try {
        $req = $line | ConvertFrom-Json
        if ($req.op -eq "tts") {
            $r = [int]$req.rate
            if ($r -lt -4) { $r = -4 }
            if ($r -gt 5) { $r = 5 }
            $synth.Rate = $r
            $synth.SetOutputToWaveFile($req.out, $fmt)
            $synth.Speak([string]$req.text)
            $synth.SetOutputToNull()
            [Console]::WriteLine('{"ok":true}')
        } elseif ($req.op -eq "wake_stt") {
            if ($null -eq $sr) {
                [Console]::WriteLine('{"ok":false,"err":"no_sr"}')
            } else {
                $sr.SetInputToWaveFile($req.wav)
                $res = $sr.Recognize()
                $sr.SetInputToNull()
                if ($null -ne $res) {
                    $obj = @{ ok = $true; text = $res.Text; conf = [math]::Round($res.Confidence, 3) }
                    [Console]::WriteLine(($obj | ConvertTo-Json -Compress))
                } else {
                    [Console]::WriteLine('{"ok":true,"text":"","conf":0}')
                }
            }
        } else {
            [Console]::WriteLine('{"ok":false,"err":"unknown_op"}')
        }
    } catch {
        $em = ($_.Exception.Message -replace '"', "'")
        [Console]::WriteLine('{"ok":false,"err":"' + $em + '"}')
    }
    [Console]::Out.Flush()
}
"""


class WarmSpeechWorker:
    def __init__(self):
        self._lock = threading.Lock()
        self._proc = None
        self._script_path = os.path.join(tempfile.gettempdir(), "p4jarvis_speech_worker.ps1")
        self._has_sr = False
        self._wake_cache = {}  # phrase -> wav_bytes
        self._start_locked()
        self._warm_cache()

    def _start_locked(self):
        self._stop_locked()
        try:
            with open(self._script_path, "w", encoding="utf-8-sig") as f:
                f.write(PS_WORKER_SCRIPT)
            self._proc = subprocess.Popen(
                ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", self._script_path],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                text=True,
                encoding="utf-8",
                errors="replace",
                bufsize=1,
            )
            ready_line = self._proc.stdout.readline()
            if ready_line:
                info = json.loads(ready_line.strip())
                self._has_sr = bool(info.get("has_sr", False))
                print(f"[SPEECH] Warm worker online (15ms TTS + local zh-CN wake SR={self._has_sr})")
        except Exception as e:
            print(f"[SPEECH] Failed to start warm worker: {e}")
            self._proc = None

    def _stop_locked(self):
        if self._proc is not None:
            try:
                self._proc.terminate()
            except Exception:
                pass
            self._proc = None

    def _call_locked(self, payload):
        for attempt in range(2):
            if self._proc is None or self._proc.poll() is not None:
                self._start_locked()
            if self._proc is None:
                return {"ok": False, "err": "worker_down"}
            try:
                self._proc.stdin.write(json.dumps(payload, ensure_ascii=False) + "\n")
                self._proc.stdin.flush()
                line = self._proc.stdout.readline()
                if not line:
                    self._stop_locked()
                    continue
                return json.loads(line.strip())
            except Exception as e:
                self._stop_locked()
                if attempt == 1:
                    return {"ok": False, "err": str(e)}
        return {"ok": False, "err": "retry_failed"}

    def _warm_cache(self):
        # Pre-cache instant wakeup greeting so "你好，小P" speaks with 0ms TTS delay!
        for phrase in ("我在呢，请说！", "我在呢！有什么可以帮你的？", "小P在，请说！"):
            wav = self.tts_wav(phrase, rate=2)
            if wav:
                self._wake_cache[phrase] = wav

    def tts_wav(self, text, rate=1):
        clean = (text or "").replace("\r", " ").replace("\n", " ").strip()
        if not clean:
            return b""
        if clean in self._wake_cache:
            return self._wake_cache[clean]
        if len(clean) > 220:
            clean = clean[:220]

        t0 = time.time()
        fd, wav_path = tempfile.mkstemp(suffix=".wav", prefix="p4tts_")
        os.close(fd)
        try:
            with self._lock:
                res = self._call_locked({"op": "tts", "text": clean, "rate": int(rate), "out": wav_path})
            if res.get("ok") and os.path.exists(wav_path):
                with open(wav_path, "rb") as f:
                    data = f.read()
                ms = int((time.time() - t0) * 1000)
                print(f"[TTS] Warm {len(clean)} chars -> {len(data)/1024:.1f}KB 16kHz WAV in {ms}ms")
                return data
            print(f"[TTS] Worker err: {res}")
        finally:
            try:
                os.remove(wav_path)
            except OSError:
                pass
        return b""

    def check_local_wake_wav(self, wav_bytes):
        """
        Ultra-fast (~80-150ms) offline zh-CN check for short wakeup greetings ("你好小P" / "小P").
        Returns (matched: bool, text: str, conf: float).
        Only intended for short clips (< 2.1s) so longer commands ("你好小P，放首歌") go to full STT.
        """
        if not self._has_sr or not wav_bytes or len(wav_bytes) < 4000:
            return False, "", 0.0
        t0 = time.time()
        fd, wav_path = tempfile.mkstemp(suffix=".wav", prefix="p4wake_")
        os.close(fd)
        try:
            with open(wav_path, "wb") as f:
                f.write(wav_bytes)
            with self._lock:
                res = self._call_locked({"op": "wake_stt", "wav": wav_path})
            ms = int((time.time() - t0) * 1000)
            txt = (res.get("text") or "").strip()
            conf = float(res.get("conf") or 0.0)
            if res.get("ok") and txt and conf >= 0.42:
                print(f"[WAKE-LOCAL] {ms}ms MATCH '{txt}' (conf={conf:.2f}) -> INSTANT GREET!")
                return True, txt, conf
            return False, txt, conf
        finally:
            try:
                os.remove(wav_path)
            except OSError:
                pass


_WORKER = None
_WORKER_INIT_LOCK = threading.Lock()


def get_speech_worker():
    global _WORKER
    with _WORKER_INIT_LOCK:
        if _WORKER is None:
            _WORKER = WarmSpeechWorker()
        return _WORKER
