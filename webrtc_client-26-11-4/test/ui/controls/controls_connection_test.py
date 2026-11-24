#!/usr/bin/env python3
"""连接页业务控件黑盒：每个控件点击 → 命令 + 状态反馈。

覆盖：注册/注销/刷新名单/呼叫/挂断/DC/信令消息/ICE/连接按钮；
失败：重名注册必须给出 lastError；未通话时参数类控件 disabled、不产生命令。
"""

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
from ui.common.ui_fixture import Checker  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9915


def new_ui(name, sock, server, script, checker, tag):
    cfg = tempfile.mkdtemp(prefix="wc_ctrl_%s_" % name)
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=45000, env={"XDG_CONFIG_HOME": cfg})
    ui.start(script)
    rc = ui.wait(45)
    checker.check("%s 退出 0/5" % tag, rc in (0, 5), "rc=%s" % rc)
    ca.check_softfails(checker, tag, ui)
    return ui


def main():
    cluster = ca.make_cluster(PORT).start()
    checker = Checker("controls_connection")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    try:
        ev_b = cluster.register(b, "peer_b")
        bid = (ev_b or {}).get("id", 0)
        if not bid:
            fail("peer_b register 失败")

        # --- 成功路径 ---
        script = [
            ca.wait(900),
            ca.set_text("nameEdit", "suite_a"),
            ca.click("registerButton"),
            ca.wait(700),
            ca.sexpect("connection.signedIn", "==", "true"),
            ca.sexpect("actions.last.command", "==", "register"),
            ca.click("refreshButton"),
            ca.wait(500),
            ca.sexpect("actions.last.command", "==", "get_roster"),
            ca.select("rosterList", "peer_b"),
            ca.wait(200),
            ca.click("callButton"),
            ca.wait(3000),
            ca.sexpect("call.inCall", "==", "true"),
            ca.sexpect("actions.last.command", "==", "call"),
            ca.wait(1800),
            ca.sexpect("call.dcOpen", "==", "true"),
            ca.set_text("dcText", "hello-dc"),
            ca.click("dcSend"),
            ca.wait(500),
            ca.sexpect("actions.last.command", "==", "data_channel_msg"),
            ca.set_text("signalText", "hello-sig"),
            ca.click("signalSend"),
            ca.wait(500),
            ca.sexpect("actions.last.command", "==", "signal_msg"),
            ca.click("reconnectButton"),
            ca.wait(2500),
            ca.sexpect("call.inCall", "==", "true"),
            ca.sexpect("actions.last.command", "==", "reconnect"),
            ca.click("hangupButton"),
            ca.wait(1500),
            ca.sexpect("call.inCall", "==", "false"),
            ca.sexpect("actions.last.command", "==", "leave"),
            ca.select("iceModeCombo", "srflx"),
            ca.wait(200),
            ca.click("iceApply"),
            ca.wait(900),
            ca.sexpect("ice.mode", "==", "srflx"),
            ca.sexpect("actions.last.command", "==", "set_ice_transports"),
            ca.click("logoutButton"),
            ca.wait(700),
            ca.sexpect("connection.signedIn", "==", "false"),
            ca.sexpect("actions.last.command", "==", "signal_disconnect"),
            "exit 0",
        ]
        ui = new_ui("conn_ok", a.sock, cluster.server_arg(), script, checker,
                    "成功路径")
        ca.assert_command_once(checker, ui, "成功路径", "register",
                               {"name": "suite_a"})
        ca.assert_command_once(checker, ui, "成功路径", "leave")
        ca.assert_command_once(checker, ui, "成功路径", "call",
                               {"peer_id": bid})
        ca.assert_command_once(checker, ui, "成功路径", "data_channel_msg",
                               {"text": "hello-dc"})
        ca.assert_command_once(checker, ui, "成功路径", "signal_msg",
                               {"text": "hello-sig"})
        ca.assert_command_once(checker, ui, "成功路径", "reconnect")
        ca.assert_command_once(checker, ui, "成功路径", "set_ice_transports",
                               {"mode": "srflx"})
        ca.assert_command_once(checker, ui, "成功路径", "signal_disconnect")
        checker.check("成功路径 刷新名单", ca.command_count(ui,
                                                          "get_roster") >= 1)

        # --- 未通话时 gating：点击不应产生命令 ---
        cluster.register(a, "suite_a")
        time.sleep(0.5)
        gating = [
            ca.wait(900),
            ca.click("hangupButton"),
            ca.click("bitrateApply"),
            ca.click("framerateApply"),
            ca.click("degradationApply"),
            ca.click("keyframeButton"),
            ca.click("dcSend"),
            ca.wait(600),
            "exit 0",
        ]
        gui = new_ui("conn_gate", a.sock, cluster.server_arg(), gating,
                     checker, "gating")
        for cmd in ("leave", "set_bitrate", "set_framerate", "set_degradation",
                    "request_keyframe", "data_channel_msg"):
            ca.assert_no_command(checker, gui, "gating", cmd)

        # --- 失败路径：重名注册必须有可见错误 ---
        a.send("signal_disconnect")
        time.sleep(0.8)
        fail_script = [
            ca.wait(900),
            ca.set_text("nameEdit", "peer_b"),
            ca.click("registerButton"),
            ca.wait(1200),
            ca.sexpect("connection.signedIn", "==", "false"),
            ca.sexpect("lastError", "!=", ""),
            "exit 0",
        ]
        fui = new_ui("conn_fail", a.sock, cluster.server_arg(), fail_script,
                     checker, "重名失败")
        checker.check("重名失败 false", len(ca.softfails(fui)) == 0,
                      "; ".join(ca.softfails(fui)[:3]))
        checker.check("重名失败 有 lastError",
                      bool(fui.state().get("lastError")),
                      str(fui.state().get("lastError")))

        # --- connectButton：坏 socket 必须给出未连接状态 ---
        bad = [
            ca.wait(900),
            ca.set_text("socketEdit", "/tmp/wc_no_such_socket.sock"),
            ca.click("connectButton"),
            ca.wait(2500),
            ca.sexpect("connection.link", "!=", "connected"),
            "exit 0",
        ]
        bui = new_ui("conn_bad", a.sock, cluster.server_arg(), bad, checker,
                     "坏 socket")
        checker.check("坏 socket 未连接",
                      bui.state().get("connection", {}).get("link") !=
                      "connected",
                      str(bui.state().get("connection", {}).get("link")))

        # --- reconnectNowButton：daemon 断开期间点击立即重连 ---
        rui_script = [
            ca.wait(2500),
            ca.click("reconnectNowButton"),
            ca.wait(7000),
            ca.sexpect("connection.link", "==", "connected"),
            "exit 0",
        ]
        rui = UiProcess("conn_retry", a.sock, server=cluster.server_arg(),
                        auto_connect=True, exit_after_ms=20000,
                        env={"XDG_CONFIG_HOME": tempfile.mkdtemp()})
        rui.start(rui_script)
        time.sleep(1.2)
        cluster.restart("a")  # kill + 重启 daemon，UI 进入 retrying
        rc = rui.wait(25)
        checker.check("立即重连 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "立即重连", rui)
        checker.check("立即重连 恢复 connected",
                      rui.state().get("connection", {}).get("link") ==
                      "connected", str(rui.state().get("connection")))
    finally:
        cluster.stop()
    checker.finish()


if __name__ == "__main__":
    main()
