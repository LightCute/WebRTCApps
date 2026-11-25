#!/usr/bin/env python3
"""机器人串口 E2E：PC UI 键盘 → DC → 板卡 UI → pty 串口字节。

板卡 UI 以 offscreen 运行，WEBRTC_ROBOT_TTY 指向 pty slave；
测试读取 master，断言移动/停止/心跳/禁用停止/deadman 帧。
"""

import os
import pty
import select
import sys
import tempfile
import threading
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from common.harness import fail  # noqa: E402
from ui.common import control_assert as ca  # noqa: E402
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess, traverse  # noqa: E402

PORT = 9940


class PtyReader:
    def __init__(self):
        self.master, slave = pty.openpty()
        self.slave_path = os.ttyname(slave)
        self.buffer = b""
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._loop, daemon=True)
        self.thread.start()

    def _loop(self):
        while not self.stop.is_set():
            r, _, _ = select.select([self.master], [], [], 0.1)
            if not r:
                continue
            try:
                data = os.read(self.master, 4096)
            except OSError:
                break
            if data:
                with self.lock:
                    self.buffer += data

    def text(self):
        with self.lock:
            return self.buffer.decode(errors="replace")

    def wait_for(self, needle, timeout=5.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.text():
                return True
            time.sleep(0.05)
        return False

    def wait_count(self, needle, minimum, timeout=5.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.text().count(needle) >= minimum:
                return True
            time.sleep(0.05)
        return False

    def close(self):
        self.stop.set()
        self.thread.join(timeout=2)
        try:
            os.close(self.master)
        except OSError:
            pass


def setup_call(cluster, a, b):
    cluster.register(a, "robot_e2e_a")
    cluster.register(b, "robot_e2e_b")
    b.send("set_video_device synthetic")
    b.wait("video_device", timeout=5)
    a.send("get_roster")
    if a.wait("signal_client.roster",
              lambda e: len(e.get("peers", [])) == 2, timeout=8) is None:
        fail("roster 未收齐")
    a.send("call 2")
    if a.wait("data_channel.state", lambda e: e.get("state") == "open",
              timeout=15) is None:
        fail("a DC 未打开")
    if b.wait("data_channel.state", lambda e: e.get("state") == "open",
              timeout=15) is None:
        fail("b DC 未打开")


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("robot_serial_e2e")
    a = b = None
    pty_reader = None
    pc = board = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        setup_call(cluster, a, b)

        pty_reader = PtyReader()
        board_cfg = tempfile.mkdtemp(prefix="wc_robot_board_")
        board = UiProcess(
            "robot_board", b.sock, server=cluster.server_arg(),
            auto_connect=True, exit_after_ms=120000,
            env={
                "XDG_CONFIG_HOME": board_cfg,
                "WEBRTC_UI_REMOTE_PAGE": "0",
                "WEBRTC_UI_ROBOT_AGENT": "1",
                "WEBRTC_ROBOT_TTY": pty_reader.slave_path,
            })
        board.start(["wait 90000", "exit 0"])
        checker.check("板卡 UI 连上",
                      board.wait_state("connection.link", "connected", 12))

        pc_cfg = tempfile.mkdtemp(prefix="wc_robot_pc_")
        script = [
            ca.wait(2500),
            ca.tab(4),
            ca.wait(1800),
            ca.check("robotEnableCheck", True),
            ca.wait(300),
            ca.sexpect("robot.enabled", "==", "true"),
            ca.slider("robotSpeedSlider", 30),
            "keydown w",
            ca.wait(600),
            "keyup w",
            ca.wait(300),
            "keydown w",
            "keydown a",
            ca.wait(600),
            "keyup a",
            "keyup w",
            ca.wait(300),
            "keydown w",
            ca.wait(300),
            ca.check("robotEnableCheck", False),
            "keyup w",
            ca.wait(500),
            "exit 0",
        ]
        pc = UiProcess("robot_pc", a.sock, server=cluster.server_arg(),
                       auto_connect=True, exit_after_ms=60000,
                       env={"XDG_CONFIG_HOME": pc_cfg})
        pc.start(script)
        rc = pc.wait(70)
        checker.check("PC UI 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "机器人", pc)
        state = pc.state()
        checker.check("机器人最终未启用",
                      traverse(state, "robot.enabled") is False)
        checker.check("机器人有发送记录",
                      (traverse(state, "robot.sent") or 0) > 0)

        text = pty_reader.text()
        checker.check("串口出现 W 前进帧", "M 300 0\n" in text, text[-300:])
        checker.check("W 有心跳重发", text.count("M 300 0\n") >= 2,
                      text[-300:])
        checker.check("W+A 组合帧", "M 300 300\n" in text, text[-300:])
        checker.check("松开/禁用出现停止帧", "S\n" in text, text[-300:])

        # deadman：绕过 PC UI，直接下发一条 move，300ms 后应自动停止。
        before = pty_reader.text().count("S\n")
        a.send('data_channel_msg {"robot":{"v":1,"seq":900,'
               '"type":"move","x":300,"z":0}}')
        checker.check("deadman 前收到 move",
                      pty_reader.wait_for("M 300 0\n", 3))
        checker.check("deadman 自动停止",
                      pty_reader.wait_count("S\n", before + 1, 2))
        checker.finish()
    finally:
        if pc is not None:
            if pc.proc is not None and pc.proc.poll() is None:
                pc.proc.kill()
                pc.proc.wait()
            pc.cleanup()
        if board is not None:
            if board.proc is not None and board.proc.poll() is None:
                board.proc.kill()
                board.proc.wait()
            board.cleanup()
        if pty_reader is not None:
            pty_reader.close()
        cluster.stop()


if __name__ == "__main__":
    main()
