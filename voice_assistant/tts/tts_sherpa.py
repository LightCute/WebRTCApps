#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""sherpa-onnx VITS zh-ll 中文 TTS 封装。"""

import os

import numpy as np
import sherpa_onnx


class TtsSherpa:
    def __init__(self, model_dir, num_threads=4, max_num_sentences=1):
        model_dir = os.path.abspath(model_dir)
        model = os.path.join(model_dir, "model.onnx")
        lexicon = os.path.join(model_dir, "lexicon.txt")
        tokens = os.path.join(model_dir, "tokens.txt")
        for path in (model, lexicon, tokens):
            if not os.path.exists(path):
                raise FileNotFoundError(path)

        rule_fsts = []
        for name in ("number.fst", "date.fst", "phone.fst",
                     "new_heteronym.fst"):
            path = os.path.join(model_dir, name)
            if os.path.exists(path):
                rule_fsts.append(path)

        vits = sherpa_onnx.OfflineTtsVitsModelConfig(
            model=model, lexicon=lexicon, tokens=tokens)
        model_config = sherpa_onnx.OfflineTtsModelConfig(
            vits=vits, num_threads=int(num_threads))
        config = sherpa_onnx.OfflineTtsConfig(
            model=model_config,
            rule_fsts=",".join(rule_fsts),
            max_num_sentences=int(max_num_sentences),
        )
        self.tts = sherpa_onnx.OfflineTts(config)
        self.sample_rate = int(self.tts.sample_rate)
        self.num_speakers = int(self.tts.num_speakers)

    def synthesize(self, text, voice=0, speed=1.0):
        text = (text or "").strip()
        if not text:
            return np.zeros(0, dtype=np.float32), self.sample_rate
        audio = self.tts.generate(text, sid=int(voice), speed=float(speed))
        samples = np.asarray(audio.samples, dtype=np.float32)
        return samples, int(audio.sample_rate)

    def close(self):
        self.tts = None
