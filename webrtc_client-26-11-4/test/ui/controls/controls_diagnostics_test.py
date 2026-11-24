#!/usr/bin/env python3
"""诊断页业务控件黑盒：刷新全部/抓取快照/视频与音频周期统计/复制快照。"""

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

from ui.common import control_assert as ca  # noqa: E402
from ui.common.ui_fixture import Checker  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9918


def new_ui(name, sock, server, script, checker, tag):
    cfg = tempfile.mkdtemp(prefix="wc_ctrl_%s_" % name)
    ui = UiProcess(name, sock, server=server, auto_connect=True, tab=3,
                   exit_after_ms=45000, env={"XDG_CONFIG_HOME": cfg})
    ui.start(script)
    rc = ui.wait(55)
    checker.check("%s 退出 0/5" % tag, rc in (0, 5), "rc=%s" % rc)
    ca.check_softfails(checker, tag, ui)
    return ui


def main():
    cluster = ca.make_cluster(PORT).start()
    checker = Checker("controls_diagnostics")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    try:
        cluster.register(a, "suite_a")
        cluster.register(b, "peer_b")
        time.sleep(0.8)

        script = [
            ca.wait(900),
            ca.select("rosterList", "peer_b"),
            ca.click("callButton"),
            ca.wait(3000),
            ca.sexpect("call.inCall", "==", "true"),
            ca.click("videoToggle"),
            ca.wait(1500),
            ca.sexpect("video.enabled", "==", "true"),
            ca.tab(3),
            ca.wait(600),
            ca.click("diagRefreshAll"),
            ca.wait(1500),
            ca.sexpect("video.paramsAtMs", "!=", "0"),
            ca.sexpect("audio.paramsAtMs", "!=", "0"),
            ca.sexpect("connection.paramsAtMs", "!=", "0"),
            ca.click("diagCollectStats"),
            ca.wait(1500),
            ca.sexpect("video.snapshot.atMs", "!=", "0"),
            ca.click("diagVideoStatsToggle"),
            ca.wait(1800),
            ca.sexpect("video.stats.continuous", "==", "true"),
            ca.click("diagAudioStatsToggle"),
            ca.wait(1800),
            ca.sexpect("audio.stats.continuous", "==", "true"),
            ca.click("diagCopyAll"),
            ca.wait(500),
            ca.sexpect("lastError", "==", ""),
            "exit 0",
        ]
        ui = new_ui("diag_ok", a.sock, cluster.server_arg(), script, checker,
                    "成功路径")
        checker.check("成功路径 get_stats ≥1",
                      ca.command_count(ui, "get_stats") >= 1)
        ca.assert_command_once(checker, ui, "成功路径", "set_video_stats")
        ca.assert_command_once(checker, ui, "成功路径", "set_audio_stats")
        for cmd in ("get_video_status", "get_video_devices", "get_audio_config",
                    "get_audio_devices", "get_video_render"):
            checker.check("成功路径 刷新发 %s" % cmd, ca.has_command(ui, cmd))
    finally:
        cluster.stop()
    checker.finish()


if __name__ == "__main__":
    main()
