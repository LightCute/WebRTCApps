#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""本地 USB 麦克风录音，为板卡 Whisper RKNN ASR 准备已知文本测试集。

只用标准库（wave/array/subprocess），不依赖 numpy/soundfile。

用法：
  python3 record_local.py --list
  python3 record_local.py --out-dir /home/light/voice_test_2026-12-01
  python3 record_local.py --only zh03 --out-dir ...
  python3 record_local.py --source <pulse-source> --out-dir ...

每段按 Enter 开始、再按 Enter 停止；录完自动生成 manifest.json，
可直接用板卡的 test_asr_wav.py --manifest ... --data-dir ... 复测。
"""

import argparse
import array
import json
import math
import os
import shutil
import subprocess
import sys
import threading
import time
import wave
from datetime import date

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_SENTENCES = os.path.join(HERE, "sentences_zh.txt")
SAMPLE_RATE = 16000

# kind -> test_asr_wav.py 的判定参数
KINDS = {
    "short": {"mode": "cer", "max_cer": 0.25, "required": True},
    "long": {"mode": "prefix", "required": False},
    "number": {"mode": "any", "required": False},
}


class Sentence:
    def __init__(self, sid, text, kind):
        self.id = sid
        self.text = text
        self.kind = kind


def load_sentences(path):
    sentences = []
    with open(path, "r", encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) < 3:
                raise ValueError("%s:%d 需要 id|文本|类型" % (path, lineno))
            sid, text, kind = parts[0], parts[1], parts[2]
            if kind not in KINDS:
                raise ValueError("%s:%d 未知类型 %r" % (path, lineno, kind))
            sentences.append(Sentence(sid, text, kind))
    return sentences


def _pactl_env():
    env = os.environ.copy()
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/%d" % os.getuid())
    return env


def list_sources():
    try:
        out = subprocess.check_output(
            ["pactl", "list", "short", "sources"],
            text=True, env=_pactl_env())
    except Exception:
        return []
    sources = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2:
            sources.append(parts[1])
    return sources


def default_source():
    """返回 (source, note)。默认是 monitor 时自动换成真实输入。"""
    try:
        default = subprocess.check_output(
            ["pactl", "get-default-source"],
            text=True, env=_pactl_env()).strip()
    except Exception:
        default = ""
    if default and not default.endswith(".monitor"):
        return default, ""
    candidates = [s for s in list_sources() if not s.endswith(".monitor")]
    if candidates:
        return candidates[0], (
            "默认 source 是 %s，已改用真实输入 %s" % (
                default or "(空)", candidates[0]))
    return default, ""


class Recorder:
    """parec -> 16k mono s16le。"""

    def __init__(self, source, rate=SAMPLE_RATE, max_seconds=30.0):
        self.source = source
        self.rate = rate
        self.max_seconds = float(max_seconds)
        self.buf = bytearray()
        self.lock = threading.Lock()
        self._stop = False
        self.truncated = False
        self.proc = None
        self.thread = None

    def start(self):
        env = os.environ.copy()
        env.setdefault("XDG_RUNTIME_DIR", "/run/user/%d" % os.getuid())
        cmd = [
            "parec", "--device=" + self.source,
            "--rate=" + str(self.rate), "--channels=1",
            "--format=s16le", "--raw", "--latency-msec=100",
        ]
        self.proc = subprocess.Popen(
            cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        max_bytes = int(self.max_seconds * self.rate * 2)
        while not self._stop:
            data = self.proc.stdout.read1(4096)
            if not data:
                break
            with self.lock:
                room = max_bytes - len(self.buf)
                if room > 0:
                    self.buf.extend(data[:room])
                if len(self.buf) >= max_bytes:
                    self.truncated = True

    def stop_and_get(self):
        self._stop = True
        try:
            self.proc.terminate()
        except Exception:
            pass
        if self.thread is not None:
            self.thread.join(2.0)
        err = ""
        try:
            err = self.proc.stderr.read().decode("utf-8", "replace").strip()
        except Exception:
            pass
        with self.lock:
            return bytes(self.buf), err


def pcm_metrics(pcm):
    samples = array.array("h")
    samples.frombytes(pcm[:len(pcm) // 2 * 2])
    if sys.byteorder != "little":
        samples.byteswap()
    n = len(samples)
    if n == 0:
        return 0.0, 0.0, 0.0
    peak = max(abs(x) for x in samples) / 32768.0
    sumsq = sum(int(x) * int(x) for x in samples)
    rms = math.sqrt(sumsq / float(n)) / 32768.0
    return n / float(SAMPLE_RATE), rms, peak


def save_wav(path, pcm):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(pcm)


def record_one(sent, source, out_dir):
    """录一段；返回 (result, quit_requested)。"""
    path = os.path.join(out_dir, sent.id + ".wav")
    while True:
        print("\n【%s】%s" % (sent.id, sent.text), flush=True)
        try:
            input("按 Enter 开始录音...")
        except EOFError:
            return None, True

        rec = Recorder(source)
        rec.start()
        print("录音中... 再按 Enter 停止", flush=True)
        try:
            input()
        except EOFError:
            pass
        pcm, err = rec.stop_and_get()

        if err:
            print("[parec] " + err[-500:], flush=True)
        duration, rms, peak = pcm_metrics(pcm)
        print("时长 %.2fs  RMS %.4f  Peak %.3f%s" % (
            duration, rms, peak, "  (已截断)" if rec.truncated else ""),
            flush=True)
        if duration < 0.3:
            print("录音太短/无音频，重录。", flush=True)
            continue
        if duration < 0.8:
            print("WARN: 时长偏短。", flush=True)
        if rms < 0.005:
            print("WARN: 音量太轻，检查麦克风。", flush=True)
        if peak >= 0.98:
            print("WARN: 削顶，建议降低麦克风增益或离远一点。", flush=True)

        save_wav(path, pcm)
        print("已保存: %s" % path, flush=True)
        try:
            answer = input(
                "[Enter] 下一段 / [r] 重录 / [q] 退出: ").strip().lower()
        except EOFError:
            answer = ""
        if answer == "r":
            continue
        if answer == "q":
            return {"id": sent.id, "file": sent.id + ".wav",
                    "duration": duration, "rms": rms, "peak": peak}, True
        return {"id": sent.id, "file": sent.id + ".wav",
                "duration": duration, "rms": rms, "peak": peak}, False


def write_manifest(out_dir, sentences):
    cases = []
    for sent in sentences:
        if not os.path.exists(os.path.join(out_dir, sent.id + ".wav")):
            continue
        case = {
            "id": sent.id,
            "file": sent.id + ".wav",
            "language": "zh",
            "expected": sent.text,
        }
        case.update(KINDS[sent.kind])
        cases.append(case)
    path = os.path.join(out_dir, "manifest.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(cases, f, ensure_ascii=False, indent=2)
    return path, cases


def main():
    today = date.today().isoformat()
    parser = argparse.ArgumentParser(description="本地 USB 麦克风录音（16k mono）")
    parser.add_argument("--out-dir",
                        default=os.path.expanduser("~/voice_test_" + today))
    parser.add_argument("--source", default=None,
                        help="Pulse source，默认 pactl get-default-source")
    parser.add_argument("--sentences", default=DEFAULT_SENTENCES)
    parser.add_argument("--only", default="", help="逗号分隔的 id，只录这些")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--max-seconds", type=float, default=30.0)
    args = parser.parse_args()

    sentences = load_sentences(args.sentences)
    if args.list:
        for sent in sentences:
            print("%-6s %-4s %s" % (sent.id, sent.kind, sent.text))
        return 0

    if shutil.which("parec") is None:
        print("找不到 parec，请先安装 pulseaudio-utils。", file=sys.stderr)
        return 1

    note = ""
    if args.source:
        source = args.source
    else:
        source, note = default_source()
        if note:
            print(note)
    if not source:
        print("没有可用的 Pulse source，请用 --source 指定。", file=sys.stderr)
        print("可用 source: pactl list short sources", file=sys.stderr)
        return 1
    if source.endswith(".monitor"):
        print("WARN: 当前 source 是 monitor（会录到扬声器回环），"
              "ASR 测试应使用真实输入。", file=sys.stderr)

    only = set(x.strip() for x in args.only.split(",") if x.strip())
    selected = [s for s in sentences if not only or s.id in only]
    unknown = only - set(s.id for s in sentences)
    if unknown:
        print("未知 id: %s" % ",".join(sorted(unknown)), file=sys.stderr)
        return 1
    if not selected:
        print("没有选中任何句子。", file=sys.stderr)
        return 1

    os.makedirs(args.out_dir, exist_ok=True)
    print("Pulse source: %s" % source)
    print("输出目录: %s" % args.out_dir)
    print("共 %d 段；每段按 Enter 开始，再按 Enter 停止。" % len(selected))

    report = []
    try:
        for index, sent in enumerate(selected, 1):
            print("\n[%d/%d]" % (index, len(selected)))
            result, quit_now = record_one(sent, source, args.out_dir)
            if result:
                report.append(result)
            if quit_now:
                break
    except KeyboardInterrupt:
        print("\n中断，已录内容保留。")

    manifest_path, cases = write_manifest(args.out_dir, sentences)
    report_path = os.path.join(args.out_dir, "recording_report.json")
    with open(report_path, "w", encoding="utf-8") as f:
        json.dump(report, f, ensure_ascii=False, indent=2)

    print("\n== 完成 ==")
    print("已录 %d 段，manifest: %s" % (len(cases), manifest_path))
    print("报告: %s" % report_path)
    for item in report:
        print("  %-6s %.2fs RMS %.4f Peak %.3f" % (
            item["id"], item["duration"], item["rms"], item["peak"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
