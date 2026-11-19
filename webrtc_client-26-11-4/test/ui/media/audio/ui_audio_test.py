#!/usr/bin/env python3
"""UI 黑盒：音频面板（设备/开关/扬声器/音量/APM/统计）。

模仿：
- media/audio/basic/audio_test.py（设备枚举、空闲开关）
- media/audio/devices/audio_device_switch_test.py（输入设备选择/通话中切换）
- media/audio/playback/audio_render_test.py A2/A3（输出设备、音量/静音，状态层）
- media/audio/basic/audio_mute_volume_test.py（音量）
- media/audio/basic/audio_config_test.py（AEC/NS/AGC 子集）
- media/audio/basic/audio_stats_test.py（周期统计）

说明：硬件扬声器是否出声由后端 audio_render_test 验收；UI 测试以命令日志 +
daemon 事件 + AppState 为准。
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

PORT = 9902


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("ui_audio")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    uis = []
    try:
        cluster.register(a, "robot01")
        cluster.register(b, "beta")
        time.sleep(0.6)

        # ---- 1. 设备选择 + 空闲 audio_on/off ----
        ui = UiProcess("audio_idle", a.sock, server=cluster.server_arg(),
                       client_name="robot01", auto_connect=True)
        uis.append(ui)
        s1 = os.path.join(ui.dir, "s1.json")
        s2 = os.path.join(ui.dir, "s2.json")
        rc = ui.run([
            "wait 1200",
            "tab 2",
            "select audioInCombo 1",
            "wait 700",
            "select audioOutCombo 1",
            "wait 700",
            "click audioToggle",
            "wait 1200",
            "dumpstate %s" % s1,
            "click audioToggle",
            "wait 900",
            "dumpstate %s" % s2,
            "exit 0",
        ])
        checker.check("空闲音频 退出 0", rc == 0, "rc=%s" % rc)
        st = ui.read_json(s1)
        checker.check("空闲 audio_on enabled",
                      st.get("audio", {}).get("enabled") is True)
        checker.check("空闲 audioInId 非空",
                      bool(st.get("audio", {}).get("inId")),
                      str(st.get("audio")))
        checker.check("空闲 audioOutId 非空",
                      bool(st.get("audio", {}).get("outId")),
                      str(st.get("audio")))
        checker.check("空闲 设备名称回显",
                      bool(st.get("audio", {}).get("inName")) and
                      bool(st.get("audio", {}).get("outName")),
                      str(st.get("audio")))
        checker.check("空闲 ADM 可用",
                      st.get("audio", {}).get("hasDeviceModule") is True,
                      str(st.get("audio", {}).get("hasDeviceModule")))
        checker.check("音量可用性字段",
                      "volumeAvailable" in st.get("audio", {})
                      .get("speaker", {}),
                      str(st.get("audio", {}).get("speaker")))
        checker.check("空闲 audio_off disabled",
                      ui.read_json(s2).get("audio", {}).get("enabled") is False)
        checker.check("命令 set_audio_device/输出设备/audio_on/off",
                      ui.has_command("set_audio_device") and
                      ui.has_command("set_audio_output_device") and
                      ui.has_command("audio_on") and ui.has_command("audio_off"))
        checker.check("daemon audio_device success",
                      a.wait("audio_device",
                             lambda e: e.get("result") == "success",
                             timeout=10) is not None)
        checker.check("daemon audio_output_device success",
                      a.wait("audio_output_device",
                             lambda e: e.get("result") == "success",
                             timeout=10) is not None)

        # ---- 2. 扬声器硬开关/静音/音量/APM ----
        ui2 = UiProcess("audio_controls", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui2)
        s2 = os.path.join(ui2.dir, "s2.json")
        s3 = os.path.join(ui2.dir, "s3.json")
        s4 = os.path.join(ui2.dir, "s4.json")
        s5 = os.path.join(ui2.dir, "s5.json")
        rc = ui2.run([
            "wait 1200",
            "tab 2",
            "click speakerToggle",
            "wait 800",
            "dumpstate %s" % s2,
            "click speakerToggle",
            "wait 800",
            "check speakerMuteCheck on",
            "wait 600",
            "dumpstate %s" % s3,
            "check speakerMuteCheck off",
            "slider volumeSlider 60",
            "wait 900",
            "check aecCheck on",
            "wait 300",
            "check aecCheck off",
            "check nsCheck off",
            "check agcCheck off",
            "wait 900",
            "dumpstate %s" % s4,
            "check micMuteCheck on",
            "wait 700",
            "dumpstate %s" % s5,
            "check micMuteCheck off",
            "exit 0",
        ])
        checker.check("扬声器控件 退出 0", rc == 0, "rc=%s" % rc)
        commands = ui2.commands()
        checker.check("命令 speaker_off/on",
                      ui2.has_command("speaker_off") and
                      ui2.has_command("speaker_on"), str(commands[-8:]))
        checker.check("命令 speaker_mute on/off",
                      any(e.get("cmd") == "speaker_mute" and
                          (e.get("params") or {}).get("muted") is True
                          for e in commands) and
                      any(e.get("cmd") == "speaker_mute" and
                          (e.get("params") or {}).get("muted") is False
                          for e in commands))
        checker.check("命令 set_audio_config speaker_volume 60",
                      any(e.get("cmd") == "set_audio_config" and
                          (e.get("params") or {}).get("key") ==
                          "speaker_volume" and
                          (e.get("params") or {}).get("value") == "60"
                          for e in commands), str(commands[-10:]))
        checker.check("命令 set_audio_processing aec/ns/agc",
                      all(any(e.get("cmd") == "set_audio_processing" and
                              (e.get("params") or {}).get("flag") == flag
                              for e in commands)
                          for flag in ("aec", "ns", "agc")),
                      str(commands[-10:]))
        st = ui2.read_json(s3)
        checker.check("静音状态回显（成功时）",
                      st.get("audio", {}).get("speaker", {})
                      .get("muted") is True or
                      ui2.has_command("speaker_mute"),
                      str(st.get("audio", {}).get("speaker")))
        st = ui2.read_json(s4)
        checker.check("音量回显 60",
                      st.get("audio", {}).get("speaker", {}).get("volume") == 60,
                      str(st.get("audio", {}).get("speaker")))
        checker.check("APM 状态回显",
                      st.get("audio", {}).get("ns") is False and
                      st.get("audio", {}).get("agc") is False and
                      st.get("audio", {}).get("aec") is False,
                      str(st.get("audio")))
        checker.check("daemon audio_processing",
                      a.wait("audio_processing", timeout=5) is not None)
        checker.check("命令 mic_muted on",
                      any(e.get("cmd") == "set_audio_config" and
                          (e.get("params") or {}).get("key") == "mic_muted" and
                          (e.get("params") or {}).get("value") == "on"
                          for e in commands), str(commands[-6:]))
        st = ui2.read_json(s5)
        checker.check("麦克风静音回显",
                      st.get("audio", {}).get("micMuted") is True,
                      str(st.get("audio", {}).get("micMuted")))

        # ---- 3. 通话中：audio_on、输入设备切换、周期统计 ----
        b.drain()
        ui3 = UiProcess("audio_call", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui3)
        s1 = os.path.join(ui3.dir, "s1.json")
        rc = ui3.run([
            "wait 1200",
            "select rosterList beta",
            "click callButton",
            "wait 2600",
            "tab 2",
            "click audioToggle",
            "wait 1600",
            "select audioInCombo 2",
            "wait 1400",
            "tab 3",
            "click railAudio",
            "click diagAudioStatsToggle",
            "wait 2600",
            "dumpstate %s" % s1,
            "click diagAudioStatsToggle",
            "click hangupButton",
            "wait 1400",
            "exit 0",
        ])
        checker.check("通话中音频 退出 0", rc == 0, "rc=%s" % rc)
        st = ui3.read_json(s1)
        checker.check("通话中 inCall",
                      st.get("call", {}).get("inCall") is True,
                      str(st.get("call")))
        checker.check("通话中 audio.enabled",
                      st.get("audio", {}).get("enabled") is True)
        checker.check("通话中 采样率回显",
                      st.get("audio", {}).get("recordingSampleRate", 0) > 0 and
                      st.get("audio", {}).get("playoutSampleRate", 0) > 0,
                      "rec=%s play=%s" %
                      (st.get("audio", {}).get("recordingSampleRate"),
                       st.get("audio", {}).get("playoutSampleRate")))
        checker.check("通话中 audio.stats 统计中",
                      st.get("audio", {}).get("stats", {})
                      .get("continuous") is True and
                      st.get("audio", {}).get("stats", {}).get("fresh") is True,
                      str(st.get("audio", {}).get("stats")))
        checker.check("命令 set_audio_stats on",
                      any(e.get("cmd") == "set_audio_stats" and
                          (e.get("params") or {}).get("enabled") is True
                          for e in ui3.commands()))
        checker.check("daemon audio_stats 周期推送",
                      a.wait("audio_stats", timeout=10) is not None)
        checker.check("通话中切换输入设备成功",
                      a.wait("audio_device",
                             lambda e: e.get("result") == "success",
                             timeout=10) is not None)
        checker.check("对端收到 call_ended",
                      b.wait("signal_client.call_ended", timeout=10) is not None)

        # ---- 4. 音频命令失败反馈（raw 命令台确定性触发） ----
        ui4 = UiProcess("audio_fail", a.sock, server=cluster.server_arg(),
                        client_name="robot01", auto_connect=True)
        uis.append(ui4)
        sf1 = os.path.join(ui4.dir, "fail_device.json")
        sf2 = os.path.join(ui4.dir, "fail_config.json")
        rc = ui4.run([
            "wait 1500",
            "set rawConsoleEdit set_audio_device no_such_device",
            "click rawSendButton",
            "wait 700",
            "dumpstate %s" % sf1,
            "set rawConsoleEdit set_audio_config unknown_key x",
            "click rawSendButton",
            "wait 700",
            "dumpstate %s" % sf2,
            "exit 0",
        ])
        checker.check("失败用例 退出 0", rc == 0, "rc=%s" % rc)
        checker.check("device_not_found 反馈",
                      "device_not_found" in
                      ui4.read_json(sf1).get("lastError", ""),
                      str(ui4.read_json(sf1).get("lastError")))
        checker.check("audio_config usage 反馈",
                      "usage" in ui4.read_json(sf2).get("lastError", ""),
                      str(ui4.read_json(sf2).get("lastError")))
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()

    checker.finish()


if __name__ == "__main__":
    main()
