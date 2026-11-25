#!/usr/bin/env python3
"""本端视频关时仍应接收远端视频（caller 需要 recvonly video transceiver）。"""

import json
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

from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9965


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_remote_receive")
    ui = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        cluster.register(a, "recv_pc")
        cluster.register(b, "recv_peer")
        b.send("set_video_device synthetic")
        b.wait("video_device", lambda e: e.get("result") == "success",
               timeout=5)
        b.send("video_on")
        b.wait("video.state", lambda e: e.get("enabled") is True, timeout=10)

        cfg = tempfile.mkdtemp(prefix="wc_recv_")
        state_path = os.path.join(cfg, "state.json")
        ui = UiProcess("recv", a.sock, server=cluster.server_arg(),
                       auto_connect=True, exit_after_ms=30000,
                       env={"XDG_CONFIG_HOME": cfg})
        ui.start([
            "wait 1500",
            "tab 1",
            "wait 700",
            "select rosterList recv_peer",
            "click callButton",
            "wait 7000",
            "dumpstate %s" % state_path,
            "exit 0",
        ])
        rc = ui.wait(45)
        checker.check("退出 0", rc in (0, 5), "rc=%s" % rc)
        state = json.load(open(state_path))
        remote = state.get("video", {}).get("render", {}).get("remote", {})
        local = state.get("video", {}).get("render", {}).get("local", {})
        checker.check("远端渲染已接入", remote.get("present") is True,
                      str(remote))
        checker.check("远端渲染 ready", remote.get("ready") is True,
                      str(remote))
        checker.check("远端帧数增长", (remote.get("frames") or 0) > 0,
                      str(remote.get("frames")))
        checker.check("本端视频保持关闭", local.get("present") is False,
                      str(local))
        checker.finish()
    finally:
        if ui is not None:
            ui.cleanup()
        cluster.stop()


if __name__ == "__main__":
    main()
