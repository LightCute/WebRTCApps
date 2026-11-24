"""跨机测试脚手架：SSH 控制板卡 daemon/UI，并旁路采样。

依赖本机到板卡的免密 SSH（root 与 elf）。板卡默认：
  192.168.1.121
  /home/elf/wc_arm_test/webrtc_engine_main
  /home/elf/wc_arm_test/qt_console
"""

import json
import os
import queue
import subprocess
import sys
import tempfile
import threading
import time

BOARD_HOST = os.environ.get("WC_BOARD_HOST", "192.168.1.121")
BOARD_ROOT = os.environ.get("WC_BOARD_ROOT", "root")
BOARD_ELF = os.environ.get("WC_BOARD_ELF", "elf")
BOARD_BIN = os.environ.get("WC_BOARD_BIN",
                           "/home/elf/wc_arm_test/webrtc_engine_main")
BOARD_UI = os.environ.get("WC_BOARD_UI",
                          "/home/elf/wc_arm_test/qt_console")
BOARD_RUNTIME = os.environ.get("WC_BOARD_RUNTIME", "/run/user/1000")


class Ssh:
    def __init__(self, host=BOARD_HOST):
        self.host = host

    def run(self, command, user=BOARD_ROOT, timeout=30):
        return subprocess.run(
            ["ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
             "%s@%s" % (user, self.host), command],
            text=True, capture_output=True, timeout=timeout)

    def check(self, command, user=BOARD_ROOT, timeout=30):
        r = self.run(command, user=user, timeout=timeout)
        if r.returncode != 0:
            raise RuntimeError("board command failed: %s\n%s\n%s" %
                               (command, r.stdout, r.stderr))
        return r.stdout

    def popen(self, command, user=BOARD_ROOT):
        return subprocess.Popen(
            ["ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
             "%s@%s" % (user, self.host), command],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, bufsize=1)

    def put(self, local, remote, user=BOARD_ROOT):
        r = subprocess.run(
            ["scp", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
             local, "%s@%s:%s" % (user, self.host, remote)],
            text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError("scp failed: %s\n%s" % (local, r.stderr))

    def get(self, remote, local):
        r = subprocess.run(
            ["scp", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
             "%s@%s:%s" % (BOARD_ROOT, self.host, remote), local],
            text=True, capture_output=True)
        if r.returncode != 0:
            raise RuntimeError("scp get failed: %s\n%s" % (remote, r.stderr))


class RemoteClient:
    """通过 ssh + nc -U 连接板卡 daemon 的 unix socket。"""

    def __init__(self, ssh, socket_path):
        self.ssh = ssh
        self.socket_path = socket_path
        self.proc = ssh.popen("nc -U %s" % socket_path)
        self.q = queue.Queue()
        self.pending = []
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        try:
            for line in self.proc.stdout:
                line = line.strip()
                if not line:
                    continue
                try:
                    self.q.put(json.loads(line))
                except ValueError:
                    pass
        except (ValueError, OSError):
            pass

    def send(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def wait(self, event, pred=None, timeout=8.0):
        for i, ev in enumerate(self.pending):
            if ev.get("event") == event and (pred is None or pred(ev)):
                return self.pending.pop(i)
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                ev = self.q.get(timeout=0.3)
            except queue.Empty:
                continue
            if ev.get("event") == event and (pred is None or pred(ev)):
                return ev
            self.pending.append(ev)
        return None

    def drain(self):
        while True:
            try:
                self.q.get_nowait()
            except queue.Empty:
                break
        self.pending = []

    def close(self):
        try:
            self.proc.terminate()
        except OSError:
            pass


class RemoteDaemon:
    def __init__(self, name, socket_path, env_file, log_dir="/tmp/wc_cross_logs",
                 ssh=None, extra_env=None):
        self.name = name
        self.socket_path = socket_path
        self.env_file = env_file
        self.log_dir = log_dir
        self.ssh = ssh or Ssh()
        self.extra_env = extra_env or {}
        self.pid = 0
        self.client = None

    def start(self):
        self.ssh.check("rm -f %s" % self.socket_path)
        self.ssh.check("runuser -u %s -- mkdir -p %s" %
                       (BOARD_ELF, self.log_dir))
        extra = "".join(" %s=%s" % (k, v)
                        for k, v in self.extra_env.items())
        cmd = (
            "setsid runuser -u %s -- env XDG_RUNTIME_DIR=%s%s %s "
            "--socket_path=%s --env_file=%s --log_dir=%s "
            ">/tmp/%s.stdout 2>&1 < /dev/null & echo $!"
            % (BOARD_ELF, BOARD_RUNTIME, extra, BOARD_BIN, self.socket_path,
               self.env_file, self.log_dir, self.name))
        out = self.ssh.check(cmd).strip()
        for _ in range(60):
            r = self.ssh.run("test -S %s" % self.socket_path)
            if r.returncode == 0:
                break
            time.sleep(0.2)
        else:
            raise RuntimeError("board daemon socket not ready: %s" %
                               self.socket_path)
        try:
            # pgrep -f 会同时命中 runuser/setsid/sh，按 /proc/<pid>/comm 只取 daemon。
            pid_text = self.ssh.check(
                "for p in $(pgrep -f -- '--socket_path=%s'); do "
                "case \"$(cat /proc/$p/comm)\" in "
                "webrtc_engine*) echo $p; break;; esac; done"
                % self.socket_path).strip()
            self.pid = int(pid_text) if pid_text else int(out or 0)
        except (ValueError, RuntimeError):
            self.pid = int(out or 0)
        self.client = RemoteClient(self.ssh, self.socket_path)
        return self

    def send(self, line):
        self.client.send(line)

    def wait(self, event, pred=None, timeout=8.0):
        return self.client.wait(event, pred, timeout)

    def drain(self):
        self.client.drain()

    def stop(self):
        if self.client is not None:
            try:
                self.client.send("quit")
            except OSError:
                pass
            self.client.close()
            self.client = None
        try:
            self.ssh.run("pkill -f -- '--socket_path=%s' || true" %
                         self.socket_path)
        except subprocess.TimeoutExpired:
            pass
        self.ssh.run("rm -f %s" % self.socket_path)


class RemoteUi:
    """在板卡上以 elf + offscreen 运行 qt_console。"""

    def __init__(self, name, socket_path, ssh=None, env_extra=None,
                 auto_connect=False):
        self.name = name
        self.socket_path = socket_path
        self.ssh = ssh or Ssh()
        self.env_extra = dict(env_extra or {})
        self.auto_connect = auto_connect
        self.base = "/tmp/wc_cross_ui_%s" % name
        self.state_path = self.base + "_state.json"
        self.command_path = self.base + "_commands.jsonl"
        self.script_path = self.base + "_script.txt"
        self.pid = 0

    def start(self, script_lines, exit_after_ms=60000):
        text = ("\n".join(script_lines) if not isinstance(script_lines, str)
                else script_lines)
        with tempfile.NamedTemporaryFile("w", delete=False) as f:
            f.write(text + "\n")
            local = f.name
        try:
            self.ssh.put(local, self.script_path)
            self.ssh.check("chmod 644 %s" % self.script_path)
        finally:
            os.unlink(local)
        self.ssh.check("rm -f %s %s" % (self.state_path, self.command_path))
        extra = "".join(" %s=%s" % (k, v)
                        for k, v in self.env_extra.items())
        auto = " --auto-connect" if self.auto_connect else ""
        cmd = (
            "setsid runuser -u %s -- env XDG_RUNTIME_DIR=%s "
            "QT_QPA_PLATFORM=offscreen%s %s --socket %s --script %s "
            "--state-json %s --command-log %s --exit-after-ms %d%s "
            ">/tmp/%s.stdout 2>&1 < /dev/null & echo $!"
            % (BOARD_ELF, BOARD_RUNTIME, extra, BOARD_UI, self.socket_path,
               self.script_path, self.state_path, self.command_path,
               exit_after_ms, auto, self.name))
        out = self.ssh.check(cmd).strip()
        self.pid = int(out or 0)
        return self

    def state(self):
        r = self.ssh.run("cat %s" % self.state_path)
        try:
            return json.loads(r.stdout) if r.returncode == 0 else {}
        except ValueError:
            return {}

    def commands(self):
        r = self.ssh.run("cat %s" % self.command_path)
        entries = []
        if r.returncode != 0:
            return entries
        for line in r.stdout.splitlines():
            try:
                entries.append(json.loads(line))
            except ValueError:
                pass
        return entries

    def wait_state(self, path, expected, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            cur = self.state()
            node = cur
            for part in path.split("."):
                if isinstance(node, dict):
                    node = node.get(part)
                else:
                    node = None
                    break
            if node == expected:
                return True
            time.sleep(0.2)
        return False

    def stop(self):
        self.ssh.run("pkill -f -- '--script %s' || true" % self.script_path)
        self.ssh.run("rm -f %s %s %s" %
                     (self.script_path, self.state_path, self.command_path))


REMOTE_RUNNER = r'''
import json, sys, time
from perf_probe import sample_process, sample_system
pids = json.loads(sys.argv[1])
duration = float(sys.argv[2])
interval = float(sys.argv[3])
out = sys.argv[4]
samples = []
end = time.monotonic() + duration
while time.monotonic() < end:
    s = {"t": time.monotonic(), "procs": {}, "system": sample_system()}
    for name, pid in pids.items():
        p = sample_process(int(pid))
        if p is not None:
            s["procs"][name] = p
    samples.append(s)
    time.sleep(interval)
with open(out, "w") as f:
    json.dump(samples, f)
'''


class RemoteProbe:
    """上传 perf_probe.py + runner，在板卡本地采样。"""

    def __init__(self, ssh=None, remote_dir="/tmp/wc_cross_probe"):
        self.ssh = ssh or Ssh()
        self.remote_dir = remote_dir
        self.ssh.check("mkdir -p %s" % remote_dir)
        here = os.path.dirname(os.path.abspath(__file__))
        probe = os.path.join(os.path.dirname(here), "common", "perf_probe.py")
        if not os.path.isfile(probe):
            probe = os.path.join(here, "perf_probe.py")
        self.ssh.put(probe, remote_dir + "/perf_probe.py")
        self.ssh.check("cat > %s/runner.py <<'PY'\n%s\nPY" %
                       (remote_dir, REMOTE_RUNNER))

    def sample(self, pids, duration, interval=0.5,
               out="/tmp/wc_cross_probe/out.json"):
        cmd = ("cd %s && python3 runner.py '%s' %s %s %s" %
               (self.remote_dir, json.dumps(pids), duration, interval, out))
        self.ssh.check(cmd, timeout=int(duration) + 30)
        r = self.ssh.run("cat %s" % out)
        try:
            return json.loads(r.stdout)
        except ValueError:
            return []
