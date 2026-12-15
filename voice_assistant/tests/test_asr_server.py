#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""共享 ASR 服务测试（板卡运行）。

覆盖：
  T1 启动 + 识别正确性（TTS 合成 wav → 客户端 infer）
  T2 单实例（第二个进程直接退出）
  T3 双客户端并发（模型推理串行、都拿到结果）
  T4 服务被杀后客户端自动重新拉起
  T5 无客户端空闲退出 + socket 清理
  T6 remote_asr_caption.py --wav 走共享服务

用法（板卡）：
  /home/elf/miniconda3/envs/tts/bin/python test_asr_server.py
"""

import argparse
import os
import re
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
sys.path.insert(0, ROOT)

from asr.asr_client import AsrClient, AsrError, probe  # noqa: E402

SOCK = "/tmp/asr_test.sock"
IDLE_SOCK = "/tmp/asr_test_idle.sock"
WAV = "/tmp/asr_test_q.wav"
PY = sys.executable

results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(("PASS " if ok else "FAIL ") + name +
          ((" | " + detail) if detail else ""), flush=True)


def socket_pids(path):
    """匹配 asr_server 进程（按 socket 参数），返回 pid 列表。"""
    out = subprocess.run(["pgrep", "-f", "asr_server.py --socket " + path],
                         capture_output=True, text=True).stdout
    return [int(x) for x in out.split()]


def wait_probe(path, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if probe(path):
            return True
        time.sleep(0.2)
    return False


def tts_wav(text, path):
    import json
    from tts.tts_engine import create_tts
    from tts.tts_play import save_wav
    cfg = json.load(open(os.path.join(ROOT, "config.json")))
    tts = create_tts(cfg)
    samples, sr = tts.synthesize(text, voice=0, speed=1.0)
    save_wav(path, samples, sr)
    tts.close()


def load_wav_float(path):
    import soundfile as sf
    audio, rate = sf.read(path, dtype="float32", always_2d=False)
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    if rate != 16000:
        duration = len(audio) / float(rate)
        n = int(duration * 16000)
        src_t = np.linspace(0.0, duration, len(audio), endpoint=False)
        dst_t = np.linspace(0.0, duration, n, endpoint=False)
        audio = np.interp(dst_t, src_t, audio)
    return np.asarray(audio, dtype=np.float32)


def cleanup():
    for path in (SOCK, IDLE_SOCK):
        for pid in socket_pids(path):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav", default="", help="已生成的测试 wav（默认 TTS 生成）")
    args = ap.parse_args()
    cleanup()
    try:
        os.unlink(SOCK)
        os.unlink(SOCK + ".lock")
        os.unlink(IDLE_SOCK)
        os.unlink(IDLE_SOCK + ".lock")
    except OSError:
        pass

    wav = args.wav
    if not wav:
        print("生成测试音频（TTS）…", flush=True)
        tts_wav("今天天气怎么样？", WAV)
        wav = WAV
    audio = load_wav_float(wav)
    print("测试音频:", wav, "%.2fs" % (len(audio) / 16000.0), flush=True)

    # T1 启动 + 识别
    client = AsrClient(SOCK, timeout=90)
    try:
        text = client.infer(audio)
    except AsrError as e:
        check("T1 识别", False, str(e))
        text = ""
    else:
        check("T1 识别", bool(re.search(r"[一-鿿]", text)), text)
    pids = socket_pids(SOCK)
    check("T1 服务进程", len(pids) == 1, str(pids))

    # T2 单实例
    second = subprocess.run(
        [PY, os.path.join(ROOT, "asr_server.py"), "--socket", SOCK],
        capture_output=True, text=True, timeout=30)
    alive = socket_pids(SOCK)
    check("T2 单实例", second.returncode == 0 and len(alive) == 1,
          "rc=%s pids=%s" % (second.returncode, alive))

    # T3 并发
    out = []
    lock = threading.Lock()

    def worker():
        c = AsrClient(SOCK, timeout=90)
        try:
            t = c.infer(audio)
        except AsrError as e:
            t = ""
            print("并发客户端错误:", e, flush=True)
        finally:
            c.close()
        with lock:
            out.append(t)

    ths = [threading.Thread(target=worker) for _ in range(2)]
    t0 = time.time()
    for t in ths:
        t.start()
    for t in ths:
        t.join(120)
    ok = len(out) == 2 and all(re.search(r"[一-鿿]", x or "") for x in out)
    check("T3 双客户端并发", ok, "%.1fs %s" % (time.time() - t0, out))

    # T4 杀掉服务后客户端自动拉起
    old = socket_pids(SOCK)
    for pid in old:
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
    time.sleep(0.5)
    try:
        text2 = client.infer(audio)
    except AsrError as e:
        text2 = ""
        print("重连错误:", e, flush=True)
    new = socket_pids(SOCK)
    check("T4 自动重新拉起",
          bool(re.search(r"[一-鿿]", text2 or "")) and len(new) == 1 and
          (not old or new != old), "new=%s text=%s" % (new, text2[:20]))

    client.close()

    # T5 空闲退出
    idle = subprocess.Popen(
        [PY, os.path.join(ROOT, "asr_server.py"), "--socket", IDLE_SOCK,
         "--idle-exit", "2"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    ok_ready = wait_probe(IDLE_SOCK, 60)
    # 建一次连接后立刻断开，之后应无客户端空闲退出
    if ok_ready:
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(IDLE_SOCK)
            s.close()
        except OSError:
            ok_ready = False
    try:
        rc = idle.wait(timeout=30)
    except subprocess.TimeoutExpired:
        idle.kill()
        rc = None
    gone = not os.path.exists(IDLE_SOCK)
    check("T5 空闲退出", ok_ready and rc == 0 and gone,
          "ready=%s rc=%s socket_gone=%s" % (ok_ready, rc, gone))

    # T6 remote_asr_caption --wav 走共享服务
    r = subprocess.run(
        [PY, os.path.join(ROOT, "remote_asr_caption.py"), "--wav", wav,
         "--asr-socket", SOCK],
        capture_output=True, text=True, timeout=180)
    lines = [ln for ln in r.stdout.splitlines() if ln.startswith("ASR:")]
    check("T6 字幕 --wav", bool(lines) and
          bool(re.search(r"[一-鿿]", " ".join(lines))),
          "rc=%s %s" % (r.returncode, (lines[-1] if lines else
                                       r.stdout[-200:])))
    if r.returncode != 0:
        print(r.stdout[-800:], r.stderr[-800:], flush=True)

    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    try:
        rc = main()
    finally:
        cleanup()
    sys.exit(rc)
