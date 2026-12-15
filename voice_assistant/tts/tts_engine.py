#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""TTS 统一入口。"""

from tts.tts_sherpa import TtsSherpa


def create_tts(config):
    """config["tts"] -> TtsSherpa。"""
    tts_cfg = (config or {}).get("tts", {})
    engine = tts_cfg.get("engine", "sherpa")
    if engine != "sherpa":
        raise ValueError("unsupported tts engine: %r" % (engine,))
    return TtsSherpa(
        tts_cfg.get("model_dir", "/home/elf/ai_demo/tts_vits_zh_ll"),
        num_threads=tts_cfg.get("num_threads", 4),
        max_num_sentences=tts_cfg.get("max_num_sentences", 1),
    )
