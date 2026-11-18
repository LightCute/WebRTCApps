"""共享测试脚手架：daemon 进程封装 + 常用断言/等待工具。

各测试可在 import 后覆盖模块级 BIN/ENV/SERVER/PORT/LOG_DIR，
Daemon.start() 在启动时读取这些变量。
"""

import json
import os
import socket
import subprocess
import sys
import threading
import time

from common import paths

BIN = paths.ENGINE
ENV = paths.ENV_FILE
SERVER = "120.79.210.6"
PORT = 8888
LOG_DIR = "/tmp/wc_audiocfg_logs"


class Daemon:
    def __init__(self, role, sock):
        self.role = role
        self.sock = sock
        self.proc = None
        self.buf = []
        self.cv = threading.Condition()

    def start(self):
        try:
            os.unlink(self.sock)
        except OSError:
            pass
        self.proc = subprocess.Popen(
            [BIN, f"--socket_path={self.sock}", f"--env_file={ENV}",
             f"--log_dir={LOG_DIR}"],
            stdout=subprocess.DEVNULL,
            stderr=open(f"/tmp/wc_audiocfg_stderr_{self.role}.log", "w"))

    def connect(self):
        for _ in range(40):
            if os.path.exists(self.sock):
                break
            time.sleep(0.25)
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(self.sock)
        f = s.makefile("rw", buffering=1)
        self.wfile = f
        threading.Thread(target=self._read, args=(f,), daemon=True).start()

    def _read(self, f):
        try:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                try:
                    ev = json.loads(line)
                except json.JSONDecodeError:
                    continue
                with self.cv:
                    self.buf.append(ev)
                    self.cv.notify_all()
        except (ValueError, OSError):
            pass

    def send(self, line):
        self.wfile.write(line + "\n")
        self.wfile.flush()

    def wait(self, event, pred=None, timeout=5.0):
        deadline = time.time() + timeout
        with self.cv:
            while True:
                for i, ev in enumerate(self.buf):
                    if ev.get("event") == event and (pred is None or pred(ev)):
                        del self.buf[i]
                        return ev
                remaining = deadline - time.time()
                if remaining <= 0:
                    return None
                self.cv.wait(remaining)

    def drain(self):
        with self.cv:
            self.buf.clear()

    def events(self):
        with self.cv:
            return list(self.buf)


def fail(msg):
    print(f"FAIL: {msg}")
    sys.exit(1)


def drop_event(d, name):
    """丢弃缓冲区里旧的同类事件，避免读到上一次操作的回显。"""
    while d.wait(name, timeout=0.01) is not None:
        pass


def get_config(d, timeout=5):
    drop_event(d, "audio_config")
    d.send("get_audio_config")
    ev = d.wait("audio_config", timeout=timeout)
    if ev is None:
        fail(f"{d.role}: get_audio_config 无响应")
    return ev


def set_config(d, key, value, timeout=5):
    drop_event(d, "audio_config")
    d.send(f"set_audio_config {key} {value}")
    return d.wait("audio_config", timeout=timeout)


def audio_streams(d):
    d.send("get_stats")
    st = d.wait("stats", timeout=5)
    if st is None:
        return []
    return [s for s in st.get("inbound_rtp", []) if s.get("kind") == "audio"]


def wait_audio_growing(d, timeout, gap=1.5, min_delta=5):
    deadline = time.time() + timeout
    while time.time() < deadline:
        before = {s["ssrc"]: s["packets_received"] for s in audio_streams(d)}
        time.sleep(gap)
        for s in audio_streams(d):
            prev = before.get(s["ssrc"])
            if prev is not None and s["packets_received"] - prev > min_delta:
                return s
    return None
