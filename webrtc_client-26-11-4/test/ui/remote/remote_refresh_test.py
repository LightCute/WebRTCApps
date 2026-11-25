#!/usr/bin/env python3
"""板卡本地改设备/档位后，PC 远端页必须刷新，且 PC 后续操作仍然生效。"""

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

PORT = 9941


def setup_call(cluster, a, b):
    cluster.register(a, "refresh_pc")
    cluster.register(b, "refresh_board")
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
    checker = Checker("remote_refresh")
    a = b = pc = board = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        setup_call(cluster, a, b)

        board_cfg = tempfile.mkdtemp(prefix="wc_refresh_board_")
        board = UiProcess(
            "refresh_board", b.sock, server=cluster.server_arg(),
            auto_connect=True, exit_after_ms=60000,
            env={"XDG_CONFIG_HOME": board_cfg,
                 "WEBRTC_UI_REMOTE_AGENT": "1",
                 "WEBRTC_UI_REMOTE_PAGE": "0"})
        board.start(["wait 45000", "exit 0"])
        checker.check("板卡 UI 连上",
                      board.wait_state("connection.link", "connected", 12))

        script = [
            ca.wait(3000),
            ca.tab(4),
            ca.wait(2500),
            ca.sexpect("remote.supported", "==", "true"),
            ca.sexpect("remote.status.videoDeviceId", "==", "synthetic"),
            ca.wait(6000),
            ca.sexpect("remote.status.videoDeviceId", "==", "synthetic_hd"),
            ca.select("remoteVideoDeviceCombo", "1280"),
            ca.wait(1500),
            ca.select("remoteVideoProfileCombo", "1280"),
            ca.click("remoteVideoApply"),
            ca.wait(2000),
            ca.sexpect("remote.status.width", "==", "1280"),
            "exit 0",
        ]
        pc_cfg = tempfile.mkdtemp(prefix="wc_refresh_pc_")
        pc = UiProcess("refresh_pc", a.sock, server=cluster.server_arg(),
                       auto_connect=True, exit_after_ms=60000,
                       env={"XDG_CONFIG_HOME": pc_cfg})
        pc.start(script)

        # 等 PC 完成首轮 list，然后板卡本地换设备 + 改档位。
        time.sleep(7.5)
        b.send("set_video_device synthetic_hd")
        if b.wait("video_device",
                 lambda e: e.get("result") == "success", timeout=8) is None:
            fail("板卡切设备失败")
        b.send("set_video_profile 1280 720 15")
        if b.wait("video_profile",
                 lambda e: e.get("result") == "success", timeout=8) is None:
            fail("板卡改档位失败")

        rc = pc.wait(70)
        checker.check("PC UI 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "刷新", pc)
        state = pc.state()
        ids = [d.get("id") for d in
               (traverse(state, "remote.videoDevices") or [])]
        checker.check("PC 列表含新设备", "synthetic_hd" in ids, str(ids))
        checker.check("PC 档位生效",
                      traverse(state, "remote.status.width") == 1280,
                      str(traverse(state, "remote.status")))
        history = [e.get("command") for e in
                   (traverse(state, "actions.history") or [])]
        checker.check("PC 改档位动作成功",
                      "remote_set_video_profile" in history, str(history[-8:]))
        checker.finish()
    finally:
        for ui in (pc, board):
            if ui is not None:
                if ui.proc is not None and ui.proc.poll() is None:
                    ui.proc.kill()
                    ui.proc.wait()
                ui.cleanup()
        cluster.stop()


if __name__ == "__main__":
    main()
