#!/usr/bin/env python3
"""视频页业务控件黑盒：设备/档位/开关/码率/帧率/降级/关键帧/渲染开关/交换/复制。

成功路径 + 未开视频时的 disabled gating + __test_fault 失败反馈。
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

PORT = 9916


def new_ui(name, sock, server, script, checker, tag):
    cfg = tempfile.mkdtemp(prefix="wc_ctrl_%s_" % name)
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=50000, env={"XDG_CONFIG_HOME": cfg})
    ui.start(script)
    rc = ui.wait(70)
    print("[debug] %s rc=%s cmds=%s" % (tag, rc, [e.get("cmd") for e in ui.commands()][-6:]))
    checker.check("%s 退出 0/5" % tag, rc in (0, 5), "rc=%s" % rc)
    ca.check_softfails(checker, tag, ui)
    return ui


def main():
    cluster = ca.make_cluster(PORT).start()
    checker = Checker("controls_video")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    try:
        cluster.register(a, "suite_a")
        cluster.register(b, "peer_b")
        b.send("set_video_device synthetic")
        b.wait("video_device", lambda e: e.get("result") == "success",
               timeout=5)
        b.send("video_on")
        b.wait("video.state", lambda e: e.get("enabled") is True, timeout=5)
        time.sleep(0.8)

        # --- 成功路径（空闲 → 通话中） ---
        script = [
            ca.wait(900),
            ca.select("videoDeviceCombo", "synthetic"),
            ca.wait(600),
            ca.sexpect("video.deviceId", "==", "synthetic"),
            ca.select("profileCombo", "640"),
            ca.click("profileApply"),
            ca.wait(700),
            ca.sexpect("video.capture.width", "==", "640"),
            ca.click("videoToggle"),
            ca.wait(1600),
            ca.sexpect("video.enabled", "==", "true"),
            ca.sexpect("actions.last.command", "==", "video_on"),
            ca.wait(900),
            ca.sexpect("video.render.local.present", "==", "true"),
            ca.click("copyShmButton"),
            ca.wait(400),
            ca.sexpect("lastError", "==", ""),
            ca.select("rosterList", "peer_b"),
            ca.click("callButton"),
            ca.wait(3000),
            ca.sexpect("call.inCall", "==", "true"),
            ca.wait(2500),
            ca.sexpect("video.render.remote.present", "==", "true"),
            ca.slider("bitrateSpin", 800),
            ca.click("bitrateApply"),
            ca.wait(600),
            ca.sexpect("video.encode.bitrateKbps", "==", "800"),
            ca.sexpect("actions.last.command", "==", "set_bitrate"),
            ca.slider("framerateSpin", 20),
            ca.click("framerateApply"),
            ca.wait(600),
            ca.sexpect("video.encode.fps", "==", "20"),
            ca.sexpect("actions.last.command", "==", "set_framerate"),
            ca.select("degradationCombo", "maintain_resolution"),
            ca.click("degradationApply"),
            ca.wait(600),
            ca.sexpect("video.encode.degradation", "==",
                       "maintain_resolution"),
            ca.sexpect("actions.last.command", "==", "set_degradation"),
            ca.click("keyframeButton"),
            ca.wait(600),
            ca.sexpect("actions.last.command", "==", "request_keyframe"),
            ca.sexpect("lastError", "==", ""),
            ca.click("swapViewsButton"),
            ca.wait(400),
            ca.sexpect("video.render.mainChannel", "==", "local"),
            ca.check("renderLocalCheck", False),
            ca.wait(500),
            ca.sexpect("video.render.localEnabled", "==", "false"),
            ca.check("renderLocalCheck", True),
            ca.wait(900),
            ca.sexpect("video.render.localEnabled", "==", "true"),
            ca.check("renderRemoteCheck", False),
            ca.wait(500),
            ca.sexpect("video.render.remoteEnabled", "==", "false"),
            ca.check("renderRemoteCheck", True),
            ca.wait(1500),
            ca.sexpect("video.render.remoteEnabled", "==", "true"),
            ca.sexpect("video.render.remote.present", "==", "true"),
            ca.click("hangupButton"),
            ca.wait(1500),
            "exit 0",
        ]
        ui = new_ui("video_ok", a.sock, cluster.server_arg(), script, checker,
                    "成功路径")
        for cmd, params in (
                ("set_video_device", {"id": "synthetic"}),
                ("set_video_profile", {"width": 640, "height": 480}),
                ("video_on", None),
                ("set_bitrate", {"kbps": 800}),
                ("set_framerate", {"fps": 20}),
                ("set_degradation", {"mode": "maintain_resolution"}),
                ("request_keyframe", None)):
            ca.assert_command_once(checker, ui, "成功路径", cmd, params)

        # --- 未开视频：参数控件 disabled，不产生命令 ---
        a.send("leave")
        a.send("video_off")
        time.sleep(1.2)
        gating = [
            ca.wait(900),
            ca.click("keyframeButton"),
            ca.click("bitrateApply"),
            ca.click("framerateApply"),
            ca.click("degradationApply"),
            ca.wait(600),
            "exit 0",
        ]
        gui = new_ui("video_gate", a.sock, cluster.server_arg(), gating,
                     checker, "gating")
        for cmd in ("request_keyframe", "set_bitrate", "set_framerate",
                    "set_degradation"):
            ca.assert_no_command(checker, gui, "gating", cmd)

        # --- 失败反馈：__test_fault 注入失败事件，UI 必须显示 lastError ---
        faults = [
            ca.wait(900),
            ca.cmdtext("__test_fault video_profile_failed"),
            ca.wait(600),
            ca.sexpect("lastError", "!=", ""),
            ca.cmdtext("__test_fault video_device_failed"),
            ca.wait(600),
            ca.sexpect("lastError", "!=", ""),
            "exit 0",
        ]
        fui = new_ui("video_fault", a.sock, cluster.server_arg(), faults,
                     checker, "失败反馈")
        checker.check("失败反馈 lastError",
                      bool(fui.state().get("lastError")),
                      str(fui.state().get("lastError")))
    finally:
        cluster.stop()
    checker.finish()


if __name__ == "__main__":
    main()
