#!/usr/bin/env python3
"""UI 黑盒：对端 video_off 后远端渲染必须清空，且水合查询不能复活旧段。

覆盖（PC 本地信令、宿主传输、合成源）：
1. 双向 video_on：UI 的 remote/local present=true 且 displayFps>0；
2. 对端 video_off：2s 内 remote present=false，local 不受影响；
3. 模拟切页/水合（daemon 侧 get_video_render）：remote 仍为 false；
4. 对端再 video_on：remote 恢复、fps>0；
5. 本端 video_off：local 也清空（同样的停止语义）。

这是“对端关视频后窗口残留”的 UI 回归用例。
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

from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9911


def remote(state):
    return state.get("video", {}).get("render", {}).get("remote", {})


def local(state):
    return state.get("video", {}).get("render", {}).get("local", {})


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_remote_stop")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    ui = None
    try:
        cluster.register(a, "stop_a")
        ev_b = cluster.register(b, "stop_b")
        bid = (ev_b or {}).get("id", 0)
        if not bid:
            raise SystemExit("stop_b register 失败")
        for d in (a, b):
            d.send("set_video_device synthetic")
            d.wait("video_device", lambda e: e.get("result") == "success",
                   timeout=5)
        # 信令服务器注册到可路由有极短延迟，等一拍再呼叫。
        time.sleep(1.0)
        a.send("call %d" % bid)
        checker.check("呼叫已连接",
                      a.wait("peer_connection.state",
                             lambda e: e.get("state") == "connected",
                             timeout=20) is not None)

        cfg = tempfile.mkdtemp(prefix="wc_ui_stop_cfg_")
        ui = UiProcess("remote_stop", b.sock, server=cluster.server_arg(),
                       auto_connect=True, exit_after_ms=40000,
                       env={"XDG_CONFIG_HOME": cfg})
        ui.start(["wait 35000", "exit 0"])
        checker.check("UI 已连接",
                      ui.wait_until(lambda s: s.get("connection", {})
                                    .get("json") is True, 10))

        # 1) 双向开视频：先 a（b 收到远端），再 b（b 本地），避免 glare。
        a.send("video_on")
        checker.check("对端视频到达", b.wait("remote_video.started",
                                             timeout=15) is not None)
        b.send("video_on")
        checker.check("本地视频开启",
                      b.wait("video.state",
                             lambda e: e.get("enabled") is True,
                             timeout=10) is not None)
        checker.check("对端收到 b 视频",
                      a.wait("remote_video.started", timeout=15) is not None)

        def both_ready(s):
            return (remote(s).get("present") and local(s).get("present") and
                    remote(s).get("displayFps", 0) > 0 and
                    local(s).get("displayFps", 0) > 0)
        checker.check("remote/local present 且 fps>0",
                      ui.wait_until(both_ready, 10),
                      json.dumps({"r": remote(ui.state()),
                                  "l": local(ui.state())}, ensure_ascii=False))
        r_name = remote(ui.state()).get("name")
        checker.check("远端段名非空", bool(r_name), str(r_name))

        # 2) 对端 video_off：远端清空，本地保留
        a.send("video_off")
        checker.check("收到 remote_video.stopped",
                      b.wait("remote_video.stopped", timeout=15) is not None)
        checker.check("远端 2s 内清空",
                      ui.wait_until(lambda s: not remote(s).get("present"), 3))
        checker.check("本地不受影响", local(ui.state()).get("present") is True)

        # 3) 模拟切页/水合：daemon 查询必须是失败，且 UI 不被复活
        b.drain()
        b.send(json.dumps({"cmd": "get_video_render",
                           "params": {"channel": "remote"}}))
        res = b.wait("command.result",
                     lambda e: e.get("cmd") == "get_video_render", timeout=5)
        checker.check("停止后查询被拒绝",
                      res is not None and res.get("ok") is False,
                      str(res))
        time.sleep(1.2)
        checker.check("水合后远端仍为空",
                      remote(ui.state()).get("present") is False,
                      json.dumps(remote(ui.state()), ensure_ascii=False))

        # 4) 对端再开：恢复（等上一次关流的重协商收尾）
        time.sleep(2.0)
        a.send("video_on")
        checker.check("对端重开到达",
                      b.wait("remote_video.started", timeout=15) is not None)
        checker.check("远端恢复 present+fps",
                      ui.wait_until(lambda s: remote(s).get("present") and
                                    remote(s).get("displayFps", 0) > 0, 10))
        checker.check("段名复用", remote(ui.state()).get("name") == r_name,
                      "%s vs %s" % (remote(ui.state()).get("name"), r_name))

        # 5) 本端 video_off：local 清空
        b.send("video_off")
        checker.check("本地 2s 内清空",
                      ui.wait_until(lambda s: not local(s).get("present"), 3))
        b.drain()
        b.send(json.dumps({"cmd": "get_video_render",
                           "params": {"channel": "local"}}))
        res = b.wait("command.result",
                     lambda e: e.get("cmd") == "get_video_render", timeout=5)
        checker.check("本地停止后查询被拒绝",
                      res is not None and res.get("ok") is False, str(res))
    finally:
        if ui is not None:
            try:
                ui.proc.terminate()
            except Exception:
                pass
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
