#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""SenseVoiceSmall RKNN 推理封装（板卡系统 Python 3.10）。

模型：happyme531/SenseVoiceSmall-RKNN2 的 RK3588 版本
  sense-voice-encoder.rknn  [1, 171, 560]
  embedding.npy / am.mvn / chn_jpn_yue_eng_ko_spectok.bpe.model
依赖：kaldi_native_fbank、sentencepiece、soundfile、numpy、rknnlite
"""

import re

import numpy as np
import soundfile as sf

try:
    import kaldi_native_fbank as knf
except ImportError:  # pragma: no cover
    knf = None

try:
    import sentencepiece as spm
except ImportError:  # pragma: no cover
    spm = None

try:
    from rknnlite.api import RKNNLite
except ImportError:  # pragma: no cover
    RKNNLite = None

try:
    from .audio_utils import trim_silence
except ImportError:  # pragma: no cover
    try:
        from audio_utils import trim_silence
    except ImportError:
        trim_silence = None

SAMPLE_RATE = 16000
RKNN_INPUT_LEN = 171
SPEECH_SCALE = 1.0

# SenseVoice 的 language / textnorm 查询 id
LANGUAGE_IDS = {"auto": 0, "zh": 3, "en": 4, "yue": 7, "ja": 11, "ko": 12}
TEXTNORM_WITH_ITN = 14
TEXTNORM_WO_ITN = 15


class WavFrontend:
    """FunASR WavFrontend：fbank(80) + LFR(7,6) + CMVN。"""

    def __init__(self, cmvn_file=None, fs=16000, window="hamming",
                 n_mels=80, frame_length=25, frame_shift=10,
                 lfr_m=7, lfr_n=6, dither=0.0):
        if knf is None:
            raise RuntimeError(
                "kaldi_native_fbank 不可用，请先安装："
                "pip install --user kaldi_native_fbank")
        opts = knf.FbankOptions()
        opts.frame_opts.samp_freq = fs
        opts.frame_opts.dither = dither
        opts.frame_opts.window_type = window
        opts.frame_opts.frame_shift_ms = float(frame_shift)
        opts.frame_opts.frame_length_ms = float(frame_length)
        opts.mel_opts.num_bins = n_mels
        opts.energy_floor = 0
        opts.frame_opts.snip_edges = True
        opts.mel_opts.debug_mel = False
        self.opts = opts
        self.lfr_m = lfr_m
        self.lfr_n = lfr_n
        self.cmvn_file = cmvn_file
        self.cmvn = self.load_cmvn() if cmvn_file else None

    def load_cmvn(self):
        means_list = []
        vars_list = []
        with open(self.cmvn_file, "r", encoding="utf-8") as f:
            lines = f.readlines()
        for i, line in enumerate(lines):
            item = line.split()
            if not item:
                continue
            if item[0] == "<AddShift>" and i + 1 < len(lines):
                next_item = lines[i + 1].split()
                if next_item and next_item[0] == "<LearnRateCoef>":
                    means_list = list(next_item[3:len(next_item) - 1])
            elif item[0] == "<Rescale>" and i + 1 < len(lines):
                next_item = lines[i + 1].split()
                if next_item and next_item[0] == "<LearnRateCoef>":
                    vars_list = list(next_item[3:len(next_item) - 1])
        return np.array([np.array(means_list, dtype=np.float64),
                         np.array(vars_list, dtype=np.float64)])

    @staticmethod
    def apply_lfr(inputs, lfr_m, lfr_n):
        lfr_inputs = []
        t = inputs.shape[0]
        t_lfr = int(np.ceil(t / lfr_n))
        left_padding = np.tile(inputs[0], ((lfr_m - 1) // 2, 1))
        inputs = np.vstack((left_padding, inputs))
        t = t + (lfr_m - 1) // 2
        for i in range(t_lfr):
            if lfr_m <= t - i * lfr_n:
                lfr_inputs.append(
                    inputs[i * lfr_n:i * lfr_n + lfr_m].reshape(1, -1))
            else:
                num_padding = lfr_m - (t - i * lfr_n)
                frame = inputs[i * lfr_n:].reshape(-1)
                for _ in range(num_padding):
                    frame = np.hstack((frame, inputs[-1]))
                lfr_inputs.append(frame)
        return np.vstack(lfr_inputs).astype(np.float32)

    def apply_cmvn(self, inputs):
        frame, dim = inputs.shape
        means = np.tile(self.cmvn[0:1, :dim], (frame, 1))
        vars_ = np.tile(self.cmvn[1:2, :dim], (frame, 1))
        return ((inputs + means) * vars_).astype(np.float32)

    def fbank(self, waveform):
        waveform = waveform * (1 << 15)
        fbank_fn = knf.OnlineFbank(self.opts)
        fbank_fn.accept_waveform(self.opts.frame_opts.samp_freq,
                                 waveform.tolist())
        frames = fbank_fn.num_frames_ready
        mat = np.empty([frames, self.opts.mel_opts.num_bins])
        for i in range(frames):
            mat[i, :] = fbank_fn.get_frame(i)
        return mat.astype(np.float32)

    def get_features(self, waveform):
        feat = self.fbank(np.asarray(waveform, dtype=np.float32))
        if feat.shape[0] == 0:
            return feat
        feat = self.apply_lfr(feat, self.lfr_m, self.lfr_n)
        if self.cmvn is not None:
            feat = self.apply_cmvn(feat)
        return feat


class SenseVoiceAsr:
    def __init__(self, encoder_path, embedding_path, bpe_path, cmvn_path=None,
                 language="zh", use_itn=True, trim=True):
        if RKNNLite is None:
            raise RuntimeError(
                "rknnlite 不可用：请用板卡系统 /usr/bin/python3 运行")
        if spm is None:
            raise RuntimeError("sentencepiece 不可用，请先安装")
        self.frontend = WavFrontend(cmvn_file=cmvn_path)
        self.embedding = np.load(embedding_path)
        self.sp = spm.SentencePieceProcessor()
        self.sp.load(bpe_path)
        self.language = language
        self.use_itn = use_itn
        self.trim = trim
        self.encoder = RKNNLite(verbose=False)
        ret = self.encoder.load_rknn(encoder_path)
        if ret != 0:
            raise RuntimeError("load_rknn failed (%d): %s" % (ret, encoder_path))
        ret = self.encoder.init_runtime()
        if ret != 0:
            raise RuntimeError("init_runtime failed (%d): %s" % (ret, encoder_path))

    @staticmethod
    def _unique_consecutive(ids, blank_id=0):
        ids = np.asarray(ids).reshape(-1)
        if ids.size == 0:
            return []
        mask = np.append([True], ids[1:] != ids[:-1])
        out = ids[mask]
        return out[out != blank_id].tolist()

    @staticmethod
    def _clean(text):
        # 去掉 <|zh|>、<|withitn|>、<|HAPPY|> 等控制/情感标签
        text = re.sub(r"<\|[^>]*\|>", "", text)
        text = re.sub(r"([。！？，、])[。！？，、]+", r"\1", text)
        text = re.sub(r"[，、]+$", "", text)
        return text.strip()

    def infer(self, audio_float, language=None, use_itn=None):
        self.last_token_ids = []
        self.last_token_texts = []
        audio = np.asarray(audio_float, dtype=np.float32).reshape(-1)
        if self.trim and trim_silence is not None:
            audio = trim_silence(audio)
        feat = self.frontend.get_features(audio)
        if feat.shape[0] == 0:
            return ""
        max_frames = RKNN_INPUT_LEN - 4
        if feat.shape[0] > max_frames:
            feat = feat[:max_frames]

        lang = language or self.language
        lang_id = LANGUAGE_IDS.get(lang, LANGUAGE_IDS["zh"])
        itn = self.use_itn if use_itn is None else bool(use_itn)

        lang_q = self.embedding[[[lang_id]]]
        event_q = self.embedding[[[1, 2]]]
        text_q = self.embedding[[[TEXTNORM_WITH_ITN if itn
                                  else TEXTNORM_WO_ITN]]]
        speech = (feat * SPEECH_SCALE)[None, :, :]
        x = np.concatenate([lang_q, event_q, text_q, speech],
                           axis=1).astype(np.float32)
        if x.shape[1] < RKNN_INPUT_LEN:
            x = np.pad(x, ((0, 0), (0, RKNN_INPUT_LEN - x.shape[1]), (0, 0)))
        elif x.shape[1] > RKNN_INPUT_LEN:
            x = x[:, :RKNN_INPUT_LEN, :]

        out = self.encoder.inference(inputs=[x])[0]
        logits = out[0]
        # happyme531 的模型输出是 [n_vocab, n_seq]；若相反则转置。
        if logits.shape[0] != 25055 and logits.shape[1] == 25055:
            logits = logits.T
        ids = self._unique_consecutive(logits.argmax(axis=0))
        if not ids:
            return ""
        self.last_token_ids = list(ids)
        try:
            self.last_token_texts = [self.sp.id_to_piece(int(i)) for i in ids]
        except Exception:  # noqa: BLE001
            self.last_token_texts = []
        text = self.sp.DecodeIds(ids)
        return self._clean(text)

    def close(self):
        try:
            self.encoder.release()
        except Exception:
            pass
