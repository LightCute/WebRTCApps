#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""TTS 输出：整句 WAV（paplay）与流式 PCM（pacat）。"""

import os
import subprocess
import time

import numpy as np
import soundfile as sf

DEFAULT_SINK = "alsa_output.platform-nau8822-sound.stereo-fallback"


def save_wav(path, samples, sample_rate):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    sf.write(path, np.asarray(samples, dtype=np.float32), int(sample_rate),
             subtype="PCM_16")


def play_wav(path, sink=None):
    sink = sink or DEFAULT_SINK
    cmd = ["paplay", "--device=" + sink, path]
    return subprocess.run(cmd, check=False).returncode


def speak(tts, text, voice=0, speed=1.0, sink=None,
          out_path="/tmp/tts_last.wav"):
    """合成并播放；返回 (duration_s, synth_s, samples, sample_rate)。"""
    if not (text or "").strip():
        return 0.0, 0.0, np.zeros(0, dtype=np.float32), 0
    t0 = time.time()
    samples, sample_rate = tts.synthesize(text, voice=voice, speed=speed)
    synth_s = time.time() - t0
    if samples.size == 0:
        return 0.0, synth_s, samples, sample_rate
    duration = samples.size / float(sample_rate)
    save_wav(out_path, samples, sample_rate)
    play_wav(out_path, sink)
    return duration, synth_s, samples, sample_rate


class StreamingSpeaker:
    """pacat 原始 PCM 管道：合成一块播一块，显著降低首音延迟。

    stop_event（threading.Event）置位时停止生成与播放，用于唤醒词打断。
    """

    def __init__(self, sink=None, sample_rate=16000, stop_event=None):
        self.sink = sink or DEFAULT_SINK
        self.sample_rate = int(sample_rate)
        self.stop_event = stop_event
        self.proc = None
        self.t0 = 0.0
        self.first_write_s = None
        self.written_bytes = 0
        self.chunks = 0

    def start(self):
        cmd = [
            "pacat", "--playback", "--raw", "--format=s16le",
            "--rate=%d" % self.sample_rate, "--channels=1",
            "--device=" + self.sink,
        ]
        self.proc = subprocess.Popen(
            cmd, stdin=subprocess.PIPE,
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.t0 = time.time()

    def feed(self, samples):
        """samples: float32 [-1,1]；返回 1 继续，0 停止。"""
        if self.proc is None or self.proc.stdin is None:
            return 0
        if self.stop_event is not None and self.stop_event.is_set():
            return 0
        data = (np.clip(np.asarray(samples, dtype=np.float32), -1.0, 1.0)
                * 32767.0).astype("<i2").tobytes()
        try:
            self.proc.stdin.write(data)
            self.proc.stdin.flush()
        except (BrokenPipeError, ValueError):
            return 0
        self.chunks += 1
        if self.first_write_s is None:
            self.first_write_s = time.time() - self.t0
        self.written_bytes += len(data)
        return 1

    def stop(self, kill=False):
        if self.proc is None:
            return
        try:
            self.proc.stdin.close()
        except Exception:  # noqa: BLE001
            pass
        if kill:
            self.proc.terminate()
        try:
            self.proc.wait(timeout=3)
        except Exception:  # noqa: BLE001
            self.proc.kill()
        self.proc = None


def speak_stream(tts, text, voice=0, speed=1.0, sink=None,
                 stop_event=None, save_path=None):
    """流式合成+播放。

    返回 dict：audio_s/synth_s/first_s/chunks/sample_rate。
    """
    stats = {"audio_s": 0.0, "synth_s": 0.0, "first_s": -1.0,
             "chunks": 0, "sample_rate": tts.sample_rate}
    if not (text or "").strip():
        return stats
    speaker = StreamingSpeaker(sink, tts.sample_rate, stop_event)
    speaker.start()

    def cb(samples, progress):
        return speaker.feed(samples)

    t0 = time.time()
    audio = tts.tts.generate(text, sid=int(voice), speed=float(speed),
                             callback=cb)
    stats["synth_s"] = time.time() - t0
    stats["first_s"] = (speaker.first_write_s
                        if speaker.first_write_s is not None else -1.0)
    stats["chunks"] = speaker.chunks
    stats["audio_s"] = len(audio.samples) / float(audio.sample_rate)
    if save_path:
        save_wav(save_path, audio.samples, audio.sample_rate)
    interrupted = stop_event is not None and stop_event.is_set()
    speaker.stop(kill=interrupted)
    return stats
