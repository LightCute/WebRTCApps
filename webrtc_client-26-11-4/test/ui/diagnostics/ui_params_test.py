#!/usr/bin/env python3
"""UI 黑盒：诊断页参数拉取与更新时间。

覆盖：打开诊断页自动拉取全部单次查询、刷新全部、各域 paramsAtMs、接口清单、
未连接时的空状态。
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
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9903


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_params")
    a = cluster.daemon("a")
    uis = []
    try:
        cluster.register(a, "robot01")
        time.sleep(0.5)

        ui = UiProcess("diag_params", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True)
        uis.append(ui)
        s1 = os.path.join(ui.dir, "s1.json")
        s2 = os.path.join(ui.dir, "s2.json")
        rc = ui.run([
            "wait 1500",
            "tab 3",
            "wait 1500",
            "dumpstate %s" % s1,
            "click diagRefreshAll",
            "wait 1500",
            "dumpstate %s" % s2,
            "exit 0",
        ])
        checker.check("诊断参数 退出 0", rc == 0, "rc=%s" % rc)
        st = ui.read_json(s1)
        checker.check("打开诊断页 tab=3", st.get("ui", {}).get("tab") == 3,
                      str(st.get("ui")))
        checker.check("连接参数时间戳",
                      st.get("connection", {}).get("paramsAtMs", 0) > 0,
                      str(st.get("connection", {}).get("paramsAtMs")))
        checker.check("视频参数时间戳",
                      st.get("video", {}).get("paramsAtMs", 0) > 0,
                      str(st.get("video", {}).get("paramsAtMs")))
        checker.check("音频参数时间戳",
                      st.get("audio", {}).get("paramsAtMs", 0) > 0,
                      str(st.get("audio", {}).get("paramsAtMs")))
        checker.check("接口清单 41 条",
                      len(st.get("connection", {}).get("commands", [])) == 41,
                      str(len(st.get("connection", {}).get("commands", []))))

        st2 = ui.read_json(s2)
        checker.check("刷新全部后时间戳前进",
                      st2.get("connection", {}).get("paramsAtMs", 0) >=
                      st.get("connection", {}).get("paramsAtMs", 0) and
                      st2.get("video", {}).get("paramsAtMs", 0) >=
                      st.get("video", {}).get("paramsAtMs", 0) and
                      st2.get("audio", {}).get("paramsAtMs", 0) >=
                      st.get("audio", {}).get("paramsAtMs", 0))
        for cmd in ("peer_connection_status", "get_ice_config", "get_stats",
                    "get_video_status", "get_video_devices",
                    "get_audio_status", "get_audio_config",
                    "get_audio_devices", "get_audio_output_devices",
                    "get_video_render"):
            checker.check("刷新全部含 %s" % cmd, ui.has_command(cmd))

        # 未连接时诊断页为空状态，不报错。
        ui2 = UiProcess("diag_empty", "/tmp/wc_absent_%d.sock" % PORT,
                        client_name="probe", auto_connect=False)
        uis.append(ui2)
        empty = os.path.join(ui2.dir, "empty.json")
        rc = ui2.run(["wait 300", "tab 3", "wait 300",
                      "dumpstate %s" % empty, "exit 0"])
        checker.check("未连接空状态 退出 0", rc == 0, "rc=%s" % rc)
        st = ui2.read_json(empty)
        checker.check("未连接 paramsAtMs=0",
                      st.get("connection", {}).get("paramsAtMs", -1) == 0 and
                      st.get("video", {}).get("paramsAtMs", -1) == 0 and
                      st.get("audio", {}).get("paramsAtMs", -1) == 0,
                      str(st.get("connection", {}).get("paramsAtMs")))
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
