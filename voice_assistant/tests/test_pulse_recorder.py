#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""PulseRecorder 回归：max_seconds 为 float 时也必须正常录音。

终端脚本传入 float(max_seconds)，曾导致 _read() 里 data[:room] 的
room 是 float，线程抛 TypeError，缓冲区只有第一个 4096 chunk。
板卡上运行：
  /usr/bin/python3 tests/test_pulse_recorder.py
"""

import os
import sys
import time

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))

from mic_asr_terminal import PulseRecorder, load_config  # noqa: E402
from asr.audio_utils import SAMPLE_RATE  # noqa: E402


def main():
    cfg = load_config(os.path.join(ROOT, "config.json"))
    seconds = 1.2
    # 故意传 float，复现终端脚本的实际参数类型。
    rec = PulseRecorder(cfg["source"], SAMPLE_RATE, float(20))
    rec.start()
    time.sleep(seconds)
    pcm, err = rec.stop_and_get()
    expected = int(seconds * SAMPLE_RATE) * 2
    print("pcm_bytes=%d expected>=%d err=%r" % (len(pcm), expected, err))
    if err:
        print("parec stderr: %s" % err[-1000:])
    if len(pcm) < expected * 0.5:
        print("FAIL: recorder buffer too short (thread likely crashed)")
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
