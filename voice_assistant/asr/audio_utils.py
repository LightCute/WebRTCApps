#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""音频工具：静音裁剪 + FSMN VAD 分段 + 能量分段 fallback。"""

import os
import sys

import numpy as np

SAMPLE_RATE = 16000
_FSMN_CACHE = {}


def trim_silence(audio, frame_ms=20, rel=0.15, margin=0.25,
                 min_rms=0.006, min_keep=0.3):
    """按 20ms 能量裁掉首尾静音；找不到语音时原样返回。"""
    audio = np.asarray(audio, dtype=np.float32)
    frame = int(SAMPLE_RATE * frame_ms / 1000)
    if frame <= 0 or len(audio) < frame:
        return audio
    frames = len(audio) // frame
    rms = np.sqrt(np.mean(
        audio[:frames * frame].reshape(frames, frame) ** 2, axis=1))
    peak = float(rms.max())
    if peak < min_rms:
        return audio
    idx = np.where(rms > max(peak * rel, min_rms))[0]
    if len(idx) == 0:
        return audio
    start = max(0, int(idx[0]) * frame - int(margin * SAMPLE_RATE))
    end = min(len(audio),
              (int(idx[-1]) + 1) * frame + int(margin * SAMPLE_RATE))
    if end - start < int(min_keep * SAMPLE_RATE):
        return audio
    return audio[start:end]


def _speech_regions(audio, frame_ms=20, rel=0.15, min_rms=0.006,
                    min_gap_ms=250, min_speech_ms=150):
    """返回 [(start,end), ...] 采样点区间。"""
    frame = int(SAMPLE_RATE * frame_ms / 1000)
    if frame <= 0 or len(audio) < frame:
        return []
    frames = len(audio) // frame
    rms = np.sqrt(np.mean(
        audio[:frames * frame].reshape(frames, frame) ** 2, axis=1))
    peak = float(rms.max())
    if peak < min_rms:
        return []
    active = rms > max(peak * rel, min_rms)
    regions = []
    start = None
    gap = 0
    min_gap = int(min_gap_ms / frame_ms)
    for i, flag in enumerate(active):
        if flag:
            if start is None:
                start = i
            gap = 0
        elif start is not None:
            gap += 1
            if gap >= min_gap:
                end = i - gap + 1
                if (end - start) * frame_ms >= min_speech_ms:
                    regions.append((start * frame, end * frame))
                start = None
                gap = 0
    if start is not None:
        end = frames - gap
        if (end - start) * frame_ms >= min_speech_ms:
            regions.append((start * frame, end * frame))
    return regions


def _split_one_region(audio, start, end, max_samples):
    """把一个长区间在能量最低处递归切开。"""
    if end - start <= max_samples:
        return [audio[start:end]]
    frame = int(SAMPLE_RATE * 0.02)
    n = (end - start) // frame
    if n <= 0:
        return [audio[start:end]]
    seg = audio[start:start + n * frame].reshape(n, frame)
    rms = np.sqrt(np.mean(seg ** 2, axis=1))
    lo = int(n * 0.55)
    hi = max(lo + 1, min(n, int(max_samples / frame) + 1))
    if hi <= lo:
        cut = start + max_samples
    else:
        cut_frame = lo + int(np.argmin(rms[lo:hi]))
        cut = start + cut_frame * frame
    left = _split_one_region(audio, start, cut, max_samples)
    right = _split_one_region(audio, cut, end, max_samples)
    return left + right


def split_by_energy(audio, max_seconds=9.5, frame_ms=20, rel=0.15,
                    min_rms=0.006, margin_ms=150):
    """能量 VAD：找语音区间，并把超过 max_seconds 的区间切开。"""
    audio = np.asarray(audio, dtype=np.float32)
    regions = _speech_regions(audio, frame_ms=frame_ms, rel=rel,
                              min_rms=min_rms)
    if not regions:
        return []
    margin = int(margin_ms / 1000 * SAMPLE_RATE)
    max_samples = int(max_seconds * SAMPLE_RATE)
    out = []
    for start, end in regions:
        start = max(0, start - margin)
        end = min(len(audio), end + margin)
        out.extend(_split_one_region(audio, start, end, max_samples))
    return [x for x in out if len(x) >= int(0.3 * SAMPLE_RATE)]


def _get_fsmn_vad(model_dir):
    model_dir = os.path.abspath(model_dir)
    if model_dir in _FSMN_CACHE:
        return _FSMN_CACHE[model_dir]
    if model_dir not in sys.path:
        sys.path.insert(0, model_dir)
    from sensevoice_rknn import FSMNVad
    vad = FSMNVad(model_dir)
    _FSMN_CACHE[model_dir] = vad
    return vad


def split_by_fsmn_vad(audio, model_dir, max_seconds=9.5, margin_ms=100,
                      min_ms=200):
    """FSMN VAD 分段；返回采样点数组列表。"""
    vad = _get_fsmn_vad(model_dir)
    segments = vad.segments_offline(np.asarray(audio, dtype=np.float32))
    margin = int(margin_ms / 1000 * SAMPLE_RATE)
    max_samples = int(max_seconds * SAMPLE_RATE)
    out = []
    for start_ms, end_ms in segments:
        start = max(0, int(start_ms / 1000 * SAMPLE_RATE) - margin)
        end = min(len(audio),
                  int(end_ms / 1000 * SAMPLE_RATE) + margin)
        if end - start < int(min_ms / 1000 * SAMPLE_RATE):
            continue
        chunk = audio[start:end]
        if len(chunk) > max_samples:
            out.extend(_split_one_region(chunk, 0, len(chunk), max_samples))
        else:
            out.append(chunk)
    return [x for x in out if len(x) >= int(0.3 * SAMPLE_RATE)]


def split_audio(audio, vad="fsmn", model_dir=None, max_seconds=9.5):
    """统一入口：FSMN 优先，失败/无结果时退回能量分段。"""
    audio = np.asarray(audio, dtype=np.float32).reshape(-1)
    if len(audio) < int(0.3 * SAMPLE_RATE):
        return []
    if float(np.sqrt(np.mean(audio ** 2))) < 0.002:
        return []
    # <= max_seconds 时 SenseVoice 一次就能吃下，不要切碎数字/短句。
    if len(audio) <= int(max_seconds * SAMPLE_RATE):
        trimmed = trim_silence(audio)
        return [trimmed] if len(trimmed) >= int(0.3 * SAMPLE_RATE) else []
    if vad == "none":
        trimmed = trim_silence(audio)
        return [trimmed] if len(trimmed) >= int(0.3 * SAMPLE_RATE) else []
    if vad == "fsmn" and model_dir:
        try:
            chunks = split_by_fsmn_vad(audio, model_dir,
                                       max_seconds=max_seconds)
            if chunks:
                return chunks
        except Exception:  # noqa: BLE001
            # 静音时 FSMN 可能抛内部异常；直接走能量 fallback。
            pass
    return split_by_energy(audio, max_seconds=max_seconds)


class EnergyVadSegmenter:
    """20ms 帧的能量 VAD：0.3s 尾静音断句，最长 9.5s（流式）。"""

    def __init__(self, rms_threshold=0.012, frame_ms=20, tail_ms=300,
                 max_ms=9500, min_ms=250, pre_roll_ms=200):
        self.thr = float(rms_threshold)
        self.frame = int(16000 * frame_ms / 1000)  # 320
        self.tail_frames = int(tail_ms / frame_ms)
        self.max_frames = int(max_ms / frame_ms)
        self.min_frames = int(min_ms / frame_ms)
        self.pre = []
        self.pre_max = max(1, int(pre_roll_ms / frame_ms))
        self.frames = []
        self.silence = 0
        self.in_speech = False

    def push(self, samples):
        """samples: int16 一拍（frame 长）。返回结束的 segment(float32) 或 None。"""
        x = samples.astype(np.float32) / 32768.0
        rms = float(np.sqrt(np.mean(x * x))) if len(x) else 0.0
        voiced = rms >= self.thr
        if not self.in_speech:
            self.pre.append(x)
            if len(self.pre) > self.pre_max:
                self.pre.pop(0)
            if voiced:
                self.in_speech = True
                self.silence = 0
                self.frames = list(self.pre)
                self.pre = []
            return None
        self.frames.append(x)
        if voiced:
            self.silence = 0
        else:
            self.silence += 1
        if self.silence >= self.tail_frames or len(self.frames) >= self.max_frames:
            return self._finish()
        return None

    def _finish(self):
        frames = self.frames
        self.frames = []
        self.in_speech = False
        self.silence = 0
        self.pre = []
        if len(frames) < self.min_frames:
            return None
        return np.concatenate(frames)
