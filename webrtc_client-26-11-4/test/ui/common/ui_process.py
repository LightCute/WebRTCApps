"""UiProcess：启动 qt_console、跑脚本、读取状态快照/命令日志/截图。

UI 黑盒测试的“进程 + 输入 + 输出”封装，对应后端 common.harness.Daemon。
"""

import json
import os
import shutil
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
from common import paths  # noqa: E402


def traverse(state, path):
    """按点路径取 JSON 值，数组用数字下标。"""
    current = state
    for part in path.split("."):
        if isinstance(current, dict):
            current = current.get(part)
        elif isinstance(current, list):
            try:
                current = current[int(part)]
            except (ValueError, IndexError):
                return None
        else:
            return None
        if current is None:
            return None
    return current


class UiProcess:
    def __init__(self, name, socket, server=None, client_name=None, size=None,
                 tab=None, diag_page=None, auto_connect=True,
                 auto_register=False, exit_after_ms=30000, extra_args=None,
                 env=None):
        self.name = name
        self.extra_args = list(extra_args or [])
        self.env = dict(env or {})
        self.exit_after_ms = exit_after_ms
        self.socket = socket
        self.server = server
        self.client_name = client_name
        self.size = size
        self.tab = tab
        self.diag_page = diag_page
        self.auto_connect = auto_connect
        self.auto_register = auto_register
        self.exit_after_ms = exit_after_ms
        self.dir = tempfile.mkdtemp(prefix="wc_ui_%s_" % name)
        self.state_path = os.path.join(self.dir, "state.json")
        self.command_path = os.path.join(self.dir, "commands.jsonl")
        self.script_path = os.path.join(self.dir, "script.txt")
        self.stderr_path = os.path.join(self.dir, "stderr.log")
        self.stdout_path = os.path.join(self.dir, "stdout.log")
        self.proc = None

    def start(self, script_lines):
        with open(self.script_path, "w") as f:
            if isinstance(script_lines, str):
                f.write(script_lines)
            else:
                f.write("\n".join(script_lines) + "\n")
        args = [paths.UI_CONSOLE,
                "--socket", self.socket,
                "--state-json", self.state_path,
                "--command-log", self.command_path,
                "--exit-after-ms", str(self.exit_after_ms),
                "--script", self.script_path]
        if self.server:
            args += ["--server", self.server]
        if self.client_name:
            args += ["--name", self.client_name]
        if self.size:
            args += ["--size", self.size]
        if self.tab is not None:
            args += ["--tab", str(self.tab)]
        if self.diag_page is not None:
            args += ["--diag-page", str(self.diag_page)]
        if self.auto_connect:
            args += ["--auto-connect"]
        if self.auto_register:
            args += ["--auto-register"]
        args += self.extra_args
        env = os.environ.copy()
        env["QT_QPA_PLATFORM"] = "offscreen"
        env.update(self.env)
        # stdout 留给脚本的 softexpect/诊断输出（测试解析 SOFTFAIL）。
        self.proc = subprocess.Popen(
            args, env=env, stdout=open(self.stdout_path, "w"),
            stderr=open(self.stderr_path, "w"))
        return self

    def wait(self, timeout=30.0):
        try:
            return self.proc.wait(timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
            return -1

    def run(self, script_lines, timeout=30.0):
        self.start(script_lines)
        return self.wait(timeout)

    def state(self):
        return self.read_json(self.state_path)

    def read_json(self, path):
        try:
            with open(path) as f:
                return json.load(f)
        except (OSError, ValueError):
            return {}

    def wait_state(self, path, expected, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if traverse(self.state(), path) == expected:
                return True
            time.sleep(0.05)
        return False

    def wait_until(self, predicate, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if predicate(self.state()):
                return True
            time.sleep(0.05)
        return False

    def commands(self):
        entries = []
        try:
            with open(self.command_path) as f:
                for line in f:
                    line = line.strip()
                    if not line:
                        continue
                    try:
                        entries.append(json.loads(line))
                    except ValueError:
                        pass
        except OSError:
            pass
        return entries

    def has_command(self, cmd, params=None):
        for entry in self.commands():
            if entry.get("cmd") != cmd:
                continue
            if params is not None:
                actual = entry.get("params") or {}
                if any(actual.get(key) != value
                       for key, value in params.items()):
                    continue
            return True
        return False

    def screenshot(self, name="shot.png"):
        return os.path.join(self.dir, name)

    def cleanup(self):
        if self.proc is not None and self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait()
        shutil.rmtree(self.dir, ignore_errors=True)
