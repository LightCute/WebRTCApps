#!/usr/bin/env python3
"""UI 黑盒：视频面板（设备/档位/开关/参数/统计/渲染占位）。

模仿：
- media/video/basic/video_test.py（空闲开关）
- media/video/basic/video_toggle_test.py（通话中开关）
- media/video/basic/video_params_test.py（码率/帧率/降级）
- media/video/devices/video_device_test.py（设备选择）
- media/video/devices/video_profile_test.py（能力→档位）
- media/video/basic/video_stats_test.py（周期统计/关键帧）
- media/video/rendering/shm_local_render_test.py（local 段）
- media/video/rendering/shm_render_test.py（remote 段，状态层）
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

PORT = 9901


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_video")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    uis = []
    try:
        cluster.register(a, "robot01")
        cluster.register(b, "beta")
        time.sleep(0.6)

        # ---- 1. 空闲：设备/档位/开关/本地渲染 ----
        ui = UiProcess("video_idle", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True)
        uis.append(ui)
        s1 = os.path.join(ui.dir, "s1.json")
        s2 = os.path.join(ui.dir, "s2.json")
        rc = ui.run([
            "wait 1200",
            "tab 1",
            "select videoDeviceCombo synthetic",
            "wait 900",
            "select profileCombo 640",
            "click profileApply",
            "wait 600",
            "click videoToggle",
            "wait 1800",
            "dumpstate %s" % s1,
            "click videoToggle",
            "wait 1200",
            "dumpstate %s" % s2,
            "exit 0",
        ])
        checker.check("空闲视频 退出 0", rc == 0, "rc=%s" % rc)
        st = ui.read_json(s1)
        checker.check("空闲 video_on enabled",
                      st.get("video", {}).get("enabled") is True)
        checker.check("空闲 local 渲染段",
                      st.get("video", {}).get("render", {})
                      .get("local", {}).get("present") is True,
                      str(st.get("video", {}).get("render")))
        st = ui.read_json(s2)
        checker.check("空闲 video_off disabled",
                      st.get("video", {}).get("enabled") is False)
        checker.check("空闲 local 停止",
                      st.get("video", {}).get("render", {})
                      .get("local", {}).get("ready") is False)
        commands = ui.commands()
        checker.check("命令 set_video_device synthetic",
                      ui.has_command("set_video_device", {"id": "synthetic"}))
        checker.check("命令 set_video_profile 640",
                      any(e.get("cmd") == "set_video_profile" and
                          (e.get("params") or {}).get("width") == 640
                          for e in commands), str(commands[-5:]))
        checker.check("命令 video_on/off",
                      ui.has_command("video_on") and ui.has_command("video_off"))
        checker.check("daemon video_device success",
                      a.wait("video_device",
                             lambda e: e.get("result") == "success",
                             timeout=5) is not None)
        checker.check("daemon video_profile success",
                      a.wait("video_profile",
                             lambda e: e.get("result") == "success",
                             timeout=5) is not None)

        # ---- 2. 通话中：开关、参数、统计、关键帧 ----
        ui2 = UiProcess("video_call", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui2)
        s1 = os.path.join(ui2.dir, "s1.json")
        s2 = os.path.join(ui2.dir, "s2.json")
        b.drain()
        rc = ui2.run([
            "wait 1200",
            "select rosterCombo beta",
            "click callButton",
            "wait 2600",
            "tab 1",
            "click videoToggle",
            "wait 3200",
            "dumpstate %s" % s1,
            "slider bitrateSpin 800",
            "click bitrateApply",
            "wait 600",
            "slider framerateSpin 15",
            "click framerateApply",
            "wait 600",
            "select degradationCombo balanced",
            "click degradationApply",
            "wait 600",
            "tab 3",
            "click railVideo",
            "click diagVideoStatsToggle",
            "wait 2600",
            "click diagKeyframe",
            "wait 800",
            "dumpstate %s" % s2,
            "click diagVideoStatsToggle",
            "tab 1",
            "click videoToggle",
            "wait 2200",
            "click hangupButton",
            "wait 1400",
            "exit 0",
        ])
        checker.check("通话中视频 退出 0", rc == 0, "rc=%s" % rc)
        st = ui2.read_json(s1)
        checker.check("通话中 video_on enabled",
                      st.get("video", {}).get("enabled") is True)
        checker.check("通话中 local 渲染段",
                      st.get("video", {}).get("render", {})
                      .get("local", {}).get("present") is True)
        checker.check("对端收到 remote_video.started",
                      b.wait("remote_video.started", timeout=5) is not None)
        commands = ui2.commands()
        checker.check("命令 set_bitrate 800",
                      ui2.has_command("set_bitrate", {"kbps": 800}),
                      str(commands[-8:]))
        checker.check("命令 set_framerate 15",
                      ui2.has_command("set_framerate", {"fps": 15}))
        checker.check("命令 set_degradation balanced",
                      ui2.has_command("set_degradation",
                                      {"mode": "balanced"}))
        checker.check("命令 set_video_stats on",
                      any(e.get("cmd") == "set_video_stats" and
                          (e.get("params") or {}).get("enabled") is True
                          for e in commands))
        checker.check("daemon video_stats 周期推送",
                      a.wait("video_stats", timeout=10) is not None)
        checker.check("命令 request_keyframe",
                      ui2.has_command("request_keyframe"))
        checker.check("daemon keyframe success",
                      a.wait("keyframe_requested",
                             lambda e: e.get("result") == "success",
                             timeout=10) is not None)
        st = ui2.read_json(s2)
        checker.check("state video.stats 统计中",
                      st.get("video", {}).get("stats", {})
                      .get("continuous") is True and
                      st.get("video", {}).get("stats", {}).get("fresh") is True,
                      str(st.get("video", {}).get("stats")))
        checker.check("对端收到 remote_video.stopped",
                      b.wait("remote_video.stopped", timeout=10) is not None)

        # ---- 3. 远端渲染段：B 发视频，A 的 UI 显示 remote 段 ----
        b.send("set_video_device synthetic")
        b.wait("video_device", lambda e: e.get("result") == "success", timeout=5)
        b.send("video_on")
        b.wait("video.state", lambda e: e.get("enabled") is True, timeout=5)
        ui3 = UiProcess("video_remote", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui3)
        s = os.path.join(ui3.dir, "remote.json")
        rc = ui3.run([
            "wait 1200",
            "select rosterCombo beta",
            "click callButton",
            "wait 3200",
            "tab 1",
            "click videoToggle",
            "wait 3800",
            "dumpstate %s" % s,
            "exit 0",
        ])
        checker.check("远端渲染 退出 0", rc == 0, "rc=%s" % rc)
        st = ui3.read_json(s)
        checker.check("远端 remote 渲染段",
                      st.get("video", {}).get("render", {})
                      .get("remote", {}).get("present") is True,
                      str(st.get("video", {}).get("render")))
        checker.check("daemon remote_video.started",
                      a.wait("remote_video.started", timeout=8) is not None)
        b.send("leave")
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
