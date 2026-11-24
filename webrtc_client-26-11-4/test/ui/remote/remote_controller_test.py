#!/usr/bin/env python3
"""PC UI controller ↔ 假 agent：成功路径、gating、denied、超时、unsupported。

真实 UI 通过 data_channel_msg 发 rc，假 agent 在 B daemon 上执行现有 IPC 命令。
"""

import json
import os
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

from common.harness import fail  # noqa: E402
from ui.common import control_assert as ca  # noqa: E402
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess, traverse  # noqa: E402
from ui.remote.fake_peer import FakeAgent  # noqa: E402

PORT = 9935


def setup_call(cluster, a, b):
    cluster.register(a, "rc_ctrl_a")
    cluster.register(b, "rc_ctrl_b")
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


def new_ui(name, sock, server, script):
    cfg = tempfile.mkdtemp(prefix="wc_remote_%s_" % name)
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=60000, env={"XDG_CONFIG_HOME": cfg})
    ui.start(script)
    return ui


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("remote_controller")
    a = b = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        setup_call(cluster, a, b)

        # --- 成功路径 ---
        agent = FakeAgent(b, "ok")
        script = [
            ca.wait(2500),
            ca.tab(4),
            ca.wait(1800),
            ca.sexpect("remote.supported", "==", "true"),
            ca.sexpect("remote.present", "==", "true"),
            ca.sexpect("remote.profiles.0.width", ">", "0"),
            ca.click("remoteVideoToggle"),
            ca.wait(2500),
            ca.sexpect("remote.status.videoEnabled", "==", "true"),
            ca.sexpect("actions.last.command", "==", "remote_video_on"),
            ca.click("remoteVideoToggle"),
            ca.wait(2500),
            ca.sexpect("remote.status.videoEnabled", "==", "false"),
            ca.select("remoteVideoProfileCombo", "640"),
            ca.click("remoteVideoApply"),
            ca.wait(1500),
            ca.sexpect("remote.status.width", "==", "640"),
            ca.sexpect("actions.last.command",
                       "==", "remote_set_video_profile"),
            ca.click("remoteAudioToggle"),
            ca.wait(3000),
            ca.sexpect("remote.status.audioEnabled", "==", "true"),
            ca.click("remoteAudioToggle"),
            ca.wait(3000),
            ca.sexpect("remote.status.audioEnabled", "==", "false"),
            "exit 0",
        ]
        ui = new_ui("ok", a.sock, cluster.server_arg(), script)
        time.sleep(5)
        b.send("data_channel_msg plain-chat")
        rc = ui.wait(90)
        checker.check("成功路径退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "成功路径", ui)
        state = ui.state()
        checker.check("supported=true",
                      traverse(state, "remote.supported") is True)
        checker.check("present=true", traverse(state, "remote.present") is True)
        profiles = traverse(state, "remote.profiles") or []
        checker.check("能力表已填充", bool(profiles), str(profiles)[:200])
        history = [e.get("command") for e in
                   (traverse(state, "actions.history") or [])]
        for cmd in ("remote_video_on", "remote_video_off",
                    "remote_set_video_profile", "remote_audio_on"):
            checker.check("动作记录 %s" % cmd, cmd in history, str(history[-8:]))
        msgs = [m.get("text") for m in
                (traverse(state, "messages.recent") or [])]
        checker.check("普通消息仍显示", "plain-chat" in msgs, str(msgs))
        rc_ops = []
        for entry in ui.commands():
            if entry.get("cmd") != "data_channel_msg":
                continue
            try:
                rc_obj = json.loads(
                    entry.get("params", {}).get("text", "")).get("rc", {})
            except ValueError:
                continue
            rc_ops.append(rc_obj.get("op", ""))
        checker.check("命令日志含 video.on", "video.on" in rc_ops,
                      str(rc_ops[:10]))
        agent.stop()
        b.drain()

        # --- 未通话 gating：点控件不得发 data_channel_msg ---
        a.send("leave")
        time.sleep(1.5)
        gate = [
            ca.wait(1200),
            ca.tab(4),
            ca.wait(600),
            ca.click("remoteVideoToggle"),
            ca.click("remoteVideoApply"),
            ca.click("remoteAudioToggle"),
            ca.wait(600),
            "exit 0",
        ]
        gui = new_ui("gate", a.sock, cluster.server_arg(), gate)
        rc = gui.wait(40)
        checker.check("gating 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "gating", gui)
        checker.check("gating 不发 rc",
                      not gui.has_command("data_channel_msg"))

        # 重新通话，后续失败模式需要 DC。
        a.send("call 2")
        if a.wait("data_channel.state", lambda e: e.get("state") == "open",
                  timeout=15) is None:
            fail("重呼后 DC 未打开")
        b.wait("data_channel.state", lambda e: e.get("state") == "open",
               timeout=15)

        # --- denied ---
        agent = FakeAgent(b, "deny_ops")
        deny_script = [
            ca.wait(2500),
            ca.tab(4),
            ca.wait(1200),
            ca.sexpect("remote.supported", "==", "true"),
            ca.click("remoteVideoToggle"),
            ca.wait(1500),
            ca.sexpect("lastError", "!=", ""),
            ca.sexpect("actions.last.code", "==", "denied"),
            "exit 0",
        ]
        dui = new_ui("deny", a.sock, cluster.server_arg(), deny_script)
        rc = dui.wait(50)
        checker.check("denied 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "denied", dui)
        dstate = dui.state()
        checker.check("denied 写入 lastError",
                      "denied" in (traverse(dstate, "lastError") or ""),
                      str(traverse(dstate, "lastError")))
        agent.stop()
        b.drain()

        # --- 超时（agent 不回 hello）---
        agent = FakeAgent(b, "drop")
        drop_script = [
            ca.wait(5000),
            ca.tab(4),
            ca.wait(1500),
            ca.sexpect("remote.supported", "==", "false"),
            ca.sexpect("remote.reason", "==", "no_agent"),
            "exit 0",
        ]
        tui = new_ui("drop", a.sock, cluster.server_arg(), drop_script)
        rc = tui.wait(50)
        checker.check("超时 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "超时", tui)
        agent.stop()
        b.drain()

        # --- 对端不支持 ---
        agent = FakeAgent(b, "unsupported")
        uns_script = [
            ca.wait(2500),
            ca.tab(4),
            ca.wait(1000),
            ca.sexpect("remote.supported", "==", "false"),
            ca.sexpect("remote.reason", "==", "unsupported_op"),
            "exit 0",
        ]
        uui = new_ui("unsupported", a.sock, cluster.server_arg(), uns_script)
        rc = uui.wait(50)
        checker.check("unsupported 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "unsupported", uui)
        agent.stop()

        checker.finish()
    finally:
        cluster.stop()


if __name__ == "__main__":
    main()
