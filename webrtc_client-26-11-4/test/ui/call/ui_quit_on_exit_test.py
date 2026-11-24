#!/usr/bin/env python3
"""UI 黑盒：关闭窗口时联动停止 daemon（--quit-daemon-on-exit）。

1. 带开关：关窗后 daemon 在 ≤3s 内退出、socket 消失；
2. 不带开关：关窗后 daemon 仍存活（回归）；
3. 通话中关窗：daemon 退出，对端收到 call_ended。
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
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9921


def ui_run(name, sock, server, extra, checker, tag):
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   extra_args=extra, exit_after_ms=20000,
                   env={"XDG_CONFIG_HOME": tempfile.mkdtemp()})
    ui.start(["wait 1200", "closewindow", "wait 400", "exit 0"])
    rc = ui.wait(25)
    checker.check("%s UI 退出" % tag, rc in (0, 5), "rc=%s" % rc)
    return ui


def wait_proc_gone(proc, timeout=3.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            return True
        time.sleep(0.1)
    return False


def main():
    checker = Checker("ui_quit_on_exit")

    # 1) 带开关：关窗停 daemon
    cluster = Cluster(PORT).start()
    try:
        a = cluster.daemon("a")
        cluster.register(a, "quit_a")
        ui_run("quit_on", a.sock, cluster.server_arg(),
               ["--quit-daemon-on-exit"], checker, "带开关")
        checker.check("带开关 daemon 退出", wait_proc_gone(a.proc, 3.0))
        checker.check("带开关 socket 清理", not os.path.exists(a.sock))
    finally:
        cluster.stop()

    # 2) 不带开关：daemon 仍存活
    cluster = Cluster(PORT + 1).start()
    try:
        a = cluster.daemon("a")
        cluster.register(a, "quit_a")
        ui_run("quit_off", a.sock, cluster.server_arg(), [], checker, "不带开关")
        time.sleep(0.5)
        checker.check("不带开关 daemon 存活",
                      a.proc.poll() is None)
    finally:
        cluster.stop()

    # 3) 通话中关窗：对端收到 call_ended，daemon 退出
    cluster = Cluster(PORT + 2).start()
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        cluster.register(a, "quit_a")
        ev_b = cluster.register(b, "quit_b")
        if not ev_b:
            fail("quit_b register 失败")
        time.sleep(1.0)
        a.send("call %d" % ev_b.get("id", 0))
        if a.wait("peer_connection.state",
                  lambda e: e.get("state") == "connected", 20) is None:
            fail("call not connected")
        ui_run("quit_call", a.sock, cluster.server_arg(),
               ["--quit-daemon-on-exit"], checker, "通话中")
        checker.check("对端收到 call_ended",
                      b.wait("signal_client.call_ended", timeout=10) is not None)
        checker.check("通话中 daemon 退出", wait_proc_gone(a.proc, 3.0))
    finally:
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
