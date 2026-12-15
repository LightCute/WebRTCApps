#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""共享 ASR 服务客户端：按需拉起 asr_server.py，发 PCM 段收识别文本。

用法：
  from asr.asr_client import AsrClient, AsrError
  asr = AsrClient("/tmp/asr_server.sock")
  text = asr.infer(audio_float32)   # 16k mono，float32 [-1,1]
  asr.close()                        # 只断连接，不杀服务（空闲后服务自退）
"""

import os
import socket
import struct
import subprocess
import sys
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)  # voice_assistant/
MAGIC = b"A1"


class AsrError(RuntimeError):
    pass


class AsrClient:
    def __init__(self, socket_path="/tmp/asr_server.sock", config=None,
                 python=None, autostart=True, timeout=60.0,
                 start_timeout=30.0, log_path="/tmp/asr_server.log",
                 extra_args=None):
        self.socket_path = socket_path
        self.config = config
        self.python = python or sys.executable
        self.autostart = autostart
        self.timeout = float(timeout)
        self.start_timeout = float(start_timeout)
        self.log_path = log_path
        self.extra_args = list(extra_args or [])
        self.sock = None
        self.spawned = False

    # ------------------------------------------------------------- connect
    def _connect(self, timeout=2.0):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(timeout)
        s.connect(self.socket_path)
        s.settimeout(self.timeout)
        return s

    def _spawn(self):
        script = os.path.join(ROOT, "asr_server.py")
        cmd = [self.python, script, "--socket", self.socket_path]
        if self.config:
            cmd += ["--config", self.config]
        cmd += self.extra_args
        try:
            with open(self.log_path, "ab") as logf:
                subprocess.Popen(cmd, stdin=subprocess.DEVNULL,
                                 stdout=logf, stderr=logf,
                                 start_new_session=True)
            self.spawned = True
        except OSError as e:
            raise AsrError("cannot spawn asr server: %s" % e)

    def ensure(self):
        if self.sock is not None:
            return
        try:
            self.sock = self._connect()
            return
        except OSError:
            self.sock = None
        if not self.autostart:
            raise AsrError("asr server not reachable: %s" % self.socket_path)
        self._spawn()
        deadline = time.time() + self.start_timeout
        while time.time() < deadline:
            try:
                self.sock = self._connect()
                return
            except OSError:
                time.sleep(0.2)
        raise AsrError("asr server did not start: %s (see %s)" % (
            self.socket_path, self.log_path))

    # ------------------------------------------------------------- io
    def _recv_exact(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise AsrError("asr server closed connection")
            buf += chunk
        return buf

    def _infer_once(self, payload):
        self.ensure()
        try:
            self.sock.sendall(MAGIC + struct.pack("<I", len(payload)) +
                              payload)
            head = self._recv_exact(8)
            status, n = struct.unpack("<II", head)
            data = self._recv_exact(n) if n else b""
            text = data.decode("utf-8", "replace")
        except OSError as e:
            raise AsrError("asr io error: %s" % e)
        if status == 2:
            raise AsrError(text or "asr server error")
        return text if status == 0 else ""

    def infer(self, audio):
        """audio: 16k mono float32 [-1,1]；返回识别文本（无语音时为空串）。"""
        audio = np.asarray(audio, dtype=np.float32).reshape(-1)
        if audio.size == 0:
            return ""
        payload = audio.astype("<f4", copy=False).tobytes()
        try:
            return self._infer_once(payload)
        except AsrError:
            # 服务可能刚被杀/重启：断开重连后重试一次（会自动重新拉起）。
            self.close()
            return self._infer_once(payload)

    def close(self):
        if self.sock is not None:
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None


def probe(socket_path="/tmp/asr_server.sock", timeout=0.3):
    """服务是否在监听。"""
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(timeout)
        s.connect(socket_path)
        s.close()
        return True
    except OSError:
        return False
