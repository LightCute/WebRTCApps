#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""WAV 回归测试：用已知语音文件检查 SenseVoice RKNN 的输出。

用法（板卡，系统 Python 3.10）：
  /usr/bin/python3 tests/test_asr_wav.py --selftest
  /usr/bin/python3 tests/test_asr_wav.py --data-dir /tmp/asr_test \
      --manifest tests/testdata/asr_manifest.json \
      --json-out /tmp/asr_test/asr_report.json

清单里 file 可以是相对 --data-dir 的文件名，也可以是绝对路径。
"""

import argparse
import json
import os
import re
import sys
import time

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from asr.asr_sensevoice import SenseVoiceAsr  # noqa: E402
from asr.audio_utils import SAMPLE_RATE, split_audio, trim_silence  # noqa: E402


def make_engine(args):
    cfg = json.load(open(args.config, encoding="utf-8"))
    return SenseVoiceAsr(
        cfg["encoder"], cfg["embedding"], cfg["bpe"], cfg["cmvn"],
        language=cfg.get("language", "zh"),
        use_itn=cfg.get("use_itn", True),
        trim=False), cfg


def resample_linear(audio, src_rate, dst_rate):
    if src_rate == dst_rate:
        return audio.astype(np.float32)
    duration = len(audio) / float(src_rate)
    n = int(round(duration * dst_rate))
    if n <= 0:
        return np.zeros(0, dtype=np.float32)
    src_t = np.linspace(0.0, duration, len(audio), endpoint=False)
    dst_t = np.linspace(0.0, duration, n, endpoint=False)
    return np.interp(dst_t, src_t, audio).astype(np.float32)


def normalize(text):
    text = (text or "").lower()
    # 保留中英文和数字，其余（标点、空白）统一成空格。
    text = re.sub(r"[^0-9a-z一-鿿]+", " ", text)
    return " ".join(text.split())


def has_chinese(text):
    return any("一" <= ch <= "鿿" for ch in (text or ""))


def edit_distance(a, b):
    if len(a) < len(b):
        a, b = b, a
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1,
                           prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def cer(expected, actual):
    e, a = normalize(expected), normalize(actual)
    if not e:
        return 0.0 if not a else 1.0
    return edit_distance(e, a) / float(len(e))


def load_wav(path):
    audio, sr = sf.read(path, dtype="float32")
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    if sr != SAMPLE_RATE:
        audio = resample_linear(audio, sr, SAMPLE_RATE)
    return audio, sr


def check_case(case, actual):
    """返回 (ok, detail, cer_info)。"""
    norm = normalize(actual)
    mode = case.get("mode", "cer")
    expected = case.get("expected", "")
    cer_info = ("%.3f" % cer(expected, actual)) if expected else "-"

    if mode == "cer":
        score = cer(expected, actual)
        ok = score <= float(case.get("max_cer", 0.3))
        detail = "cer=%.3f" % score
    elif mode == "nonempty":
        n = len(norm.replace(" ", ""))
        ok = n >= int(case.get("min_chars", 1))
        detail = "chars=%d" % n
    elif mode == "prefix":
        e = normalize(expected)
        a = norm
        ok = bool(a) and (e.startswith(a) or a in e)
        detail = "prefix" if ok else "no-prefix"
    elif mode == "max_chars":
        n = len(norm.replace(" ", ""))
        ok = n <= int(case.get("max_chars", 8))
        detail = "chars=%d" % n
    elif mode == "any":
        ok = True
        detail = "observed"
    else:
        return False, "unknown-mode:%s" % mode, cer_info

    if case.get("require_chinese") and not has_chinese(actual):
        ok = False
        detail += " no-chinese"
    return ok, detail, cer_info


def run_selftest():
    assert cer("abc", "abc") == 0.0
    assert cer("abc", "abd") > 0.0
    assert normalize("Hello, 世界!") == "hello 世界"
    tone = np.zeros(SAMPLE_RATE * 2, dtype=np.float32)
    tone[SAMPLE_RATE // 2:SAMPLE_RATE * 3 // 2] = 0.1
    trimmed = trim_silence(tone)
    assert 0 < len(trimmed) < len(tone)
    chunks = split_audio(tone, vad="energy")
    assert chunks and len(chunks[0]) < len(tone)
    print("selftest: PASS")


def short(text, limit=88):
    text = (text or "").replace("\n", " ")
    return text if len(text) <= limit else text[:limit] + "..."


def main():
    parser = argparse.ArgumentParser(description="SenseVoice RKNN WAV 回归")
    parser.add_argument("--config", default=os.path.join(ROOT, "config.json"))
    parser.add_argument("--vad", choices=["fsmn", "energy", "none"],
                        default="", help="覆盖 config 的 VAD")
    parser.add_argument("--manifest", default=os.path.join(
        HERE, "testdata", "asr_manifest.json"))
    parser.add_argument("--data-dir", default="/tmp/asr_test")
    parser.add_argument("--json-out", default="")
    parser.add_argument("--only", default="", help="逗号分隔的 case id")
    parser.add_argument("--selftest", action="store_true")
    parser.add_argument("--debug-tokens", action="store_true")
    args = parser.parse_args()

    if args.selftest:
        run_selftest()
        return 0

    with open(args.manifest, "r", encoding="utf-8") as f:
        cases = json.load(f)

    only = set(x for x in args.only.split(",") if x)
    if only:
        cases = [c for c in cases if c.get("id") in only]

    t_load = time.time()
    asr, cfg = make_engine(args)
    if args.vad:
        cfg["vad"] = args.vad
    language = cfg.get("language", "zh")
    print("--> SenseVoice 加载 %.2fs（语言 %s，VAD %s）..." % (
        time.time() - t_load, language, cfg.get("vad", "fsmn")), flush=True)

    results = []
    required_total = required_pass = 0
    try:
        for case in cases:
            cid = case.get("id", "?")
            lang = case.get("language", language)
            path = case["file"]
            if not os.path.isabs(path):
                path = os.path.join(args.data_dir, path)
            required = bool(case.get("required", False))
            if required:
                required_total += 1

            if not os.path.exists(path):
                status = "FAIL" if required else "SKIP"
                print("[%s] %-22s missing: %s" % (status, cid, path),
                      flush=True)
                results.append({"id": cid, "status": status, "file": path,
                                "error": "missing"})
                continue

            audio, src_rate = load_wav(path)
            duration = len(audio) / float(SAMPLE_RATE)
            t0 = time.time()
            try:
                vad = cfg.get("vad", "fsmn")
                chunks = split_audio(
                    audio, vad=vad,
                    model_dir=cfg.get("vad_model_dir"),
                    max_seconds=float(cfg.get("max_segment_seconds", 9.5)))
                texts = [asr.infer(chunk, language=lang) for chunk in chunks]
                sep = " " if lang in ("en", "auto") else ""
                actual = sep.join(t for t in texts if t)
                elapsed = time.time() - t0
            except Exception as exc:  # noqa: BLE001
                status = "FAIL" if required else "ERROR"
                print("[%s] %-22s lang=%s dur=%.2fs exception: %s" % (
                    status, cid, lang, duration, exc), flush=True)
                results.append({"id": cid, "status": status, "file": path,
                                "language": lang, "duration_s": duration,
                                "error": str(exc)})
                continue

            ok, detail, cer_info = check_case(case, actual)
            status = "PASS" if ok else ("FAIL" if required else "WARN")
            if required and ok:
                required_pass += 1
            print("[%s] %-22s lang=%s src=%dHz dur=%.2fs infer=%.2fs "
                  "%s cer=%s" % (status, cid, lang, src_rate, duration,
                                 elapsed, detail, cer_info), flush=True)
            print("       expected: %s" % short(case.get("expected", "")),
                  flush=True)
            print("       actual  : %s" % short(actual), flush=True)
            token_ids = getattr(asr, "last_token_ids", None)
            token_texts = getattr(asr, "last_token_texts", [])
            if args.debug_tokens and token_ids:
                pairs = ["%d:%s" % (i, t) for i, t in zip(
                    token_ids, token_texts)]
                print("       tokens  : %s" % " ".join(pairs), flush=True)
            results.append({
                "id": cid, "status": status, "file": path,
                "language": lang, "source_rate": src_rate,
                "duration_s": round(duration, 3),
                "infer_s": round(elapsed, 3),
                "expected": case.get("expected", ""),
                "actual": actual, "detail": detail,
                "cer": None if cer_info == "-" else float(cer_info),
                "required": required,
            })
    finally:
        asr.close()

    summary = {
        "required_total": required_total,
        "required_pass": required_pass,
        "failed": [r["id"] for r in results if r["status"] == "FAIL"],
        "warnings": [r["id"] for r in results if r["status"] == "WARN"],
    }
    print("\n== summary == required %d/%d, failed=%s, warn=%s" % (
        required_pass, required_total, summary["failed"],
        summary["warnings"]), flush=True)

    report_path = args.json_out or os.path.join(args.data_dir,
                                                "asr_report.json")
    try:
        with open(report_path, "w", encoding="utf-8") as f:
            json.dump({"summary": summary, "cases": results}, f,
                      ensure_ascii=False, indent=2)
        print("report: %s" % report_path, flush=True)
    except OSError as exc:
        print("report write failed: %s" % exc, flush=True)

    return 0 if required_pass == required_total else 1


if __name__ == "__main__":
    sys.exit(main())
