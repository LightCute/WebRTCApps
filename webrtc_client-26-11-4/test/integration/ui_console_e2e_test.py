#!/usr/bin/env python3
"""qt_console UI 端到端测试。

信令 + 两个本地 daemon + qt_console 脚本驱动：
自动连接/注册、call/leave、video_on、audio_on、文本通道、截图、attach 不重注册。
"""
import os
import sys

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)
from common import paths  # noqa: E402

import json
import os
import socket
import subprocess
import sys
import time


ENGINE = paths.ENGINE
SERVER = paths.SIGNAL_BIN
UI = paths.UI_CONSOLE

PORT = 9891
PORT_DEAD = 9899
SOCK_A = "/tmp/wc_ui_e2e_a.sock"
SOCK_B = "/tmp/wc_ui_e2e_b.sock"
SOCK_C = "/tmp/wc_ui_e2e_c.sock"
ENV_FILE = "/tmp/wc_ui_e2e.env"
OUT_DIR = "/tmp/qt_console_e2e"


class Client:
    def __init__(self, sock_path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(sock_path)
        self.sock.settimeout(0.1)
        self.buf = b""
        self.pending = []
        self.next_id = 1

    def send(self, cmd):
        self.send_raw(cmd)

    def send_raw(self, line):
        self.sock.sendall((line + "\n").encode())

    def send_json(self, cmd, params=None):
        rid = self.next_id
        self.next_id += 1
        obj = {"id": rid, "cmd": cmd}
        if params is not None:
            obj["params"] = params
        self.send_raw(json.dumps(obj))
        return rid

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

    def wait_result(self, rid, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            for i, obj in enumerate(self.pending):
                if obj.get("event") == "command.result" and obj.get("id") == rid:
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

    def request(self, cmd, params=None, timeout=10.0):
        return self.wait_result(self.send_json(cmd, params), timeout)

    def drain(self):
        while True:
            self._read()
            line = self.next_line()
            if line is None:
                break
        self.pending.clear()

    def clear(self):
        self.drain()

    def collect_events(self, timeout=1.0):
        events = list(self.pending)
        self.pending.clear()
        deadline = time.time() + timeout
        while time.time() < deadline:
            line = self.next_line()
            if line is None:
                time.sleep(0.01)
                continue
            try:
                events.append(json.loads(line))
            except ValueError:
                pass
        return events

    def close(self):
        self.sock.close()


class Checker:
    def __init__(self, name):
        self.name = name
        self.passed = 0
        self.failed = []

    def check(self, name, cond, detail=""):
        if cond:
            self.passed += 1
            print(f"PASS [{self.name}] {name}", flush=True)
        else:
            self.failed.append(name)
            print(f"FAIL [{self.name}] {name} {detail}", flush=True)

    def ok(self, client, cmd, params=None, event=None, field=None, value=None,
           timeout=10.0):
        res = client.request(cmd, params, timeout)
        good = res is not None and res.get("ok") is True
        ev = None
        if event is not None:
            ev = client.poll_event(event, field, value, timeout)
        self.check(f"{cmd} ok", good and (event is None or ev is not None),
                   f"res={res} ev={ev}")
        return ev

    def err(self, client, cmd, params, code, timeout=8.0):
        res = client.request(cmd, params, timeout)
        self.check(f"{cmd} -> {code}",
                   res is not None and res.get("ok") is False and
                   res.get("code") == code, f"res={res}")
        return res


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
    for path in (SOCK_A, SOCK_B, SOCK_C):
        if os.path.exists(path):
            os.unlink(path)


def wait_connected(x, y, timeout=20.0):
    deadline = time.time() + timeout
    got_x = got_y = False
    while time.time() < deadline:
        if not got_x:
            got_x = x.poll_event("peer_connection.state", "state", "connected",
                                 timeout=0.3) is not None
        if not got_y:
            got_y = y.poll_event("peer_connection.state", "state", "connected",
                                 timeout=0.3) is not None
        if got_x and got_y:
            return True
    return False


def wait_dc(x, timeout=12.0):
    return x.poll_event("data_channel.state", "state", "open",
                        timeout=timeout) is not None


def wait_roster(client, name, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        ev = client.poll_event("signal_client.roster", timeout=0.5)
        if ev is not None and any(p.get("name") == name
                                  for p in ev.get("peers", [])):
            return ev
    return None


def peer_id_of(client, name):
    ev = wait_roster(client, name)
    if ev is None:
        return 0
    for peer in ev.get("peers", []):
        if peer.get("name") == name:
            return int(peer.get("id", 0))
    return 0


# ===================== Part 1：UI E2E =====================

def ui_phase(a, b):
    script_path = os.path.join(OUT_DIR, "console.script")
    shot_path = os.path.join(OUT_DIR, "console.png")
    # b 先注册，UI 的呼叫目标需要它的 id。
    b.send("register robot02 127.0.0.1 %d" % PORT)
    ev = b.poll_event("signal_client.signed_in", timeout=8.0)
    if ev is None or ev.get("id", 0) <= 0:
        fail("daemon B 注册失败")
    b_id = ev["id"]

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
        "click diagCollectStats",
        "wait 800",
        "click diagVideoStatsToggle",
        "click diagAudioStatsToggle",
        "wait 2500",
        "screenshot %s" % shot_path,
        "click diagVideoStatsToggle",
        "click diagAudioStatsToggle",
        "wait 1200",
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
         "--tab", "3", "--diag-page", "1",
         "--script", script_path,
         "--exit-after-ms", "25000"],
        env=env, timeout=40)
    if proc.returncode != 0:
        fail("qt_console 退出码 %d" % proc.returncode)
    if not os.path.exists(shot_path) or os.path.getsize(shot_path) == 0:
        fail("UI 截图缺失: " + shot_path)

    events = a.collect_events(1.0)

    def count(name):
        return sum(1 for e in events if e.get("event") == name)

    if count("stats") < 1:
        fail("未收到一次性 stats 快照")
    if count("video_stats") < 1:
        fail("未收到周期 video_stats")
    if count("audio_stats") < 1:
        fail("未收到周期 audio_stats")
    if not any(e.get("event") == "peer_connection.state" and
               e.get("state") == "connected" for e in events):
        fail("daemon A 未连通")
    if count("video.state") < 1:
        fail("daemon A 未收到 video_on")
    if count("audio.state") < 1:
        fail("daemon A 未收到 audio_on")
    if count("signal_client.call_ended") < 1:
        fail("daemon A 未收到 call_ended")

    # attach 到已登录 daemon：不得重注册，且能拉到 roster。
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
    roster = a.poll_event("signal_client.roster", timeout=3.0)
    if roster is None or not any(p.get("name") == "robot02"
                                 for p in roster.get("peers", [])):
        fail("attach 水合未拉取 roster")
    print("PASS [ui] UI E2E", flush=True)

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
        a = connect_retry(SOCK_A)
        b = connect_retry(SOCK_B)
        clients = [a, b]

        ui_phase(a, b)
        print("PASS: ui_console_e2e_test", flush=True)
    finally:
        for client in clients:
            client.close()
        for eng in engines:
            if eng.poll() is None:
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
