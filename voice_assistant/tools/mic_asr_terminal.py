#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""终端版语音转文字：板卡 nau8822 麦克风 → Pulse → SenseVoice RKNN。

用法：
  ./run_terminal.sh                    # Enter 开始 / 再 Enter 停止
  ./run_terminal.sh --wav a.wav        # 直接识别 wav
  ./run_terminal.sh --save-wav a.wav   # 每次录音保存 16k mono wav
  ./run_terminal.sh --language auto    # zh（默认）/auto/en/yue/ja/ko
  ./run_terminal.sh --vad energy       # fsmn（默认）/energy/none
"""

import argparse
import json
import os
import subprocess
import sys
import threading
import time

import numpy as np
import soundfile as sf

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from asr.asr_sensevoice import SenseVoiceAsr  # noqa: E402
from asr.audio_utils import SAMPLE_RATE, split_audio  # noqa: E402


def resample_linear(audio, src_rate, dst_rate):
    if src_rate == dst_rate:
        return audio
    duration = len(audio) / float(src_rate)
    n = int(round(duration * dst_rate))
    src_t = np.linspace(0.0, duration, len(audio), endpoint=False)
    dst_t = np.linspace(0.0, duration, n, endpoint=False)
    return np.interp(dst_t, src_t, audio).astype(np.float32)


class PulseRecorder:
    """用 parec 从 Pulse source 读 16k mono s16le。"""

    def __init__(self, source, rate, max_seconds):
        self.source = source
        self.rate = rate
        self.max_seconds = float(max_seconds)
        self.buf = bytearray()
        self.lock = threading.Lock()
        self.stop = False
        self.truncated = False
        self.proc = None
        self.thread = None

    def start(self):
        env = os.environ.copy()
        env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")
        # 默认 parec 缓冲约 2s，录音停止时最后一段会丢；压到 100ms。
        cmd = ["parec", "--device=" + self.source,
               "--rate=" + str(self.rate), "--channels=1",
               "--format=s16le", "--raw", "--latency-msec=100"]
        self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, env=env)
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        # max_seconds 可能是 float，max_bytes/room 必须是 int，
        # 否则 data[:room] 抛 TypeError。
        max_bytes = int(self.max_seconds * self.rate * 2)
        while not self.stop:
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
        self.stop = True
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


def load_config(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def print_debug_tokens(asr, enabled, chunk_index=None):
    if not enabled or not getattr(asr, "last_token_ids", None):
        return
    pairs = ["%d:%s" % (i, t) for i, t in zip(
        asr.last_token_ids, asr.last_token_texts)]
    prefix = "[tokens" + (":%d" % chunk_index if chunk_index is not None
                          else "") + "] "
    print(prefix + " ".join(pairs), flush=True)


def speak_text(tts, text, voice, speed, sink, out_wav="/tmp/tts_last.wav",
               stream=True, stop_event=None):
    if tts is None or not (text or "").strip():
        return
    if stream:
        from tts.tts_play import speak_stream
        st = speak_stream(tts, text, voice=voice, speed=speed, sink=sink,
                          stop_event=stop_event, save_path=out_wav)
        print("[TTS] 音频 %.2fs / 合成 %.2fs / 首音 %.2fs / %d块 / %dHz" % (
            st["audio_s"], st["synth_s"], st["first_s"], st["chunks"],
            st["sample_rate"]), flush=True)
        return
    from tts.tts_play import speak
    duration, synth, _, sr = speak(
        tts, text, voice=voice, speed=speed, sink=sink, out_path=out_wav)
    print("[TTS] 音频 %.2fs / 合成 %.2fs / %dHz" % (
        duration, synth, sr), flush=True)


def infer_audio(asr, audio, cfg, language, debug_tokens=False):
    """VAD 分段 + 逐段识别，返回 (text, chunks, elapsed)。"""
    vad = cfg.get("vad", "fsmn")
    model_dir = cfg.get("vad_model_dir")
    max_segment = float(cfg.get("max_segment_seconds", 9.5))
    t0 = time.time()
    chunks = split_audio(audio, vad=vad, model_dir=model_dir,
                         max_seconds=max_segment)
    if not chunks:
        return "", [], time.time() - t0
    texts = []
    for idx, chunk in enumerate(chunks):
        text = asr.infer(chunk, language=language)
        texts.append(text)
        print_debug_tokens(asr, debug_tokens, idx)
    sep = " " if language in ("en", "auto") else ""
    return sep.join(t for t in texts if t), chunks, time.time() - t0


def make_asr(cfg, language):
    print("--> 加载 SenseVoice RKNN 模型（语言 %s）..." % language, flush=True)
    t0 = time.time()
    asr = SenseVoiceAsr(
        cfg["encoder"], cfg["embedding"], cfg["bpe"], cfg["cmvn"],
        language=language,
        use_itn=cfg.get("use_itn", True),
        trim=False,  # VAD/分段前已经处理静音
    )
    print("--> 模型加载 %.2fs" % (time.time() - t0), flush=True)
    return asr


def main():
    parser = argparse.ArgumentParser(description="板卡终端 SenseVoice ASR")
    parser.add_argument("--config", default=os.path.join(ROOT, "config.json"))
    parser.add_argument("--source", help="Pulse source 名，默认取 config")
    parser.add_argument("--wav", help="直接识别 wav（不用麦克风）")
    parser.add_argument("--save-wav", help="每次录音保存到该 wav 路径")
    parser.add_argument("--max-seconds", type=float, default=None)
    parser.add_argument("--language", choices=["auto", "zh", "en", "yue",
                                               "ja", "ko"], default=None,
                        help="识别语言，默认取 config（zh）")
    parser.add_argument("--vad", choices=["fsmn", "energy", "none"],
                        default=None, help="覆盖 config 的 VAD")
    parser.add_argument("--debug-tokens", action="store_true",
                        help="打印 CTC token")
    parser.add_argument("--tts", action="store_true",
                        help="识别后用 SenseVoice 文本合成语音并播放")
    parser.add_argument("--tts-voice", type=int, default=None,
                        help="TTS 音色，默认取 config（0 女声）")
    parser.add_argument("--tts-speed", type=float, default=None,
                        help="TTS 语速，默认取 config")
    parser.add_argument("--tts-sink", default=None,
                        help="Pulse sink，默认取 config")
    args = parser.parse_args()

    cfg = load_config(args.config)
    if args.vad:
        cfg["vad"] = args.vad
    source = args.source or cfg["source"]
    max_seconds = args.max_seconds or float(cfg.get("max_seconds", 20))
    language = args.language or cfg.get("language", "zh")

    asr = make_asr(cfg, language)

    tts = None
    tts_cfg = cfg.get("tts", {})
    tts_voice = (args.tts_voice if args.tts_voice is not None
                 else int(tts_cfg.get("voice", 0)))
    tts_speed = (args.tts_speed if args.tts_speed is not None
                 else float(tts_cfg.get("speed", 1.0)))
    tts_sink = args.tts_sink or tts_cfg.get("sink")
    if args.tts:
        from tts.tts_engine import create_tts
        print("--> 加载 TTS（sherpa VITS zh-ll）...", flush=True)
        t0 = time.time()
        tts = create_tts(cfg)
        print("--> TTS 加载 %.2fs（%d 音色，%dHz）" % (
            time.time() - t0, tts.num_speakers, tts.sample_rate),
            flush=True)

    try:
        if args.wav:
            audio, sr = sf.read(args.wav, dtype="float32")
            if audio.ndim > 1:
                audio = audio.mean(axis=1)
            if sr != SAMPLE_RATE:
                audio = resample_linear(audio, sr, SAMPLE_RATE)
            text, chunks, elapsed = infer_audio(
                asr, audio, cfg, language, args.debug_tokens)
            print("WAV: %s" % args.wav, flush=True)
            print("You: %s" % (text if text else "(空)"), flush=True)
            print("[耗时] %.2fs / %d 段" % (elapsed, len(chunks)),
                  flush=True)
            speak_text(tts, text, tts_voice, tts_speed, tts_sink,
                       tts_cfg.get("out_wav", "/tmp/tts_last.wav"))
            if args.save_wav:
                sf.write(args.save_wav, audio, SAMPLE_RATE,
                         subtype="PCM_16")
            return

        print("麦克风 source: %s (Pulse)" % source, flush=True)
        while True:
            try:
                input("\n按 Enter 开始录音（Ctrl+C 退出）...")
            except EOFError:
                break
            rec = PulseRecorder(source, SAMPLE_RATE, max_seconds)
            rec.start()
            print("录音中... 再按 Enter 停止", flush=True)
            try:
                input()
            except EOFError:
                pass
            pcm, err = rec.stop_and_get()
            if err:
                print("[parec] " + err[-300:], flush=True)
            if rec.truncated:
                print("超过 %.0fs，已截断" % max_seconds, flush=True)
            if len(pcm) < int(0.3 * SAMPLE_RATE) * 2:
                print("录音太短/无音频（检查 Pulse source）", flush=True)
                continue
            if args.save_wav:
                sf.write(args.save_wav, np.frombuffer(pcm, dtype=np.int16),
                         SAMPLE_RATE, subtype="PCM_16")
                print("已保存: %s" % args.save_wav, flush=True)
            audio = (np.frombuffer(pcm, dtype=np.int16)
                     .astype(np.float32) / 32768.0)
            text, chunks, elapsed = infer_audio(
                asr, audio, cfg, language, args.debug_tokens)
            print("You: %s" % (text if text else "(空)"), flush=True)
            print("[耗时] 录音 %.1fs / 推理 %.2fs / %d 段" % (
                len(audio) / SAMPLE_RATE, elapsed, len(chunks)), flush=True)
            speak_text(tts, text, tts_voice, tts_speed, tts_sink,
                       tts_cfg.get("out_wav", "/tmp/tts_last.wav"))
    except KeyboardInterrupt:
        print("\n退出", flush=True)
    finally:
        asr.close()
        if tts is not None:
            tts.close()


if __name__ == "__main__":
    main()
