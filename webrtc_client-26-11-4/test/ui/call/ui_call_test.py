#!/usr/bin/env python3
"""UI 黑盒：roster → call → DC → leave，以及来电/错误/消息。

覆盖：会话栏呼叫/挂断、通话面板呼叫/挂断、来电、peer_offline/self_call/
already_in_call/peer_busy 的界面反馈、新客户端 roster 推送、DC/信令消息收发。
"""
import os
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)
from common import paths  # noqa: E402
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9900


def wait_idle(daemon, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        daemon.drain()
        daemon.send("peer_connection_status")
        ev = daemon.wait("peer_connection_status", timeout=2)
        if ev is not None and int(ev.get("peer_id", 0)) <= 0 and \
                not ev.get("connected"):
            return True
        time.sleep(0.3)
    return False


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_call")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    c = cluster.daemon("c")
    uis = []
    try:
        ev = cluster.register(a, "robot01")
        a_id = int(ev.get("id", 0)) if ev else 0
        ev = cluster.register(b, "beta")
        beta_id = int(ev.get("id", 0)) if ev else 0
        ev = cluster.register(c, "gamma")
        gamma_id = int(ev.get("id", 0)) if ev else 0
        checker.check("注册 robot01/beta/gamma",
                      a_id > 0 and beta_id > 0 and gamma_id > 0,
                      "%s/%s/%s" % (a_id, beta_id, gamma_id))
        time.sleep(0.6)

        # ---- 1. 会话栏呼叫/挂断 ----
        b.drain()
        ui = UiProcess("call", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True)
        uis.append(ui)
        s1 = os.path.join(ui.dir, "s1.json")
        s2 = os.path.join(ui.dir, "s2.json")
        rc = ui.run([
            "wait 1000",
            "select rosterCombo beta",
            "click callButton",
            "wait 2200",
            "dumpstate %s" % s1,
            "click hangupButton",
            "wait 1000",
            "dumpstate %s" % s2,
            "exit 0",
        ])
        checker.check("会话栏呼叫 退出 0", rc == 0, "rc=%s" % rc)
        st = ui.read_json(s1)
        checker.check("会话栏呼叫 inCall", st.get("call", {}).get("inCall") is True,
                      str(st.get("call")))
        checker.check("会话栏呼叫 peerId",
                      st.get("call", {}).get("peerId") == beta_id,
                      str(st.get("call")))
        checker.check("会话栏呼叫 DC open",
                      st.get("call", {}).get("dcOpen") is True,
                      str(st.get("call")))
        checker.check("命令日志 call",
                      ui.has_command("call", {"peer_id": beta_id}))
        checker.check("命令日志 leave", ui.has_command("leave"))
        checker.check("通话后挂断 inCall=false",
                      ui.read_json(s2).get("call", {}).get("inCall") is False)
        checker.check("beta 侧收到呼叫",
                      b.wait("peer_connection.state",
                             lambda e: e.get("state") == "connected",
                             timeout=2) is not None)
        checker.check("beta 侧收到挂断",
                      b.wait("signal_client.call_ended", timeout=5) is not None)

        # ---- 2. 通话面板呼叫/挂断 ----
        ui2 = UiProcess("panel", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui2)
        s1 = os.path.join(ui2.dir, "s1.json")
        s2 = os.path.join(ui2.dir, "s2.json")
        rc = ui2.run([
            "wait 1000",
            "tab 0",
            "select rosterList beta",
            "click callPanelCall",
            "wait 2200",
            "dumpstate %s" % s1,
            "click callPanelHangup",
            "wait 1000",
            "dumpstate %s" % s2,
            "exit 0",
        ])
        checker.check("通话面板呼叫 退出 0", rc == 0, "rc=%s" % rc)
        checker.check("通话面板 inCall",
                      ui2.read_json(s1).get("call", {}).get("inCall") is True)
        checker.check("通话面板挂断",
                      ui2.read_json(s2).get("call", {}).get("inCall") is False)
        checker.check("通话面板命令 call/leave",
                      ui2.has_command("call", {"peer_id": beta_id}) and
                      ui2.has_command("leave"))

        # ---- 3. 来电 ----
        ui3 = UiProcess("incoming", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui3)
        ui3.start(["wait 5000", "exit 0"])
        checker.check("来电前 signedIn",
                      ui3.wait_state("connection.signedIn", True, timeout=10))
        b.drain()
        b.send("call %d" % a_id)
        checker.check("来电 inCall",
                      ui3.wait_state("call.inCall", True, timeout=10))
        checker.check("来电 peerId",
                      ui3.wait_state("call.peerId", beta_id, timeout=5))
        checker.check("来电 DC open",
                      ui3.wait_state("call.dcOpen", True, timeout=10))
        b.send("leave")
        checker.check("对端挂断 inCall=false",
                      ui3.wait_state("call.inCall", False, timeout=10))
        ui3.wait(15)

        # ---- 4. 呼叫错误：peer_offline / self_call / already_in_call ----
        ui4 = UiProcess("errors", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui4)
        e1 = os.path.join(ui4.dir, "e1.json")
        e2 = os.path.join(ui4.dir, "e2.json")
        e3 = os.path.join(ui4.dir, "e3.json")
        rc = ui4.run([
            "wait 1000",
            "set rawConsoleEdit call 9999",
            "click rawSendButton",
            "wait 700",
            "dumpstate %s" % e1,
            "set rawConsoleEdit call %d" % a_id,
            "click rawSendButton",
            "wait 700",
            "dumpstate %s" % e2,
            "select rosterCombo beta",
            "click callButton",
            "wait 2200",
            "set rawConsoleEdit call %d" % beta_id,
            "click rawSendButton",
            "wait 700",
            "dumpstate %s" % e3,
            "click hangupButton",
            "wait 1000",
            "exit 0",
        ])
        checker.check("呼叫错误 退出 0", rc == 0, "rc=%s" % rc)
        checker.check("peer_offline 反馈",
                      "peer_offline" in ui4.read_json(e1).get("lastError", ""),
                      str(ui4.read_json(e1).get("lastError")))
        checker.check("self_call 反馈",
                      "self_call" in ui4.read_json(e2).get("lastError", ""),
                      str(ui4.read_json(e2).get("lastError")))
        checker.check("already_in_call 反馈",
                      "already_in_call" in ui4.read_json(e3).get("lastError", ""),
                      str(ui4.read_json(e3).get("lastError")))

        # ---- 5. peer_busy ----
        checker.check("调用前 A/B 空闲",
                      wait_idle(a) and wait_idle(b))
        c.drain()
        b.drain()
        c.send("call %d" % beta_id)
        busy_ok = (c.wait("peer_connection.state",
                          lambda e: e.get("state") == "connected",
                          timeout=15) is not None and
                   b.wait("peer_connection.state",
                          lambda e: e.get("state") == "connected",
                          timeout=15) is not None)
        checker.check("gamma-beta 建立通话", busy_ok)
        time.sleep(1.2)
        ui5 = UiProcess("busy", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui5)
        s = os.path.join(ui5.dir, "busy.json")
        rc = ui5.run([
            "wait 1200",
            "set rawConsoleEdit call %d" % gamma_id,
            "click rawSendButton",
            "wait 800",
            "dumpstate %s" % s,
            "exit 0",
        ])
        checker.check("peer_busy 退出 0", rc == 0, "rc=%s" % rc)
        checker.check("peer_busy 反馈",
                      "peer_busy" in ui5.read_json(s).get("lastError", ""),
                      str(ui5.read_json(s).get("lastError")))
        c.send("leave")
        c.wait("signal_client.call_ended", timeout=10)

        # ---- 6. 新客户端登录推送 roster ----
        ui6 = UiProcess("roster", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui6)
        ui6.start(["wait 5000", "exit 0"])
        checker.check("roster 用例 signedIn",
                      ui6.wait_state("connection.signedIn", True, timeout=10))
        d = cluster.daemon("d")
        cluster.register(d, "delta")
        checker.check("新客户端 delta 进入 roster",
                      ui6.wait_until(
                          lambda s: any(p.get("name") == "delta"
                                        for p in s.get("roster", [])),
                          timeout=10))
        ui6.wait(15)

        # ---- 7. DC / 信令消息收发 ----
        b.drain()
        ui7 = UiProcess("messages", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui7)
        ui7.start([
            "wait 1000",
            "select rosterCombo beta",
            "click callButton",
            "wait 2200",
            "set dcText hello",
            "click dcSend",
            "wait 500",
            "set signalPeer %d" % beta_id,
            "set signalText sig",
            "click signalSend",
            "wait 3000",
            "exit 0",
        ])
        checker.check("消息用例 DC open",
                      ui7.wait_state("call.dcOpen", True, timeout=15))
        b.send("data_channel_msg hi")
        checker.check("UI 收到 DC 消息",
                      ui7.wait_state("messages.lastInbound.text", "hi",
                                     timeout=10))
        # 先等对端收到（脚本此刻才执行到发送），再查命令日志，避免时序竞态。
        checker.check("对端收到 DC 消息",
                      b.wait("data_channel_msg",
                             lambda e: e.get("text") == "hello",
                             timeout=10) is not None)
        checker.check("UI 发出 DC 消息",
                      ui7.has_command("data_channel_msg", {"text": "hello"}),
                      str(ui7.commands()[-5:]))
        checker.check("对端收到信令消息",
                      b.wait("signal_client.message",
                             lambda e: e.get("text") == "sig",
                             timeout=10) is not None)
        checker.check("UI 发出信令消息",
                      ui7.has_command("signal_msg", {"text": "sig"}),
                      str(ui7.commands()[-5:]))
        ui7.wait(20)
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
