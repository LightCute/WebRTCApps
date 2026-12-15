#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""共享 ASR 服务：单实例 SenseVoice RKNN，供字幕与语音助手共用。

协议（Unix socket，二进制帧）：
  请求: b"A1" + <u32 nbytes> + float32le PCM(16k mono)
  应答: <u32 status> + <u32 nbytes> + utf8 text
  status: 0=ok, 1=无有效语音, 2=错误（text 为错误信息）

设计：
  - 先加载模型再 bind，客户端"能连上 = 已就绪"；
  - flock 单实例，重复启动直接退出；
  - 无客户端空闲 idle_exit 秒后自动退出，释放 ~1GB 内存；
  - 每条连接一个线程，模型推理用全局锁串行（RKNN 线程不安全）。

用法：
  python3 asr_server.py --socket /tmp/asr_server.sock
  python3 asr_server.py --wav test.wav          # 离线识别后退出
"""

import argparse
import fcntl
import json
import os
import socket
import struct
import sys
import threading
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, DIR)

from asr.asr_sensevoice import SenseVoiceAsr  # noqa: E402

MAGIC = b"A1"
MAX_PAYLOAD = 8 * 1024 * 1024  # float32 PCM，8MB ≈ 130s，足够 9.5s 分段
STATUS_OK = 0
STATUS_EMPTY = 1
STATUS_ERROR = 2


def log(*args):
    print("[ASR]", *args, flush=True)


def load_config(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def make_asr(cfg, language=""):
    return SenseVoiceAsr(
        encoder_path=cfg["encoder"],
        embedding_path=cfg["embedding"],
        bpe_path=cfg["bpe"],
        cmvn_path=cfg.get("cmvn"),
        language=language or cfg.get("language", "zh"),
        use_itn=cfg.get("use_itn", True),
        trim=True,
    )


def resample_linear(audio, src_rate, dst_rate=16000):
    if src_rate == dst_rate or len(audio) == 0:
        return np.asarray(audio, dtype=np.float32)
    duration = len(audio) / float(src_rate)
    n = int(round(duration * dst_rate))
    src_t = np.linspace(0.0, duration, len(audio), endpoint=False)
    dst_t = np.linspace(0.0, duration, n, endpoint=False)
    return np.interp(dst_t, src_t, audio).astype(np.float32)


def recv_exact(conn, n):
    """阻塞读满 n 字节；对端关闭返回 None。"""
    buf = b""
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf


class AsrService:
    def __init__(self, asr, socket_path, idle_exit=30.0, oom_score_adj=500):
        self.asr = asr
        self.socket_path = socket_path
        self.idle_exit = float(idle_exit)
        self.oom_score_adj = oom_score_adj
        self.lock = threading.Lock()
        self.client_count = 0
        self.last_activity = time.time()
        self.server = None

    def _set_oom(self):
        if self.oom_score_adj is None:
            return
        try:
            with open("/proc/%d/oom_score_adj" % os.getpid(), "w") as f:
                f.write(str(self.oom_score_adj))
        except OSError:
            pass

    def _handle(self, conn):
        try:
            while True:
                head = recv_exact(conn, 6)
                if head is None:
                    break
                if head[:2] != MAGIC:
                    log("bad magic from client, closing")
                    break
                n = struct.unpack("<I", head[2:])[0]
                if n <= 0 or n > MAX_PAYLOAD:
                    log("bad payload size", n)
                    break
                payload = recv_exact(conn, n)
                if payload is None:
                    break
                self.last_activity = time.time()
                audio = np.frombuffer(payload, dtype="<f4").astype(np.float32)
                t0 = time.time()
                text = ""
                try:
                    with self.lock:
                        text = self.asr.infer(audio)
                    status = STATUS_OK if text else STATUS_EMPTY
                    data = text.encode("utf-8")
                except Exception as e:  # noqa: BLE001
                    status = STATUS_ERROR
                    data = ("asr error: %s" % e).encode("utf-8")
                ms = (time.time() - t0) * 1000.0
                log("infer %.2fs audio -> %d chars, %.0fms" % (
                    len(audio) / 16000.0, len(text), ms))
                conn.sendall(struct.pack("<II", status, len(data)) + data)
        except OSError as e:
            log("client error", e)
        finally:
            self.client_count -= 1
            try:
                conn.close()
            except OSError:
                pass

    def serve(self):
        self._set_oom()
        try:
            if os.path.exists(self.socket_path):
                os.unlink(self.socket_path)
            srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            srv.bind(self.socket_path)
            srv.listen(8)
            srv.settimeout(0.5)
            self.server = srv
        except OSError as e:
            log("bind failed", self.socket_path, e)
            return
        log("ready on", self.socket_path, "pid", os.getpid())

        try:
            while True:
                try:
                    conn, _ = self.server.accept()
                except socket.timeout:
                    if (self.client_count == 0 and self.idle_exit > 0 and
                            time.time() - self.last_activity > self.idle_exit):
                        log("idle %.0fs with no clients, exiting" %
                            self.idle_exit)
                        break
                    continue
                except OSError:
                    break
                self.client_count += 1
                self.last_activity = time.time()
                threading.Thread(target=self._handle, args=(conn,),
                                 daemon=True).start()
        finally:
            try:
                self.server.close()
            except OSError:
                pass
            try:
                os.unlink(self.socket_path)
            except OSError:
                pass
            log("stopped")


def lock_instance(lock_path):
    """flock 单实例；返回需保持打开的文件对象，抢不到锁返回 None。"""
    try:
        f = open(lock_path, "w")
    except OSError:
        return None
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        return None
    return f


def socket_alive(path, timeout=0.3):
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(timeout)
        s.connect(path)
        s.close()
        return True
    except OSError:
        return False


def run_wav(args, cfg):
    import soundfile as sf
    asr = make_asr(cfg, args.language)
    audio, rate = sf.read(args.wav, dtype="float32", always_2d=False)
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    audio = resample_linear(audio.astype(np.float32), rate)
    text = asr.infer(audio)
    print("ASR:", text, flush=True)
    asr.close()
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=os.path.join(DIR, "config.json"))
    ap.add_argument("--socket", default="/tmp/asr_server.sock")
    ap.add_argument("--language", default="")
    ap.add_argument("--idle-exit", type=float, default=30.0,
                    help="无客户端空闲多少秒后退出（0=不退出）")
    ap.add_argument("--oom-score-adj", type=int, default=500)
    ap.add_argument("--wav", default="", help="离线识别单个 wav 后退出")
    args = ap.parse_args()

    cfg = load_config(args.config)
    if args.wav:
        return run_wav(args, cfg)

    lock_path = args.socket + ".lock"
    lock_file = lock_instance(lock_path)
    if lock_file is None:
        log("another instance is already running")
        return 0
    if socket_alive(args.socket):
        log("socket already served:", args.socket)
        return 0

    asr = make_asr(cfg, args.language)  # 先加载，保证"能连上=已就绪"
    AsrService(asr, args.socket, idle_exit=args.idle_exit,
               oom_score_adj=args.oom_score_adj).serve()
    try:
        asr.close()
    except Exception:  # noqa: BLE001
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
