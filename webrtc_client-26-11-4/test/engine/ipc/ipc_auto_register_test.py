#!/usr/bin/env python3
"""启动自动注册信令（阶段 A）测试。

覆盖：
- 启动即自动连接并注册（无需任何 IPC 命令），peer_connection_status 可见；
- roster 中能看到自己的设备名；
- 重复查询状态不会触发重注册（id 不变、无 disconnected 事件）；
- 服务器不可达时每 5s 重试，服务器起来后自动注册成功；
- daemon 重启后同一名字可再次注册；
- 手动 signal_disconnect 后不再自动重连，手动 register 可恢复；
- 只开 AUTO_REGISTER 不给名字时不注册。
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

from common import paths  # noqa: E402

SERVER = paths.SIGNAL_BIN
ENGINE = paths.ENGINE
PORT = 9897
PORT_DOWN = 9898
TMP = tempfile.mkdtemp(prefix="wt_autoreg_")


class Client:
    def __init__(self, sock_path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(sock_path)
        self.sock.settimeout(0.1)
        self.buf = b""

    def send(self, cmd):
        self.sock.sendall((cmd + "\n").encode())

    def _read(self):
        try:
            data = self.sock.recv(4096)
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

    def drain(self, timeout=0.5):
        """收集 timeout 内的所有事件，返回列表。"""
        events = []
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


def fail(msg):
    print(f"FAIL: {msg}")
    sys.exit(1)


def write_env(path, server="127.0.0.1", port=PORT, name="auto_a",
              auto="1"):
    lines = [
        f"WEBRTC_SERVER={server}",
        f"WEBRTC_SERVER_PORT={port}",
        f"WEBRTC_AUTO_REGISTER={auto}",
    ]
    if name:
        lines.append(f"WEBRTC_REGISTER_NAME={name}")
    lines.append("WEBRTC_REGISTER_RETRY_MS=5000")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def start_server(port):
    return subprocess.Popen(
        [SERVER, "--port", str(port), "--ping_interval", "2"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def start_engine(tag, env_path):
    sock = os.path.join(TMP, f"{tag}.sock")
    log_dir = os.path.join(TMP, f"logs_{tag}")
    proc = subprocess.Popen(
        [ENGINE, "--socket_path", sock, "--env_file", env_path,
         "--auto_register", "--log_dir", log_dir],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    deadline = time.time() + 8
    while time.time() < deadline and not os.path.exists(sock):
        time.sleep(0.05)
    if not os.path.exists(sock):
        fail(f"{tag}: engine socket 未就绪")
    return proc, sock, log_dir


def stop_engine(proc):
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except Exception:
        proc.kill()


def status(client):
    """发 peer_connection_status 并返回其事件。"""
    client.send("peer_connection_status")
    deadline = time.time() + 2.0
    while time.time() < deadline:
        line = client.next_line()
        if line is None:
            time.sleep(0.01)
            continue
        try:
            obj = json.loads(line)
        except ValueError:
            continue
        if obj.get("event") == "peer_connection_status":
            return obj
    return None


def wait_signed_in(client, name=None, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        st = status(client)
        if st and st.get("signed_in") and (name is None or st.get("name") == name):
            return st
        time.sleep(0.3)
    return None


def wait_roster(client, name, timeout=4.0):
    client.send("get_roster")
    deadline = time.time() + timeout
    while time.time() < deadline:
        line = client.next_line()
        if line is None:
            time.sleep(0.01)
            continue
        try:
            obj = json.loads(line)
        except ValueError:
            continue
        if obj.get("event") != "signal_client.roster":
            continue
        for peer in obj.get("peers", []):
            if peer.get("name") == name:
                return obj
    return None


def test_auto_register_on_start(server_alive):
    env = os.path.join(TMP, "a.env")
    write_env(env, name="auto_a")
    proc, sock, _ = start_engine("a", env)
    try:
        client = Client(sock)
        st = wait_signed_in(client, "auto_a", timeout=10)
        if st is None:
            fail("启动后未自动注册（signed_in）")
        if st.get("my_id", 0) <= 0:
            fail(f"my_id 异常: {st}")
        if wait_roster(client, "auto_a", timeout=4) is None:
            fail("roster 中没有自己的设备名")
        client.close()
    finally:
        stop_engine(proc)
    return True


def test_no_duplicate_register(server_alive):
    env = os.path.join(TMP, "b.env")
    write_env(env, name="auto_b")
    proc, sock, _ = start_engine("b", env)
    try:
        client = Client(sock)
        st = wait_signed_in(client, "auto_b", timeout=10)
        if st is None:
            fail("b: 启动后未自动注册")
        first_id = st["my_id"]
        # 连续查询状态，观察是否出现重注册 / 断线
        events = []
        for _ in range(6):
            client.send("peer_connection_status")
            events += client.drain(timeout=0.5)
        for ev in events:
            if ev.get("event") == "signal_client.disconnected":
                fail("重复查询状态触发了信令断线")
            if ev.get("event") == "signal_client.signed_in":
                fail("重复查询状态触发了重注册（signed_in 事件）")
        st = status(client)
        if st is None or st.get("my_id") != first_id:
            fail(f"id 变化: 期望 {first_id}, 实得 {st}")
        client.close()
    finally:
        stop_engine(proc)
    return True


def test_retry_until_server_up(server_alive):
    env = os.path.join(TMP, "c.env")
    write_env(env, port=PORT_DOWN, name="auto_c")
    proc, sock, log_dir = start_engine("c", env)
    srv = None
    try:
        client = Client(sock)
        # 服务器未起：确认没有误判为已注册
        if wait_signed_in(client, "auto_c", timeout=6) is not None:
            fail("服务器未起却显示已注册")
        # 日志中应出现多次重试
        log_files = [f for f in os.listdir(log_dir) if f.endswith(".log")] \
            if os.path.isdir(log_dir) else []
        attempts = 0
        for f in log_files:
            with open(os.path.join(log_dir, f), errors="replace") as fh:
                attempts += fh.read().count("auto_register: connecting")
        if attempts < 2:
            fail(f"5s 重试次数不足: {attempts}")
        # 服务器起来后应自动注册成功
        srv = start_server(PORT_DOWN)
        st = wait_signed_in(client, "auto_c", timeout=12)
        if st is None:
            fail("服务器恢复后未自动注册")
        client.close()
    finally:
        stop_engine(proc)
        if srv is not None:
            srv.terminate()
            srv.wait(timeout=5)
    return True


def test_restart_reuses_name(server_alive):
    env = os.path.join(TMP, "d.env")
    write_env(env, name="auto_d")
    proc, sock, _ = start_engine("d1", env)
    client = Client(sock)
    st = wait_signed_in(client, "auto_d", timeout=10)
    if st is None:
        fail("d: 首次启动未注册")
    client.close()
    stop_engine(proc)
    time.sleep(0.5)
    proc, sock, _ = start_engine("d2", env)
    try:
        client = Client(sock)
        st = wait_signed_in(client, "auto_d", timeout=10)
        if st is None:
            fail("daemon 重启后同名未能再次注册")
        client.close()
    finally:
        stop_engine(proc)
    return True


def test_manual_disconnect_suppresses_auto(server_alive):
    env = os.path.join(TMP, "e.env")
    write_env(env, name="auto_e")
    proc, sock, _ = start_engine("e", env)
    try:
        client = Client(sock)
        if wait_signed_in(client, "auto_e", timeout=10) is None:
            fail("e: 启动后未自动注册")
        client.send("signal_disconnect")
        deadline = time.time() + 5
        gone = False
        while time.time() < deadline:
            line = client.next_line()
            if line is None:
                time.sleep(0.01)
                continue
            obj = json.loads(line)
            if obj.get("event") == "signal_client.disconnected":
                gone = True
                break
        if not gone:
            fail("signal_disconnect 未断开")
        time.sleep(7)
        st = status(client)
        if st and st.get("signed_in"):
            fail("手动断开后仍自动重连")
        client.send("register auto_e2")
        st = wait_signed_in(client, "auto_e2", timeout=8)
        if st is None:
            fail("手动 register 未能恢复注册")
        client.close()
    finally:
        stop_engine(proc)
    return True


def test_no_name_no_register(server_alive):
    env = os.path.join(TMP, "f.env")
    write_env(env, name=None)
    proc, sock, _ = start_engine("f", env)
    try:
        client = Client(sock)
        if wait_signed_in(client, None, timeout=6) is not None:
            fail("未配置名字却自动注册了")
        client.close()
    finally:
        stop_engine(proc)
    return True


def main():
    srv = start_server(PORT)
    time.sleep(0.8)
    try:
        tests = [
            test_auto_register_on_start,
            test_no_duplicate_register,
            test_retry_until_server_up,
            test_restart_reuses_name,
            test_manual_disconnect_suppresses_auto,
            test_no_name_no_register,
        ]
        for fn in tests:
            fn(srv)
            print(f"PASS {fn.__name__}")
    finally:
        srv.terminate()
        srv.wait(timeout=5)
    print("ALL PASS")


if __name__ == "__main__":
    main()
