#!/usr/bin/env python3
"""UI 黑盒：连接 / 注册 / 水合 / 重连。

覆盖：手动连接+注册、attach 已登录 daemon 不重注册、已登录时注册按钮禁用、
注册失败反馈、daemon 重启后 UI 自动重连并重新注册、roster 水合。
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
from ui.common.ui_fixture import Checker, Cluster, wait_for_port  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9898
PORT_DEAD = 9899


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_connect")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    spare = cluster.daemon("spare")
    uis = []
    try:
        # ---- 1. 手动连接 + 注册 ----
        sock_a = a.sock
        ui = UiProcess("connect", sock_a, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=False)
        uis.append(ui)
        state = os.path.join(ui.dir, "connect.json")
        rc = ui.run([
            "set socketEdit %s" % sock_a,
            "click connectButton",
            "wait 1000",
            "set serverEdit %s" % cluster.server_arg(),
            "set nameEdit robot01",
            "click registerButton",
            "wait 1000",
            "dumpstate %s" % state,
            "exit 0",
        ])
        checker.check("手动连接+注册 退出 0", rc == 0, "rc=%s" % rc)
        s = ui.read_json(state)
        checker.check("手动注册 signedIn",
                      s.get("connection", {}).get("signedIn") is True,
                      str(s.get("connection")))
        checker.check("手动注册 myId>0",
                      s.get("connection", {}).get("myId", 0) > 0,
                      str(s.get("connection")))
        checker.check("命令日志 register",
                      ui.has_command("register", {"name": "robot01"}))
        my_id = s.get("connection", {}).get("myId", 0)
        if my_id <= 0:
            ev = a.wait("signal_client.signed_in", timeout=0.1)
            my_id = ev.get("id", 0) if ev else 0

        # ---- 2. attach 已登录 daemon：不重注册 + roster 水合 ----
        signed = cluster.register(b, "beta")
        checker.check("beta 注册", signed is not None)
        a.drain()
        ui2 = UiProcess("attach", sock_a, server=cluster.server_arg(),
                        client_name="probe", auto_connect=True,
                        auto_register=True)
        uis.append(ui2)
        state = os.path.join(ui2.dir, "attach.json")
        rc = ui2.run(["wait 1500", "dumpstate %s" % state, "exit 0"])
        checker.check("attach 退出 0", rc == 0, "rc=%s" % rc)
        s = ui2.read_json(state)
        checker.check("attach signedIn",
                      s.get("connection", {}).get("signedIn") is True)
        checker.check("attach 名字回显 robot01",
                      s.get("connection", {}).get("name") == "robot01",
                      str(s.get("connection")))
        checker.check("attach roster 含 beta",
                      any(p.get("name") == "beta"
                          for p in s.get("roster", [])),
                      str(s.get("roster")))
        checker.check("attach 未重注册",
                      not ui2.has_command("register"),
                      str(ui2.commands()[:5]))
        checker.check("attach 拉取 roster",
                      ui2.has_command("get_roster"))
        checker.check("attach 未触发信令断开",
                      a.wait("signal_client.disconnected", timeout=0.5) is None)

        # ---- 3. 已登录时注册按钮禁用 ----
        ui3 = UiProcess("registered", sock_a, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True,
                        auto_register=False)
        uis.append(ui3)
        rc = ui3.run(["wait 1200", "click registerButton", "wait 500",
                      "exit 0"])
        checker.check("已登录注册按钮禁用 退出 0", rc == 0, "rc=%s" % rc)
        checker.check("已登录不产生 register", not ui3.has_command("register"))

        # ---- 4. 注册失败反馈（信令不可达） ----
        sock_s = spare.sock
        ui4 = UiProcess("fail", sock_s,
                        server="127.0.0.1:%d" % PORT_DEAD,
                        client_name="robot01", auto_connect=True)
        uis.append(ui4)
        state = os.path.join(ui4.dir, "fail.json")
        rc = ui4.run(["wait 1000", "click registerButton", "wait 2000",
                      "dumpstate %s" % state, "exit 0"])
        checker.check("注册失败 退出 0", rc == 0, "rc=%s" % rc)
        s = ui4.read_json(state)
        checker.check("注册失败 signedIn=false",
                      s.get("connection", {}).get("signedIn") is False)
        checker.check("注册失败 lastError=connect",
                      "connect" in s.get("lastError", ""),
                      str(s.get("lastError")))

        # ---- 5. daemon 重启后 UI 自动重连并重新注册 ----
        ui5 = UiProcess("reconnect", sock_a, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True,
                        auto_register=True,
                        extra_args=["--reconnect-delay-ms", "300"])
        uis.append(ui5)
        ui5.start(["wait 7000", "exit 0"])
        checker.check("重连前 signedIn",
                      ui5.wait_state("connection.signedIn", True, timeout=10))
        cluster.restart("a")
        checker.check("重连 socket 恢复",
                      ui5.wait_state("connection.socket", True, timeout=15))
        checker.check("重连后重新注册",
                      ui5.wait_state("connection.signedIn", True, timeout=15))
        checker.check("重连后退出 0", ui5.wait(20) == 0)
        checker.check("重连后有 register",
                      sum(1 for e in ui5.commands()
                          if e.get("cmd") == "register") >= 1,
                      str([e.get("cmd") for e in ui5.commands()]))

        # ---- 6. 注销：signedIn 清空、roster 清空 ----
        ui6 = UiProcess("logout", spare.sock, server=cluster.server_arg(),
                        client_name="gamma", auto_connect=True,
                        auto_register=True)
        uis.append(ui6)
        before = os.path.join(ui6.dir, "logout_before.json")
        after = os.path.join(ui6.dir, "logout_after.json")
        rc = ui6.run([
            "wait 1500",
            "dumpstate %s" % before,
            "click logoutButton",
            "wait 800",
            "dumpstate %s" % after,
            "exit 0",
        ])
        checker.check("注销 退出 0", rc == 0, "rc=%s" % rc)
        checker.check("注销前已登录",
                      ui6.read_json(before).get("connection", {})
                      .get("signedIn") is True)
        s = ui6.read_json(after)
        checker.check("注销后 signedIn=false",
                      s.get("connection", {}).get("signedIn") is False,
                      str(s.get("connection")))
        checker.check("注销后 roster 清空", s.get("roster") == [],
                      str(s.get("roster")))
        checker.check("注销发 signal_disconnect",
                      ui6.has_command("signal_disconnect"))

        # ---- 7. 重名注册：signal_client.error name_taken ----
        ui7 = UiProcess("nametaken", spare.sock,
                        server=cluster.server_arg(), client_name="beta",
                        auto_connect=True, auto_register=False)
        uis.append(ui7)
        state = os.path.join(ui7.dir, "nametaken.json")
        rc = ui7.run([
            "wait 1500",
            "click registerButton",
            "wait 2000",
            "dumpstate %s" % state,
            "exit 0",
        ])
        checker.check("重名注册 退出 0", rc == 0, "rc=%s" % rc)
        s = ui7.read_json(state)
        checker.check("重名注册 signedIn=false",
                      s.get("connection", {}).get("signedIn") is False)
        checker.check("重名注册 lastError=name_taken",
                      "name_taken" in s.get("lastError", ""),
                      str(s.get("lastError")))

        # ---- 8. 通话中后端 IPC 断开：调用状态标记未知 ----
        ui8 = UiProcess("unknown", sock_a, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True,
                        auto_register=True)
        uis.append(ui8)
        ui8.start([
            "wait 1500",
            "select rosterList beta",
            "click callButton",
            "wait 8000",
            "exit 0",
        ])
        checker.check("断开前进入通话",
                      ui8.wait_state("call.inCall", True, timeout=10))
        # cluster.restart() 后本地 a 仍是旧对象，要取当前实例。
        live_a = cluster.daemons["a"]
        live_a.proc.terminate()
        try:
            live_a.proc.wait(timeout=5)
        except Exception:
            live_a.proc.kill()
        checker.check("IPC 断开后通话状态未知",
                      ui8.wait_state("call.unknown", True, timeout=8))
        checker.check("IPC 断开后进入重试",
                      ui8.wait_state("connection.link", "retrying",
                                     timeout=8))
        ui8.wait(15)
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
