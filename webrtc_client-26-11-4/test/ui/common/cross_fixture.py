"""PC ↔ 板卡 跨机控件测试 fixture（云信令 + relay/srflx）。

PC 端 daemon 用常见 harness.Daemon（UI 挂它），对端是板卡 daemon，
通过 perf/common/remote.RemoteDaemon 启动/驱动。API 与本地 Cluster 对齐：
- daemon("a") -> PC daemon；daemon("b") -> 板卡 RemoteDaemon
- register(d, name) / server_arg() / restart("a") / stop()
"""

import os
import subprocess
import sys
import tempfile
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from common import harness, paths  # noqa: E402
from perf.common import remote  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888


def env_text(transport):
    return (
        "WEBRTC_SERVER=%s\nWEBRTC_SERVER_PORT=%d\n"
        "WEBRTC_STUN=stun:stun.l.google.com:19302\n"
        "WEBRTC_TURN_SERVER=turn:%s:3478\n"
        "WEBRTC_TURN_USER=test\nWEBRTC_TURN_PASSWORD=123\n"
        "ICE_TRANSPORTS=%s\n"
        "WEBRTC_MIN_PORT=49152\nWEBRTC_MAX_PORT=65535\n"
        % (SERVER, PORT, SERVER, transport))


class CrossCluster:
    def __init__(self, port, transport="relay"):
        self.transport = transport
        self.env_file = "/tmp/wc_ui_cross_pc_%d.env" % port
        with open(self.env_file, "w") as f:
            f.write(env_text(transport))
        harness.BIN = paths.ENGINE
        harness.ENV = self.env_file
        harness.SERVER = SERVER
        harness.PORT = PORT
        harness.LOG_DIR = "/tmp/wc_ui_cross_pc_logs"
        os.makedirs(harness.LOG_DIR, exist_ok=True)
        self.port = port
        self.ssh = remote.Ssh()
        self.pc = {}
        self.socks = {}
        remote.BOARD_BIN = os.environ.get(
            "WC_BOARD_BIN", "/home/elf/wc_app/webrtc_engine_main")
        self.board = None

    def start(self):
        board_env = "/tmp/wc_ui_cross_board.env"
        tmp = tempfile.NamedTemporaryFile(
            mode="w", suffix=".env", delete=False)
        tmp.write(env_text(self.transport))
        tmp.close()
        self.ssh.put(tmp.name, board_env)
        os.unlink(tmp.name)
        self.ssh.check("chmod 644 %s" % board_env)
        sock = "/tmp/wc_ui_cross_board.sock"
        self.ssh.run("pkill -f -- '--socket_path=%s' || true" % sock)
        self.board = remote.RemoteDaemon(
            "ui_board", sock, board_env, ssh=self.ssh,
            extra_env={
                "WEBRTC_CAPTURE_BACKEND": os.environ.get("WC_CAPTURE", "gst"),
                "WEBRTC_GST_HELPER": os.environ.get(
                    "WC_BOARD_HELPER", "/home/elf/wc_app/mjpeg_gst_helper"),
                "WEBRTC_GST_DMABUF": os.environ.get("WC_GST_DMABUF", "1"),
                "WEBRTC_REMOTE_DMABUF": os.environ.get(
                    "WC_REMOTE_DMABUF", "1"),
                "WEBRTC_VIDEO_CODEC": os.environ.get(
                    "WC_VIDEO_CODEC", "auto"),
                "WEBRTC_PREFER_CODEC": os.environ.get(
                    "WC_PREFER_CODEC", ""),
                "WEBRTC_HELPER_DIAG": os.environ.get(
                    "WC_HELPER_DIAG", "0"),
            })
        for key, value in os.environ.items():
            if key.startswith("WEBRTC_MPP_") or key == "WEBRTC_GST_SOURCE_FILE":
                self.board.extra_env[key] = value
        self.board.start()
        return self

    def daemon(self, name):
        if name == "b":
            return self.board
        sock = "/tmp/wc_ui_cross_%d_%s.sock" % (self.port, name)
        self.socks[name] = sock
        d = harness.Daemon(name, sock)
        d.start()
        d.connect()
        self.pc[name] = d
        return d

    def register(self, daemon, name):
        daemon.send("register %s" % name)
        return daemon.wait("signal_client.signed_in", timeout=15)

    def server_arg(self):
        return ""

    def restart(self, name):
        old = self.pc.get(name)
        if old and old.proc:
            old.proc.terminate()
            try:
                old.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                old.proc.kill()
        sock = self.socks[name]
        try:
            os.unlink(sock)
        except OSError:
            pass
        time.sleep(1.0)
        d = harness.Daemon(name, sock)
        d.start()
        d.connect()
        self.pc[name] = d
        return d

    def stop(self):
        for d in self.pc.values():
            if d.proc and d.proc.poll() is None:
                d.proc.terminate()
        if self.board is not None:
            self.board.stop()
        for d in self.pc.values():
            if d.proc:
                try:
                    d.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    d.proc.kill()
        for sock in self.socks.values():
            try:
                os.unlink(sock)
            except OSError:
                pass
        try:
            os.unlink(self.env_file)
        except OSError:
            pass
