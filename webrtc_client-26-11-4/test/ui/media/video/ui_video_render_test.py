#!/usr/bin/env python3
"""UI 黑盒：SHM 视频渲染（本地/远端、独立开关、stale）。

覆盖：默认开启渲染；本地/远端帧数增长；关闭开关后停止；重新开启恢复；
video_off 后本地画面清空（不再读旧 SHM 段）。
"""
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

PORT = 9906


def frames(state, channel):
    return state.get("video", {}).get("render", {}).get(channel, {}).get(
        "frames", 0)


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_video_render")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    uis = []
    try:
        cluster.register(a, "robot01")
        cluster.register(b, "beta")
        b.send("set_video_device synthetic")
        b.wait("video_device", lambda e: e.get("result") == "success",
               timeout=5)
        b.send("video_on")
        b.wait("video.state", lambda e: e.get("enabled") is True, timeout=5)

        # 干净的用户配置，保证“默认开启”可验证。
        config_dir = tempfile.mkdtemp(prefix="wc_ui_cfg_")
        ui = UiProcess("video_render", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True,
                       env={"XDG_CONFIG_HOME": config_dir})
        uis.append(ui)
        paths = {key: os.path.join(ui.dir, "%s.json" % key)
                 for key in ("s0", "s1", "s1b", "s2", "s3", "s4", "s5",
                             "s6")}
        rc = ui.run([
            "wait 1500",
            "tab 3",
            "wait 500",
            "dumpstate %s" % paths["s0"],
            "tab 1",
            "select rosterList beta",
            "click callButton",
            "wait 2600",
            "select videoDeviceCombo synthetic",
            "wait 700",
            "click videoToggle",
            "wait 4000",
            "dumpstate %s" % paths["s1"],
            "click swapViewsButton",
            "wait 700",
            "dumpstate %s" % paths["s1b"],
            "click swapViewsButton",
            "wait 400",
            "check renderLocalCheck off",
            "wait 400",
            "dumpstate %s" % paths["s2"],
            "wait 1000",
            "dumpstate %s" % paths["s3"],
            "check renderLocalCheck on",
            "wait 1800",
            "dumpstate %s" % paths["s4"],
            "check renderRemoteCheck off",
            "wait 500",
            "dumpstate %s" % paths["s5"],
            "click videoToggle",
            "wait 2500",
            "dumpstate %s" % paths["s6"],
            "exit 0",
        ])
        checker.check("渲染用例 退出 0", rc == 0, "rc=%s" % rc)

        st = ui.read_json(paths["s0"])
        render = st.get("video", {}).get("render", {})
        checker.check("默认远端渲染开启",
                      render.get("remoteEnabled") is True, str(render))
        checker.check("默认本地渲染开启",
                      render.get("localEnabled") is True, str(render))

        st = ui.read_json(paths["s1"])
        render = st.get("video", {}).get("render", {})
        checker.check("本地帧数增长", frames(st, "local") > 0, str(render))
        checker.check("远端帧数增长", frames(st, "remote") > 0, str(render))
        checker.check("本地渲染尺寸",
                      render.get("local", {}).get("width", 0) > 0,
                      str(render.get("local")))
        checker.check("远端渲染尺寸",
                      render.get("remote", {}).get("width", 0) > 0,
                      str(render.get("remote")))
        checker.check("默认主画面为远端",
                      render.get("mainChannel") == "remote", str(render))

        st = ui.read_json(paths["s1b"])
        render = st.get("video", {}).get("render", {})
        checker.check("交换后主画面为本地",
                      render.get("mainChannel") == "local", str(render))
        checker.check("交换后双通道仍渲染",
                      frames(st, "local") > 0 and frames(st, "remote") > 0,
                      str(render))

        st = ui.read_json(paths["s2"])
        render = st.get("video", {}).get("render", {})
        checker.check("关闭本地渲染", render.get("localEnabled") is False,
                      str(render))
        checker.check("关闭后本地帧清零", frames(st, "local") == 0, str(render))
        checker.check("关闭本地不影响远端", frames(st, "remote") > 0,
                      str(render))
        frozen = frames(st, "local")
        st = ui.read_json(paths["s3"])
        checker.check("关闭后本地帧不增长", frames(st, "local") == frozen,
                      str(frames(st, "local")))

        st = ui.read_json(paths["s4"])
        checker.check("重新开启本地渲染",
                      st.get("video", {}).get("render", {})
                      .get("localEnabled") is True)
        checker.check("重新开启后本地帧恢复", frames(st, "local") > 0,
                      str(st.get("video", {}).get("render", {})))

        st = ui.read_json(paths["s5"])
        render = st.get("video", {}).get("render", {})
        checker.check("关闭远端渲染", render.get("remoteEnabled") is False,
                      str(render))
        checker.check("关闭后远端帧清零", frames(st, "remote") == 0, str(render))
        checker.check("关闭远端不影响本地", frames(st, "local") > 0, str(render))

        st = ui.read_json(paths["s6"])
        local = st.get("video", {}).get("render", {}).get("local", {})
        # 约定：video_off 后清空本地 SHM 段，画面消失而不是继续显示旧帧。
        checker.check("video_off 后本地画面清空",
                      local.get("present") is False and not local.get("name"),
                      str(local))
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
