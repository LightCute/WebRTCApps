"""UI 黑盒测试共享夹具：本地信令 + Daemon 集群 + 检查器。"""

import os
import socket
import subprocess
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)
from common import harness, paths  # noqa: E402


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


class Cluster:
    def __init__(self, port, env="ICE_TRANSPORTS=host\n"):
        self.port = port
        self.env_file = "/tmp/wc_ui_fixture_%d.env" % port
        self.log_dir = "/tmp/wc_ui_fixture_logs_%d" % port
        with open(self.env_file, "w") as f:
            f.write(env)
        harness.BIN = paths.ENGINE
        harness.ENV = self.env_file
        harness.SERVER = "127.0.0.1"
        harness.PORT = port
        harness.LOG_DIR = self.log_dir
        self.srv = None
        self.daemons = {}
        self.socks = {}

    def start(self):
        self.srv = subprocess.Popen(
            [paths.SIGNAL_BIN, "--port", str(self.port),
             "--ping_interval", "2"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        wait_for_port(self.port)
        return self

    def daemon(self, name):
        sock = "/tmp/wc_ui_fixture_%d_%s.sock" % (self.port, name)
        self.socks[name] = sock
        daemon = harness.Daemon(name, sock)
        daemon.start()
        daemon.connect()
        self.daemons[name] = daemon
        return daemon

    def restart(self, name):
        old = self.daemons.get(name)
        if old is not None and old.proc is not None:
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
        time.sleep(1.0)  # 等信令服务器清掉旧连接，避免重注册 name_taken
        daemon = harness.Daemon(name, sock)
        daemon.start()
        daemon.connect()
        self.daemons[name] = daemon
        return daemon

    def register(self, daemon, name):
        daemon.send("register %s 127.0.0.1 %d" % (name, self.port))
        return daemon.wait("signal_client.signed_in", timeout=10)

    def server_arg(self):
        return "127.0.0.1:%d" % self.port

    def stop(self):
        for daemon in self.daemons.values():
            if daemon.proc is not None and daemon.proc.poll() is None:
                daemon.proc.terminate()
        if self.srv is not None:
            self.srv.terminate()
        for daemon in self.daemons.values():
            if daemon.proc is not None:
                try:
                    daemon.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    daemon.proc.kill()
        if self.srv is not None:
            try:
                self.srv.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.srv.kill()
        for sock in self.socks.values():
            try:
                os.unlink(sock)
            except OSError:
                pass
        try:
            os.unlink(self.env_file)
        except OSError:
            pass


class Checker:
    def __init__(self, name):
        self.name = name
        self.passed = 0
        self.failed = []

    def check(self, name, cond, detail=""):
        if cond:
            self.passed += 1
            print("PASS [%s] %s" % (self.name, name), flush=True)
        else:
            self.failed.append(name)
            print("FAIL [%s] %s %s" % (self.name, name, detail), flush=True)

    def finish(self):
        if self.failed:
            print("FAIL: %s %d 项: %s" %
                  (self.name, len(self.failed), ", ".join(self.failed)))
            sys.exit(1)
        print("PASS: %s (%d checks)" % (self.name, self.passed))
