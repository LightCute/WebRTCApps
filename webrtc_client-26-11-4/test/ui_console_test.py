#!/usr/bin/env python3
"""qt_console 端到端测试：信令 + 两个本地 daemon + UI 脚本驱动。

覆盖：UI 自动连接/注册、call/leave、video_on、audio_on、
文本通道命令、截图，以及 daemon 侧事件断言。
"""
import json
import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.normpath(
    os.path.join(HERE, "../../../out/webrtc_client_x64/webrtc_engine_main"))
SERVER = os.path.normpath(
    os.path.join(HERE, "../../signal_server_26_11_3/build/signaling_server"))
UI = os.path.normpath(os.path.join(HERE, "../../ui/qt_console/build/qt_console"))

PORT = 9891
SOCK_A = "/tmp/wc_ui_e2e_a.sock"
SOCK_B = "/tmp/wc_ui_e2e_b.sock"
ENV_FILE = "/tmp/wc_ui_e2e.env"
OUT_DIR = "/tmp/qt_console_e2e"


class Client:
    def __init__(self, sock_path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(sock_path)
        self.sock.settimeout(0.1)
        self.buf = b""
        self.pending = []

    def send(self, cmd):
        self.sock.sendall((cmd + "\n").encode())

    def _read(self):
        try:
            data = self.sock.recv(65536)
            if data:
                self.buf += data
                return True
        except socket.timeout:
            pass
        return False

    def next_line(self):
        while b"\n" not in self.buf:
            if not self._read():
                return None
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode(errors="replace")

    def poll_event(self, event, field=None, value=None, timeout=8.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            for i, obj in enumerate(self.pending):
                if obj.get("event") != event:
                    continue
                if field is not None and obj.get(field) != value:
                    continue
                del self.pending[i]
                return obj
            line = self.next_line()
            if line is None:
                time.sleep(0.01)
                continue
            try:
                obj = json.loads(line)
            except ValueError:
                continue
            self.pending.append(obj)
        return None

    def drain(self):
        while True:
            self._read()
            line = self.next_line()
            if line is None:
                break
        self.pending.clear()

    def close(self):
        self.sock.close()


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def connect_retry(sock_path, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            return Client(sock_path)
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(0.2)
    raise RuntimeError("engine not ready: " + sock_path)


def wait_for_port(port, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(0.5)
        ok = s.connect_ex(("127.0.0.1", port)) == 0
        s.close()
        if ok:
            return
        time.sleep(0.2)
    raise RuntimeError("port not listening: " + str(port))


def cleanup():
    for path in (SOCK_A, SOCK_B):
        if os.path.exists(path):
            os.unlink(path)


def main():
    cleanup()
    os.makedirs(OUT_DIR, exist_ok=True)
    with open(ENV_FILE, "w") as f:
        f.write("ICE_TRANSPORTS=host\n")

    srv = subprocess.Popen(
        [SERVER, "--port", str(PORT), "--ping_interval", "2"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for_port(PORT)
    engines = []
    clients = []
    try:
        for sock, log in ((SOCK_A, "/tmp/wc_ui_logs_a"),
                          (SOCK_B, "/tmp/wc_ui_logs_b")):
            engines.append(subprocess.Popen(
                [ENGINE, "--socket_path", sock, "--log_dir", log,
                 "--env_file", ENV_FILE],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        clients.append(connect_retry(SOCK_A))
        clients.append(connect_retry(SOCK_B))
        a, b = clients

        b.send("register robot02 127.0.0.1 %d" % PORT)
        ev = b.poll_event("signal_client.signed_in", timeout=8.0)
        if ev is None or ev.get("id", 0) <= 0:
            fail("daemon B 注册失败")
        b_id = ev["id"]

        script_path = os.path.join(OUT_DIR, "console.script")
        shot_path = os.path.join(OUT_DIR, "console.png")
        script = "\n".join([
            "wait 900",
            "cmd get_roster",
            "wait 500",
            "cmd call %d" % b_id,
            "wait 2000",
            "expect state.call.inCall == true",
            "cmd set_video_device synthetic",
            "wait 300",
            "cmd video_on",
            "wait 800",
            "expect state.video.enabled == true",
            "cmd audio_on",
            "wait 500",
            "cmdtext get_video_status",
            "wait 300",
            "screenshot %s" % shot_path,
            "cmd leave",
            "wait 600",
            "exit 0",
            "",
        ])
        with open(script_path, "w") as f:
            f.write(script)

        env = os.environ.copy()
        env["QT_QPA_PLATFORM"] = "offscreen"
        proc = subprocess.run(
            [UI, "--socket", SOCK_A,
             "--server", "127.0.0.1:%d" % PORT,
             "--name", "robot01",
             "--auto-connect", "--auto-register",
             "--script", script_path,
             "--exit-after-ms", "25000"],
            env=env, timeout=40)
        if proc.returncode != 0:
            fail("qt_console 退出码 %d" % proc.returncode)

        if not os.path.exists(shot_path) or os.path.getsize(shot_path) == 0:
            fail("UI 截图缺失: " + shot_path)

        if a.poll_event("peer_connection.state", "state", "connected",
                        timeout=8.0) is None:
            fail("daemon A 未连通")
        if a.poll_event("video.state", "enabled", True, timeout=5.0) is None:
            fail("daemon A 未收到 video_on")
        if a.poll_event("audio.state", "enabled", True, timeout=5.0) is None:
            fail("daemon A 未收到 audio_on")
        if a.poll_event("signal_client.call_ended", timeout=8.0) is None:
            fail("daemon A 未收到 call_ended")

        # daemon A 仍保持 robot01 登录。再启动一个 --auto-register 的 UI：
        # 它必须先水合、发现已登录，不能重注册（否则会挂断正在进行的通话）。
        a.drain()
        script2 = os.path.join(OUT_DIR, "attach.script")
        with open(script2, "w") as f:
            f.write("wait 900\nexit 0\n")
        proc2 = subprocess.run(
            [UI, "--socket", SOCK_A,
             "--server", "127.0.0.1:%d" % PORT,
             "--name", "probe",
             "--auto-connect", "--auto-register",
             "--script", script2,
             "--exit-after-ms", "12000"],
            env=env, timeout=20)
        if proc2.returncode != 0:
            fail("第二个 UI 退出码 %d" % proc2.returncode)
        if a.poll_event("signal_client.disconnected", timeout=1.5) is not None:
            fail("--auto-register 重注册了已登录 daemon")
        if a.poll_event("signal_client.signed_in", timeout=1.0) is not None:
            fail("--auto-register 触发了新的 signed_in")

        print("PASS: ui_console_test")
    finally:
        for c in clients:
            c.close()
        for eng in engines:
            eng.terminate()
        srv.terminate()
        for eng in engines:
            try:
                eng.wait(timeout=5)
            except subprocess.TimeoutExpired:
                eng.kill()
        try:
            srv.wait(timeout=5)
        except subprocess.TimeoutExpired:
            srv.kill()
        cleanup()


if __name__ == "__main__":
    main()
