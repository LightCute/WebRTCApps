#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""关键词唤醒（sherpa-onnx KWS，中文 zipformer 3.3M）。

用法：
  离线：python3 wake_word.py --wav a.wav
  实时：python3 wake_word.py --source alsa_input.platform-nau8822-sound.stereo-fallback
        （需要 PulseAudio，内部用 parec 读 16k mono s16le）

检测到关键词时向 stdout 打印：
  WAKE <keyword> t=<秒>
返回码：--wav 模式下检测到返回 0，否则 1；实时模式按键/信号结束。
"""

import argparse
import json
import os
import subprocess
import sys
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)  # voice_assistant/
DEFAULT_MODEL = "/home/elf/ai_demo/kws_zh"
DEFAULT_KEYWORDS = os.path.join(ROOT, "keywords_zh.txt")
SAMPLE_RATE = 16000


class WakeWordDetector:
    """可复用的流式检测器：feed(int16 samples) -> 命中的关键词或 None。"""

    def __init__(self, model_dir=None, keywords_file=None,
                 num_threads=2, score=2.0, threshold=0.25):
        import sherpa_onnx

        model_dir = model_dir or DEFAULT_MODEL
        keywords_file = keywords_file or DEFAULT_KEYWORDS

        def pick(stem):
            fp32 = os.path.join(model_dir, stem + ".onnx")
            if os.path.exists(fp32):
                return fp32
            return os.path.join(model_dir, stem + ".int8.onnx")

        core = {
            "tokens": os.path.join(model_dir, "tokens.txt"),
            # fp32 效果明显好于 int8（int8 合成音几乎不触发）。
            "encoder": pick("encoder-epoch-12-avg-2-chunk-16-left-64"),
            "decoder": pick("decoder-epoch-12-avg-2-chunk-16-left-64"),
            "joiner": pick("joiner-epoch-12-avg-2-chunk-16-left-64"),
            "keywords_file": keywords_file,
        }
        for path in core.values():
            if not os.path.exists(path):
                raise FileNotFoundError(path)
        self.kws = sherpa_onnx.KeywordSpotter(
            num_threads=int(num_threads),
            keywords_score=float(score),
            keywords_threshold=float(threshold),
            max_active_paths=4,
            num_trailing_blanks=1,
            provider="cpu",
            **core)
        self.stream = self.kws.create_stream()
        self.sample_rate = SAMPLE_RATE

    def feed(self, samples_int16):
        x = np.asarray(samples_int16, dtype=np.float32) / 32768.0
        self.stream.accept_waveform(self.sample_rate, x)
        keyword = None
        while self.kws.is_ready(self.stream):
            self.kws.decode_stream(self.stream)
            r = self.kws.get_result(self.stream)
            if r:
                keyword = r
                self.kws.reset_stream(self.stream)
        return keyword


def read_wav(path):
    import soundfile as sf

    audio, rate = sf.read(path, dtype="float32", always_2d=False)
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    if rate != SAMPLE_RATE:
        duration = len(audio) / float(rate)
        n = int(round(duration * SAMPLE_RATE))
        src_t = np.linspace(0.0, duration, len(audio), endpoint=False)
        dst_t = np.linspace(0.0, duration, n, endpoint=False)
        audio = np.interp(dst_t, src_t, audio).astype(np.float32)
    return np.clip(audio * 32768.0, -32768, 32767).astype(np.int16)


def run_wav(det, path):
    samples = read_wav(path)
    frame = 1600  # 100ms
    hit = []
    for i in range(0, len(samples), frame):
        kw = det.feed(samples[i:i + frame])
        if kw:
            t = i / SAMPLE_RATE
            hit.append((kw, t))
            print("WAKE %s t=%.2f" % (kw, t), flush=True)
    return hit


def run_live(det, source, once):
    env = os.environ.copy()
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")
    cmd = ["parec", "--device=" + source, "--rate=16000", "--channels=1",
           "--format=s16le", "--no-remap"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, env=env)
    print("listening source=%s" % source, flush=True)
    try:
        while True:
            data = proc.stdout.read(3200 * 2)  # 200ms
            if not data:
                break
            samples = np.frombuffer(data, dtype=np.int16)
            kw = det.feed(samples)
            if kw:
                print("WAKE %s t=%.2f" % (kw, time.time()), flush=True)
                if once:
                    break
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=2)
        except Exception:  # noqa: BLE001
            proc.kill()
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--model-dir", default=DEFAULT_MODEL)
    ap.add_argument("--keywords", default=DEFAULT_KEYWORDS)
    ap.add_argument("--wav", default="")
    ap.add_argument("--source",
                    default="alsa_input.platform-nau8822-sound.stereo-fallback")
    ap.add_argument("--threads", type=int, default=2)
    ap.add_argument("--score", type=float, default=2.0)
    ap.add_argument("--threshold", type=float, default=0.25)
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    det = WakeWordDetector(args.model_dir, args.keywords, args.threads,
                           args.score, args.threshold)
    if args.wav:
        hits = run_wav(det, args.wav)
        if args.json:
            print(json.dumps([{"keyword": k, "t": t} for k, t in hits],
                             ensure_ascii=False))
        return 0 if hits else 1
    return run_live(det, args.source, args.once)


if __name__ == "__main__":
    sys.exit(main())
