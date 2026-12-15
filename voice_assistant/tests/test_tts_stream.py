#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""TTS 流式播放自测：统计首音延迟/总合成时间/分块数。

用法：
  python3 tests/test_tts_stream.py --text "你好，我是陪护机器人。"
  python3 tests/test_tts_stream.py --threads 4 --voice 0
"""

import argparse
import os
import sys
import time

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
sys.path.insert(0, ROOT)

from tts.tts_engine import create_tts  # noqa: E402
from tts.tts_play import speak_stream  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=os.path.join(ROOT, "config.json"))
    ap.add_argument("--text", default="你好，我是陪护机器人，很高兴见到你。")
    ap.add_argument("--voice", type=int, default=0)
    ap.add_argument("--speed", type=float, default=1.0)
    ap.add_argument("--threads", type=int, default=4)
    ap.add_argument("--no-play", action="store_true")
    args = ap.parse_args()

    import json
    with open(args.config, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    cfg.setdefault("tts", {})["num_threads"] = args.threads
    tts = create_tts(cfg)
    if args.no_play:
        # 只测生成：用空 sink 会失败，这里直接走 generate。
        t0 = time.time()
        first = [None]

        def cb(samples, progress):
            if first[0] is None:
                first[0] = time.time() - t0
            return 1

        audio = tts.tts.generate(args.text, sid=args.voice, speed=args.speed,
                                 callback=cb)
        dur = len(audio.samples) / float(audio.sample_rate)
        print("synth=%.3fs first=%.3fs audio=%.2fs rtf=%.2f" % (
            time.time() - t0, first[0], dur, (time.time() - t0) / dur))
        return

    t0 = time.time()
    st = speak_stream(tts, args.text, voice=args.voice, speed=args.speed,
                      save_path="/tmp/tts_stream_last.wav")
    print("total_wall=%.3fs audio=%.2fs synth=%.3fs first_audio=%.3fs "
          "chunks=%d" % (time.time() - t0, st["audio_s"], st["synth_s"],
                         st["first_s"], st["chunks"]))
    if st["first_s"] < 0 or st["first_s"] > 1.5:
        print("WARN: first_audio 偏大", st["first_s"])
    tts.close()


if __name__ == "__main__":
    main()
