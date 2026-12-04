#!/usr/bin/env python3
"""UI 黑盒：诊断页渲染通道、能力表、SDP/候选与原始数据。

覆盖：local/remote 渲染全字段、能力完整（含 selectable）、通话后 SDP/候选、
接口清单与状态快照。
"""
import os
import sys

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9905


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_render")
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

        ui = UiProcess("diag_render", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True)
        uis.append(ui)
        state = os.path.join(ui.dir, "render.json")
        rc = ui.run([
            "wait 1500",
            "select rosterList beta",
            "click callButton",
            "wait 2600",
            "tab 1",
            "select videoDeviceCombo synthetic",
            "wait 700",
            "click videoToggle",
            "wait 3200",
            "tab 3",
            "wait 1200",
            "dumpstate %s" % state,
            "exit 0",
        ])
        checker.check("诊断渲染 退出 0", rc == 0, "rc=%s" % rc)
        st = ui.read_json(state)
        render = st.get("video", {}).get("render", {})
        local = render.get("local", {})
        remote = render.get("remote", {})
        checker.check("local 渲染段", local.get("present") is True,
                      str(local))
        checker.check("local 格式/尺寸",
                      local.get("format") == "I420" and
                      local.get("width", 0) > 0 and
                      local.get("height", 0) > 0, str(local))
        checker.check("local 槽参数",
                      local.get("slotSize", 0) > 0 and
                      local.get("slots", 0) > 0 and
                      local.get("ready") is True, str(local))
        checker.check("remote 渲染段", remote.get("present") is True,
                      str(remote))
        checker.check("remote 格式/尺寸",
                      bool(remote.get("format")) and
                      remote.get("width", 0) > 0, str(remote))

        capabilities = st.get("video", {}).get("capabilities", [])
        checker.check("能力表非空", len(capabilities) > 0,
                      str(capabilities[:3]))
        checker.check("能力表含 selectable",
                      any(e.get("selectable") is True for e in capabilities))

        connection = st.get("connection", {})
        checker.check("本地 SDP",
                      bool(connection.get("localSdp", {}).get("sdp")) and
                      connection.get("localSdp", {}).get("type") in
                      ("offer", "answer"),
                      str(connection.get("localSdp", {}).get("type")))
        checker.check("远端 SDP",
                      connection.get("remoteSdp", {}).get("type") in
                      ("offer", "answer"),
                      str(connection.get("remoteSdp", {}).get("type")))
        checker.check("本地候选记录",
                      len(connection.get("localCandidates", [])) > 0,
                      str(len(connection.get("localCandidates", []))))
        checker.check("接口清单 43 条",
                      len(connection.get("commands", [])) == 43,
                      str(len(connection.get("commands", []))))
        checker.check("状态快照 schema",
                      st.get("schema") == 1)
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
