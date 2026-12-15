#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""唤醒词测试：离线 wav + 虚拟声卡实时 + TTS 打断。

用法（板卡）：
  python3 tests/test_wake_word.py              # 全部（自动建/删虚拟声卡）
  python3 tests/test_wake_word.py --offline    # 仅离线
"""

import argparse
import json
import os
import subprocess
import sys
import threading
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
sys.path.insert(0, ROOT)

from wake.wake_word import WakeWordDetector, read_wav, SAMPLE_RATE  # noqa: E402

SINK = "wake_test"
SOURCE = "wake_test_mic"


def tts_wavs():
    """用现有 TTS 生成正/负样本 wav。"""
    from tts.tts_engine import create_tts
    from tts.tts_play import save_wav

    with open(os.path.join(ROOT, "config.json"), "r", encoding="utf-8") as f:
        cfg = json.load(f)
    tts = create_tts(cfg)
    cases = {
        "pos_hello": "你好小伴",
        "pos_xiaozhi": "小伴小伴",
        "neg": "今天天气不错，我们出去走走吧。",
    }
    paths = {}
    for name, text in cases.items():
        samples, sr = tts.synthesize(text, voice=0, speed=1.0)
        path = "/tmp/%s.wav" % name
        save_wav(path, samples, sr)
        paths[name] = path
    tts.close()
    return paths


def _detect_file(path, tail_silence_s=0.7):
    det = WakeWordDetector()
    samples = read_wav(path)
    # 补尾部静音，让 KWS 有机会在音频结束前输出结果。
    pad = np.zeros(int(SAMPLE_RATE * tail_silence_s), dtype=np.int16)
    samples = np.concatenate([samples, pad])
    hits = []
    for i in range(0, len(samples), 1600):
        kw = det.feed(samples[i:i + 1600])
        if kw:
            hits.append(kw)
    return hits


def offline(paths):
    ok = True
    for name in ("pos_hello", "pos_xiaozhi"):
        hits = _detect_file(paths[name])
        good = bool(hits)
        ok &= good
        print(("PASS " if good else "FAIL ") + "offline " + name + " " +
              str(hits), flush=True)
    hits = _detect_file(paths["neg"])
    good = not hits
    ok &= good
    print(("PASS " if good else "FAIL ") + "offline negative " + str(hits),
          flush=True)
    return ok


def pulse_setup():
    env = os.environ.copy()
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")
    subprocess.run(["pactl", "load-module", "module-null-sink",
                    "sink_name=" + SINK], check=False, env=env,
                   stdout=subprocess.DEVNULL)
    subprocess.run(["pactl", "load-module", "module-remap-source",
                    "master=%s.monitor" % SINK,
                    "source_name=" + SOURCE], check=False, env=env,
                   stdout=subprocess.DEVNULL)
    # 虚拟 sink 默认音量偏低，抬高保证 KWS 稳定触发。
    subprocess.run(["pactl", "set-sink-volume", SINK, "150%"],
                   check=False, env=env)
    return env


def pulse_cleanup(env):
    out = subprocess.run(["pactl", "list", "short", "modules"],
                         capture_output=True, text=True, env=env).stdout
    lines = out.splitlines()
    # 先卸 remap-source，再卸 null-sink（否则依赖已消失会报 No such entity）。
    for line in lines:
        if "remap-source" in line:
            subprocess.run(["pactl", "unload-module", line.split()[0]],
                           check=False, env=env)
    for line in lines:
        if "null-sink" in line:
            subprocess.run(["pactl", "unload-module", line.split()[0]],
                           check=False, env=env)


def live(det, paths, env):
    from collections import deque

    proc = subprocess.Popen(
        ["parec", "--device=" + SOURCE, "--rate=16000", "--channels=1",
         "--format=s16le", "--no-remap"],
        stdout=subprocess.PIPE, env=env)
    hits = deque()
    stop = threading.Event()

    def reader():
        while not stop.is_set():
            data = proc.stdout.read(6400)
            if not data:
                break
            kw = det.feed(np.frombuffer(data, dtype=np.int16))
            if kw:
                hits.append((kw, time.time()))

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    time.sleep(0.8)
    subprocess.run(["paplay", "--device=" + SINK, paths["pos_hello"]],
                   check=False, env=env)
    time.sleep(2.5)
    ok1 = len(hits) > 0
    print(("PASS " if ok1 else "FAIL ") + "live positive " + str(list(hits)),
          flush=True)
    before = len(hits)
    subprocess.run(["paplay", "--device=" + SINK, paths["neg"]],
                   check=False, env=env)
    time.sleep(2.5)
    ok2 = len(hits) == before
    print(("PASS " if ok2 else "FAIL ") + "live negative", flush=True)
    stop.set()
    proc.terminate()
    return ok1 and ok2


def interrupt(paths, env):
    """播放长 TTS 时注入唤醒词，确认 TTS 被立即打断。"""
    from tts.tts_engine import create_tts
    from tts.tts_play import speak_stream

    with open(os.path.join(ROOT, "config.json"), "r", encoding="utf-8") as f:
        cfg = json.load(f)
    tts = create_tts(cfg)
    stop_event = threading.Event()
    result = {}

    def speak():
        t0 = time.time()
        speak_stream(
            tts,
            "你好，我是陪护机器人。接下来我为你讲一个比较长的故事。"
            "从前有一片森林，森林里住着许多小动物，它们每天一起玩耍。",
            stop_event=stop_event)
        result["wall"] = time.time() - t0

    det = WakeWordDetector()
    th_speak = threading.Thread(target=speak, daemon=True)
    th_speak.start()
    time.sleep(0.6)

    proc = subprocess.Popen(
        ["parec", "--device=" + SOURCE, "--rate=16000", "--channels=1",
         "--format=s16le", "--no-remap"],
        stdout=subprocess.PIPE, env=env)
    # 0.2s 后把唤醒词注入虚拟声卡；检测线程持续读取。
    def inject():
        r = subprocess.run(
            ["paplay", "--device=" + SINK, paths["pos_hello"]],
            check=False, env=env)
        print("inject paplay rc=%d" % r.returncode, flush=True)

    threading.Timer(0.2, inject).start()
    woke = []
    total_bytes = 0
    t0 = time.time()
    while time.time() - t0 < 4.5:
        data = proc.stdout.read(3200)
        if not data:
            break
        total_bytes += len(data)
        kw = det.feed(np.frombuffer(data, dtype=np.int16))
        if kw:
            woke.append(kw)
            stop_event.set()
            break
    print("interrupt bytes=%d" % total_bytes, flush=True)
    proc.terminate()
    th_speak.join(timeout=5)
    tts.close()
    ok = bool(woke) and result.get("wall", 99) < 3.0
    print(("PASS " if ok else "FAIL ") + "interrupt woke=%s wall=%.2fs" % (
        woke, result.get("wall", -1)), flush=True)
    return ok



def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--offline", action="store_true")
    ap.add_argument("--no-live", action="store_true")
    args = ap.parse_args()

    paths = tts_wavs()
    ok = offline(paths)
    if not (args.offline or args.no_live):
        env = pulse_setup()
        try:
            ok &= live(WakeWordDetector(), paths, env)
        finally:
            try:
                ok &= interrupt(paths, env)
            finally:
                pulse_cleanup(env)
    print("RESULT", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
