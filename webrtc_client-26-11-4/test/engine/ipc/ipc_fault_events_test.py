#!/usr/bin/env python3
"""失败事件覆盖测试（测试专用 __test_fault 注入）。

覆盖 engine.error 的 6 个 code 中未由 validation 覆盖的 3 个，以及
video/audio/device/speaker/ice/reconnect 的失败事件。只验证协议事件形状，
不改变真实状态。
"""

import json
import os
import socket
import subprocess
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

from common import paths  # noqa: E402

SOCK = "/tmp/wc_fault_events.sock"
LOG_DIR = "/tmp/wc_fault_logs"

CASES = [
    ("peer_connection_factory_failed", "engine.error", "code",
     "peer_connection_factory_failed"),
    ("sdp_create_failed", "engine.error", "code", "sdp_create_failed"),
    ("set_local_desc_failed", "engine.error", "code", "set_local_desc_failed"),
    ("video_switched_failed", "video_switched", "result", "failed"),
    ("audio_switched_failed", "audio_switched", "result", "failed"),
    ("video_profile_failed", "video_profile", "result", "failed"),
    ("audio_device_failed", "audio_device", "result", "failed"),
    ("speaker_state_failed", "speaker_state", "result", "failed"),
    ("ice_switched_failed", "ice_switched", "result", "failed"),
    ("reconnected_failed", "reconnected", "result", "failed"),
]


class Client:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(path)
        self.sock.settimeout(0.1)
        self.buf = b""

    def send(self, line):
        self.sock.sendall((line + "\n").encode())

    def wait_event(self, event, field=None, value=None, timeout=5.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            while b"\n" not in self.buf:
                try:
                    data = self.sock.recv(65536)
                except socket.timeout:
                    break
                if not data:
                    return None
                self.buf += data
            if b"\n" not in self.buf:
                time.sleep(0.05)
                continue
            line, self.buf = self.buf.split(b"\n", 1)
            try:
                obj = json.loads(line)
            except ValueError:
                continue
            if obj.get("event") != event:
                continue
            if field is not None and obj.get(field) != value:
                continue
            return obj
        return None

    def close(self):
        self.sock.close()


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def main():
    for p in (SOCK,):
        if os.path.exists(p):
            os.unlink(p)
    os.makedirs(LOG_DIR, exist_ok=True)
    eng = subprocess.Popen(
        [paths.ENGINE, f"--socket_path={SOCK}", f"--log_dir={LOG_DIR}"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    c = None
    try:
        for _ in range(60):
            if os.path.exists(SOCK):
                break
            time.sleep(0.1)
        c = Client(SOCK)
        if c.wait_event("ipc.connected", timeout=5) is None:
            fail("未收到 ipc.connected")

        for code, event, field, value in CASES:
            c.send(f"__test_fault {code}")
            ev = c.wait_event(event, field, value, timeout=5)
            if ev is None:
                fail(f"{code}: 未收到 {event}.{field}={value}")
            print(f"PASS {code} -> {event}.{field}={value}")

        print("ipc fault events ok")
    finally:
        if c is not None:
            c.close()
        eng.terminate()
        try:
            eng.wait(timeout=5)
        except subprocess.TimeoutExpired:
            eng.kill()


if __name__ == "__main__":
    main()
