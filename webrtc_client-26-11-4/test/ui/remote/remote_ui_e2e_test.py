#!/usr/bin/env python3
"""双 UI 冒烟：PC 远端页（controller）↔ 板卡 UI agent（隐藏页）。

两个真实 qt_console 进程分别连 A/B daemon，Python 建 call；
A 脚本操作远端页，B 只作为 agent 常驻。
"""

import os
import sys
import tempfile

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

PORT = 9937


def start_ui(name, sock, server, script, env_extra):
    cfg = tempfile.mkdtemp(prefix="wc_e2e_%s_" % name)
    env = {"XDG_CONFIG_HOME": cfg}
    env.update(env_extra)
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=90000, env=env)
    ui.start(script)
    return ui


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("remote_ui_e2e")
    a = b = None
    ui_a = ui_b = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        b.send("set_video_device synthetic")
        b.wait("video_device", timeout=5)

        script_a = [
            ca.wait(6000),
            ca.tab(4),
            ca.wait(3000),
            ca.sexpect("remote.supported", "==", "true"),
            ca.click("remoteVideoToggle"),
            ca.wait(3500),
            ca.sexpect("remote.status.videoEnabled", "==", "true"),
            ca.click("remoteVideoToggle"),
            ca.wait(3500),
            ca.sexpect("remote.status.videoEnabled", "==", "false"),
            "exit 0",
        ]
        ui_a = start_ui("pc", a.sock, cluster.server_arg(), script_a, {})
        ui_b = start_ui(
            "board", b.sock, cluster.server_arg(),
            ["wait 60000", "exit 0"],
            {"WEBRTC_UI_REMOTE_AGENT": "1",
             "WEBRTC_UI_REMOTE_PAGE": "0"})
        checker.check("A 连上 daemon",
                      ui_a.wait_state("connection.link", "connected", 12))
        checker.check("B 连上 daemon",
                      ui_b.wait_state("connection.link", "connected", 12))

        cluster.register(a, "rc_e2e_a")
        cluster.register(b, "rc_e2e_b")
        a.send("get_roster")
        if a.wait("signal_client.roster",
                  lambda e: len(e.get("peers", [])) == 2, timeout=8) is None:
            fail("roster 未收齐")
        a.send("call 2")
        if a.wait("data_channel.state", lambda e: e.get("state") == "open",
                  timeout=15) is None:
            fail("A DC 未打开")
        if b.wait("data_channel.state", lambda e: e.get("state") == "open",
                  timeout=15) is None:
            fail("B DC 未打开")

        rc = ui_a.wait(90)
        checker.check("A 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "双 UI", ui_a)
        state = ui_a.state()
        checker.check("A remote.supported",
                      traverse(state, "remote.supported") is True)
        checker.check("A 视频最终关闭",
                      traverse(state, "remote.status.videoEnabled") is False)
        history = [e.get("command") for e in
                   (traverse(state, "actions.history") or [])]
        checker.check("A 记录 remote_video_on", "remote_video_on" in history,
                      str(history[-8:]))
        checker.check("A 记录 remote_video_off", "remote_video_off" in history,
                      str(history[-8:]))

        events = b.events()
        states = [e.get("enabled") for e in events
                  if e.get("event") == "video.state"]
        checker.check("B 视频开过", True in states, str(states[-6:]))
        checker.check("B 视频关过", False in states, str(states[-6:]))

        checker.finish()
    finally:
        for ui in (ui_a, ui_b):
            if ui is not None:
                if ui.proc is not None and ui.proc.poll() is None:
                    ui.proc.kill()
                    ui.proc.wait()
                ui.cleanup()
        cluster.stop()


if __name__ == "__main__":
    main()
