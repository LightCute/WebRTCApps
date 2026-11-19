#!/usr/bin/env python3
"""UI 黑盒：诊断页一次性快照与周期统计。

覆盖：一次 get_stats 填充连接/视频/音频三处切片且时间一致；视频/音频周期统计
独立开关、等待通话、收集中、关闭；命令日志。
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

PORT = 9904


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_stats")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    uis = []
    try:
        cluster.register(a, "robot01")
        cluster.register(b, "beta")
        ui = UiProcess("diag_stats", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True)
        uis.append(ui)
        s1 = os.path.join(ui.dir, "s1.json")
        s2 = os.path.join(ui.dir, "s2.json")
        s3 = os.path.join(ui.dir, "s3.json")
        s4 = os.path.join(ui.dir, "s4.json")
        rc = ui.run([
            "wait 1500",
            "select rosterList beta",
            "click callButton",
            "wait 2600",
            "tab 1",
            "click videoToggle",
            "wait 3000",
            "tab 2",
            "click audioToggle",
            "wait 3000",
            "tab 3",
            "wait 1000",
            "click diagCollectStats",
            "wait 2000",
            "dumpstate %s" % s1,
            "click diagVideoStatsToggle",
            "wait 2500",
            "dumpstate %s" % s2,
            "click diagVideoStatsToggle",
            "click diagAudioStatsToggle",
            "wait 2500",
            "dumpstate %s" % s3,
            "click diagAudioStatsToggle",
            "wait 800",
            "dumpstate %s" % s4,
            "exit 0",
        ])
        checker.check("诊断统计 退出 0", rc == 0, "rc=%s" % rc)
        st = ui.read_json(s1)
        video_snapshot = st.get("video", {}).get("snapshot", {})
        audio_snapshot = st.get("audio", {}).get("snapshot", {})
        checker.check("快照时间存在", video_snapshot.get("atMs", 0) > 0,
                      str(video_snapshot.get("atMs")))
        checker.check("视频/音频切片同一时间",
                      video_snapshot.get("atMs") == audio_snapshot.get("atMs"),
                      "%s vs %s" % (video_snapshot.get("atMs"),
                                    audio_snapshot.get("atMs")))
        checker.check("视频发送切片",
                      video_snapshot.get("outbound", {}).get("present") is True,
                      str(video_snapshot.get("outbound")))
        checker.check("音频发送切片",
                      audio_snapshot.get("outbound", {}).get("present") is True,
                      str(audio_snapshot.get("outbound")))

        st = ui.read_json(s2)
        checker.check("视频周期统计开启",
                      st.get("video", {}).get("stats", {})
                      .get("continuous") is True and
                      st.get("video", {}).get("stats", {}).get("fresh") is True,
                      str(st.get("video", {}).get("stats")))
        checker.check("音频周期统计保持关闭",
                      st.get("audio", {}).get("stats", {})
                      .get("continuous") is False,
                      str(st.get("audio", {}).get("stats")))

        st = ui.read_json(s3)
        checker.check("视频周期统计关闭",
                      st.get("video", {}).get("stats", {})
                      .get("continuous") is False)
        checker.check("音频周期统计开启",
                      st.get("audio", {}).get("stats", {})
                      .get("continuous") is True and
                      st.get("audio", {}).get("stats", {}).get("fresh") is True,
                      str(st.get("audio", {}).get("stats")))

        st = ui.read_json(s4)
        checker.check("两者都关闭",
                      st.get("video", {}).get("stats", {})
                      .get("continuous") is False and
                      st.get("audio", {}).get("stats", {})
                      .get("continuous") is False)

        commands = ui.commands()
        checker.check("命令 set_video_stats on/off",
                      any(e.get("cmd") == "set_video_stats" and
                          (e.get("params") or {}).get("enabled") is True
                          for e in commands) and
                      any(e.get("cmd") == "set_video_stats" and
                          (e.get("params") or {}).get("enabled") is False
                          for e in commands))
        checker.check("命令 set_audio_stats on/off",
                      any(e.get("cmd") == "set_audio_stats" and
                          (e.get("params") or {}).get("enabled") is True
                          for e in commands) and
                      any(e.get("cmd") == "set_audio_stats" and
                          (e.get("params") or {}).get("enabled") is False
                          for e in commands))
        checker.check("命令 get_stats", ui.has_command("get_stats"))
        checker.check("daemon video_stats 周期推送",
                      a.wait("video_stats", timeout=5) is not None)
        checker.check("daemon audio_stats 周期推送",
                      a.wait("audio_stats", timeout=5) is not None)
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
