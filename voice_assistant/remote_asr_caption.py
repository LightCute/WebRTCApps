#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""远端音频实时字幕：从引擎 tap 的 PCM socket 读 16k mono s16le，
能量 VAD 断句，SenseVoice RKNN 识别，结果通过 QLocalServer 送给板卡 UI。

用法（常驻）：
  python3 remote_asr_caption.py \
      --pcm-socket /tmp/wc_remote_audio.sock \
      --caption-socket /tmp/wc_subtitle.sock

离线自测：
  python3 remote_asr_caption.py --wav test.wav
"""

import argparse
import json
import os
import re
import socket
import sys
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, DIR)

from asr.asr_client import AsrClient, AsrError  # noqa: E402
from asr.audio_utils import EnergyVadSegmenter  # noqa: E402, F401


def make_asr(args):
    """共享 ASR 服务客户端（按需拉起 asr_server.py）。"""
    extra = ["--language", args.language] if args.language else []
    return AsrClient(
        socket_path=args.asr_socket,
        config=args.config,
        autostart=not args.no_asr_autostart,
        timeout=args.asr_timeout,
        extra_args=extra,
    )


def resample_linear(audio, src_rate, dst_rate=16000):
    if src_rate == dst_rate or len(audio) == 0:
        return np.asarray(audio, dtype=np.float32)
    duration = len(audio) / float(src_rate)
    n = int(round(duration * dst_rate))
    src_t = np.linspace(0.0, duration, len(audio), endpoint=False)
    dst_t = np.linspace(0.0, duration, n, endpoint=False)
    return np.interp(dst_t, src_t, audio).astype(np.float32)


class LineClient:
    """连本地 unix socket，按行发送 JSON；断线自动重连。"""

    def __init__(self, path):
        self.path = path
        self.sock = None

    def send(self, text):
        payload = (json.dumps({"text": text}, ensure_ascii=False) + "\n").encode()
        for _ in range(2):
            try:
                if self.sock is None:
                    self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    self.sock.settimeout(2.0)
                    self.sock.connect(self.path)
                self.sock.sendall(payload)
                return True
            except OSError as e:
                print("caption socket error:", e, file=sys.stderr, flush=True)
                try:
                    if self.sock:
                        self.sock.close()
                except OSError:
                    pass
                self.sock = None
                time.sleep(0.5)
        return False


def emit_segment(asr, client, seg, last_text):
    try:
        text = asr.infer(seg)
    except AsrError as e:
        print("asr error:", e, file=sys.stderr, flush=True)
        return last_text
    if not text:
        return last_text
    text = text.strip()
    # 纯标点/情绪符号（噪声误触发）不上屏、不回传。
    if not re.search(r"[\w一-鿿]", text):
        return last_text
    if text == last_text:
        return last_text
    print("ASR:", text, flush=True)
    if client is not None:
        client.send(text)
    return text


def run_socket(args, asr):
    seg = EnergyVadSegmenter(rms_threshold=args.rms)
    caption = LineClient(args.caption_socket) if args.caption_socket else None
    last_text = ""
    buf = np.zeros(0, dtype=np.int16)
    sock = None
    while True:
        if sock is None:
            try:
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.connect(args.pcm_socket)
                sock.settimeout(5.0)
                print("pcm connected:", args.pcm_socket, flush=True)
            except OSError as e:
                print("pcm connect retry:", e, file=sys.stderr, flush=True)
                time.sleep(1.0)
                continue
        try:
            data = sock.recv(320 * 2 * 8)  # 最多 160ms
        except socket.timeout:
            continue
        except OSError as e:
            print("pcm read error:", e, file=sys.stderr, flush=True)
            sock.close()
            sock = None
            continue
        if not data:
            sock.close()
            sock = None
            continue
        samples = np.frombuffer(data, dtype=np.int16)
        buf = np.concatenate([buf, samples])
        while len(buf) >= seg.frame:
            frame = buf[:seg.frame]
            buf = buf[seg.frame:]
            finished = seg.push(frame)
            if finished is not None:
                last_text = emit_segment(asr, caption, finished, last_text)


def run_wav(args, asr):
    import soundfile as sf

    audio, rate = sf.read(args.wav, dtype="float32", always_2d=False)
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    audio = resample_linear(audio.astype(np.float32), rate)
    samples = np.clip(audio * 32768.0, -32768, 32767).astype(np.int16)
    seg = EnergyVadSegmenter(rms_threshold=args.rms)
    last = ""
    print("wav:", args.wav, "seconds:", len(samples) / 16000.0)
    for i in range(0, len(samples) - seg.frame + 1, seg.frame):
        finished = seg.push(samples[i:i + seg.frame])
        if finished is not None:
            try:
                text = asr.infer(finished)
            except AsrError as e:
                print("asr error:", e, file=sys.stderr, flush=True)
                continue
            if text and text != last:
                last = text
                print("ASR:", text)
    tail = seg._finish() if seg.in_speech else None
    if tail is not None:
        try:
            text = asr.infer(tail)
        except AsrError as e:
            print("asr error:", e, file=sys.stderr, flush=True)
            text = ""
        if text:
            print("ASR:", text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=os.path.join(DIR, "config.json"))
    ap.add_argument("--pcm-socket", default="/tmp/wc_remote_audio.sock")
    ap.add_argument("--caption-socket", default="/tmp/wc_subtitle.sock")
    ap.add_argument("--wav", default="")
    ap.add_argument("--language", default="")
    ap.add_argument("--rms", type=float, default=0.012)
    ap.add_argument("--asr-socket", default="/tmp/asr_server.sock")
    ap.add_argument("--asr-timeout", type=float, default=60.0)
    ap.add_argument("--no-asr-autostart", action="store_true")
    args = ap.parse_args()

    asr = make_asr(args)
    print("caption asr ready", flush=True)
    if args.wav:
        run_wav(args, asr)
    else:
        run_socket(args, asr)


if __name__ == "__main__":
    main()
