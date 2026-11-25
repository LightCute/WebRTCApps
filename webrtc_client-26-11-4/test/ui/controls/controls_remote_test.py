#!/usr/bin/env python3
"""远端设备页控件矩阵：成功路径 / 未通话 gating / denied 反馈 / 普通消息。

PC UI 连 A daemon，B daemon 上跑 FakeAgent 模拟板卡 agent。
"""

import json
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
from ui.remote.fake_peer import FakeAgent, parse_rc  # noqa: E402

PORT = 9938


def setup_call(cluster, a, b):
    cluster.register(a, "rc_ctl_a")
    cluster.register(b, "rc_ctl_b")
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


def new_ui(name, sock, server, script):
    cfg = tempfile.mkdtemp(prefix="wc_ctl_remote_%s_" % name)
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=90000, env={"XDG_CONFIG_HOME": cfg})
    ui.start(script)
    return ui


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("controls_remote")
    a = b = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        setup_call(cluster, a, b)

        b.send("get_audio_devices")
        in_devices = (b.wait("audio_devices", timeout=5) or {}).get(
            "devices", [])
        b.send("get_audio_output_devices")
        out_devices = (b.wait("audio_output_devices", timeout=5) or {}).get(
            "devices", [])

        agent = FakeAgent(b, "ok")
        script = [
            ca.wait(2500),
            ca.tab(4),
            ca.wait(1800),
            ca.sexpect("remote.supported", "==", "true"),
            ca.click("remoteRefreshButton"),
            ca.wait(1200),
            ca.sexpect("remote.present", "==", "true"),
            ca.select("remoteVideoDeviceCombo", "synthetic"),
            ca.wait(1200),
            ca.sexpect("remote.status.videoDeviceId", "==", "synthetic"),
            ca.select("remoteVideoProfileCombo", "640"),
            ca.click("remoteVideoApply"),
            ca.wait(1500),
            ca.sexpect("remote.status.width", "==", "640"),
            ca.sexpect("actions.last.command",
                       "==", "remote_set_video_profile"),
            ca.click("remoteVideoToggle"),
            ca.wait(2500),
            ca.sexpect("remote.status.videoEnabled", "==", "true"),
            ca.click("remoteVideoToggle"),
            ca.wait(2500),
            ca.sexpect("remote.status.videoEnabled", "==", "false"),
            ca.click("remoteAudioToggle"),
            ca.wait(3000),
            ca.sexpect("remote.status.audioEnabled", "==", "true"),
            ca.click("remoteAudioToggle"),
            ca.wait(3000),
            ca.sexpect("remote.status.audioEnabled", "==", "false"),
            ca.slider("remoteBitrateSpin", 800),
            ca.click("remoteBitrateApply"),
            ca.wait(1200),
            ca.sexpect("remote.status.bitrateKbps", "==", "800"),
            ca.slider("remoteFramerateSpin", 20),
            ca.click("remoteFramerateApply"),
            ca.wait(1200),
            ca.sexpect("remote.status.encodeFps", "==", "20"),
            ca.select("remoteDegradationCombo", "balanced"),
            ca.click("remoteDegradationApply"),
            ca.wait(1200),
            ca.sexpect("remote.status.degradation", "==", "balanced"),
            ca.click("remoteKeyframeButton"),
            ca.wait(800),
            ca.slider("remoteVolumeSlider", 55),
            ca.click("remoteVolumeApply"),
            ca.wait(1200),
            ca.sexpect("remote.status.speakerVolume", ">=", "50"),
            ca.click("remoteSpeakerMuteCheck"),
            ca.wait(1000),
            ca.sexpect("remote.status.speakerMuted", "==", "true"),
            ca.click("remoteMicMuteCheck"),
            ca.wait(1000),
            ca.sexpect("remote.status.micMuted", "==", "true"),
            ca.click("remoteSpeakerPowerCheck"),
            ca.wait(1000),
            ca.sexpect("remote.status.speakerEnabled", "==", "false"),
            ca.click("remoteAecCheck"),
            ca.wait(1800),
            ca.sexpect("actions.last.command", "==", "remote_audio_processing"),
            ca.sexpect("lastError", "==", ""),
            ca.click("remoteNsCheck"),
            ca.wait(1800),
            ca.sexpect("actions.last.command", "==", "remote_audio_processing"),
            ca.sexpect("lastError", "==", ""),
            ca.click("remoteAgcCheck"),
            ca.wait(1800),
            ca.sexpect("actions.last.command", "==", "remote_audio_processing"),
            ca.sexpect("lastError", "==", ""),
            ca.check("robotEnableCheck", True),
            ca.wait(300),
            ca.sexpect("robot.enabled", "==", "true"),
            ca.slider("robotSpeedSlider", 40),
            ca.wait(200),
            ca.sexpect("robot.speedPercent", "==", "40"),
            "keydown w",
            ca.wait(400),
            ca.sexpect("robot.sent", ">", "0"),
            "keyup w",
            ca.wait(200),
            ca.click("robotStopButton"),
            ca.wait(200),
            ca.check("robotEnableCheck", False),
            ca.wait(300),
            ca.sexpect("robot.enabled", "==", "false"),
        ]
        if in_devices:
            script += [
                ca.select("remoteAudioInCombo", "1"),
                ca.wait(1200),
                ca.sexpect("actions.last.command",
                           "==", "remote_set_audio_device"),
            ]
        if out_devices:
            script += [
                ca.select("remoteAudioOutCombo", "1"),
                ca.wait(1200),
                ca.sexpect("actions.last.command",
                           "==", "remote_set_audio_output_device"),
            ]
        script.append("exit 0")

        ui = new_ui("ok", a.sock, cluster.server_arg(), script)
        time.sleep(5)
        b.send("data_channel_msg plain-ctl")
        rc = ui.wait(90)
        checker.check("成功路径退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "成功路径", ui)
        state = ui.state()
        history = [e.get("command") for e in
                   (traverse(state, "actions.history") or [])]
        for cmd in ("remote_video_on", "remote_video_off",
                    "remote_audio_on", "remote_audio_off",
                    "remote_video_set_bitrate", "remote_video_set_framerate",
                    "remote_video_set_degradation", "remote_video_keyframe",
                    "remote_audio_set_volume", "remote_audio_speaker_mute",
                    "remote_audio_mic_mute", "remote_audio_speaker_power",
                    "remote_audio_processing"):
            checker.check("动作记录 %s" % cmd, cmd in history, str(history[-10:]))
        msgs = [m.get("text") for m in
                (traverse(state, "messages.recent") or [])]
        checker.check("普通消息仍显示", "plain-ctl" in msgs, str(msgs))
        ops = []
        for entry in ui.commands():
            if entry.get("cmd") != "data_channel_msg":
                continue
            rc_obj = parse_rc(entry.get("params", {}).get("text", ""))
            if rc_obj:
                ops.append(rc_obj.get("op", ""))
        checker.check("命令日志含 video.on", "video.on" in ops, str(ops[:10]))
        agent.stop()
        b.drain()

        # --- 未通话 gating ---
        a.send("leave")
        time.sleep(1.5)
        gate = [
            ca.wait(1200),
            ca.tab(4),
            ca.wait(700),
            ca.click("remoteRefreshButton"),
            ca.click("remoteVideoToggle"),
            ca.click("remoteVideoApply"),
            ca.click("remoteAudioToggle"),
            ca.wait(600),
            "exit 0",
        ]
        gui = new_ui("gate", a.sock, cluster.server_arg(), gate)
        rc = gui.wait(40)
        checker.check("gating 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "gating", gui)
        checker.check("gating 不发 rc", not gui.has_command("data_channel_msg"))

        # --- denied 反馈 ---
        a.send("call 2")
        if a.wait("data_channel.state", lambda e: e.get("state") == "open",
                  timeout=15) is None:
            fail("重呼后 DC 未打开")
        b.wait("data_channel.state", lambda e: e.get("state") == "open",
               timeout=15)
        agent = FakeAgent(b, "deny_ops")
        deny = [
            ca.wait(2200),
            ca.tab(4),
            ca.wait(1200),
            ca.sexpect("remote.supported", "==", "true"),
            ca.click("remoteVideoToggle"),
            ca.wait(1500),
            ca.sexpect("lastError", "!=", ""),
            ca.sexpect("actions.last.code", "==", "denied"),
            "exit 0",
        ]
        dui = new_ui("deny", a.sock, cluster.server_arg(), deny)
        rc = dui.wait(50)
        checker.check("denied 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "denied", dui)
        checker.check("denied 写入 lastError",
                      "denied" in (traverse(dui.state(), "lastError") or ""),
                      str(traverse(dui.state(), "lastError")))
        agent.stop()

        checker.finish()
    finally:
        cluster.stop()


if __name__ == "__main__":
    main()
