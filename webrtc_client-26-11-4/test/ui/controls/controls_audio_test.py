#!/usr/bin/env python3
"""音频页业务控件黑盒：开关/输入输出设备/扬声器/音量/静音/处理。

成功路径 + __test_fault 失败反馈。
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

PORT = 9917


def new_ui(name, sock, server, script, checker, tag):
    cfg = tempfile.mkdtemp(prefix="wc_ctrl_%s_" % name)
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=60000, env={"XDG_CONFIG_HOME": cfg})
    ui.start(script)
    rc = ui.wait(70)
    checker.check("%s 退出 0/5" % tag, rc in (0, 5), "rc=%s" % rc)
    ca.check_softfails(checker, tag, ui)
    return ui


def main():
    cluster = ca.make_cluster(PORT).start()
    checker = Checker("controls_audio")
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    try:
        cluster.register(a, "suite_a")
        ev_b = cluster.register(b, "peer_b")
        if not ev_b:
            fail("peer_b register 失败")
        time.sleep(0.8)
        a.send("get_audio_devices")
        in_ev = a.wait("audio_devices", timeout=8) or {}
        a.send("get_audio_output_devices")
        out_ev = a.wait("audio_output_devices", timeout=8) or {}

        def alt_device(ev):
            current = ev.get("current", "")
            for dev in ev.get("devices", []):
                if dev.get("id") == current:
                    continue
                if dev.get("available") in (None, "yes"):
                    name = dev.get("name") or dev.get("id") or ""
                    if name:
                        return name
            return ""

        in_alt = alt_device(in_ev)
        out_alt = alt_device(out_ev)
        print("[audio] in_alt=%r out_alt=%r" % (in_alt, out_alt))

        a.send("get_audio_config")
        cfg = a.wait("audio_config", timeout=8) or {}
        dev = cfg.get("device", {})
        speaker_on = bool(dev.get("speaker_enabled", True))
        volume_ok = bool(dev.get("speaker_volume_available", False))
        mute_ok = bool(dev.get("speaker_mute_available", False))
        print("[audio] speaker_on=%s volume_ok=%s mute_ok=%s" %
              (speaker_on, volume_ok, mute_ok))

        script = [
            ca.wait(900),
            ca.click("audioToggle"),
            ca.wait(900),
            ca.sexpect("audio.enabled", "==", "true"),
            ca.sexpect("actions.last.command", "==", "audio_on"),
            "__DEVICES__",
            ca.click("speakerToggle"),
            ca.wait(700),
            ca.sexpect("audio.speaker.enabled", "==",
                       "false" if speaker_on else "true"),
            ca.sexpect("actions.last.command", "==",
                       "speaker_off" if speaker_on else "speaker_on"),
            "__SPEAKER_RESTORE__",
        ]
        if volume_ok:
            script += [
                ca.slider("volumeSlider", 35),
                ca.wait(900),
                ca.sexpect("audio.speaker.volume", "==", "35"),
                ca.sexpect("actions.last.command", "==", "set_audio_config"),
            ]
        if mute_ok:
            script += [
                ca.check("speakerMuteCheck", True),
                ca.wait(700),
                ca.sexpect("audio.speaker.muted", "==", "true"),
                ca.check("speakerMuteCheck", False),
                ca.wait(500),
            ]
        script += [
            ca.check("micMuteCheck", True),
            ca.wait(700),
            ca.sexpect("audio.micMuted", "==", "true"),
            ca.check("micMuteCheck", False),
            ca.wait(500),
            "__PROC__",
            ca.select("rosterList", "peer_b"),
            ca.click("callButton"),
            ca.wait(3000),
            ca.sexpect("call.inCall", "==", "true"),
            ca.sexpect("audio.enabled", "==", "true"),
            ca.click("audioToggle"),
            ca.wait(1200),
            ca.sexpect("audio.enabled", "==", "false"),
            ca.sexpect("actions.last.command", "==", "audio_off"),
            ca.click("audioToggle"),
            ca.wait(1200),
            ca.sexpect("audio.enabled", "==", "true"),
            "exit 0",
        ]
        restore_speaker = [
            ca.click("speakerToggle"),
            ca.wait(700),
        ]
        if os.environ.get("WC_SPEAKER_REENABLE_FAIL"):
            # 板卡环境：重新开启扬声器可能失败；断言失败有可见反馈。
            restore_speaker += [
                ca.sexpect("audio.speaker.enabled", "==", "false"),
                ca.sexpect("lastError", "!=", ""),
            ]
        else:
            restore_speaker += [
                ca.sexpect("audio.speaker.enabled", "==",
                           "true" if speaker_on else "false"),
            ]
        sidx = script.index("__SPEAKER_RESTORE__")
        script = script[:sidx] + restore_speaker + script[sidx + 1:]

        dev_block = []
        if in_alt:
            dev_block += [
                ca.select("audioInCombo", in_alt),
                ca.wait(900),
                ca.sexpect("actions.last.command", "==", "set_audio_device"),
            ]
        if out_alt:
            dev_block += [
                ca.select("audioOutCombo", out_alt),
                ca.wait(900),
                ca.sexpect("actions.last.command", "==",
                           "set_audio_output_device"),
            ]
        didx = script.index("__DEVICES__")
        script = script[:didx] + dev_block + script[didx + 1:]

        proc_keys = [("aec", "aecCheck", "echo_canceller", "aec"),
                     ("ns", "nsCheck", "noise_suppression", "ns"),
                     ("agc", "agcCheck", "gain_controller1", "agc")]
        processing = cfg.get("processing", {})
        proc_block = []
        restore = []
        for _, check_name, cfg_key, state_key in proc_keys:
            current = bool(processing.get(cfg_key, {})
                           .get("enabled", True))
            target = not current
            proc_block += [
                ca.check(check_name, target),
                ca.wait(600),
                ca.sexpect("audio.%s" % state_key, "==",
                           "true" if target else "false"),
                ca.sexpect("actions.last.command", "==",
                           "set_audio_processing"),
            ]
            restore.append(ca.check(check_name, current))
        idx = script.index("__PROC__")
        script = script[:idx] + proc_block + restore + [ca.wait(800)] + \
            script[idx + 1:]

        ui = new_ui("audio_ok", a.sock, cluster.server_arg(), script, checker,
                    "成功路径")
        ca.assert_command_once(checker, ui, "成功路径", "audio_off")
        if in_alt:
            ca.assert_command_once(checker, ui, "成功路径", "set_audio_device")
        if out_alt:
            ca.assert_command_once(checker, ui, "成功路径",
                                   "set_audio_output_device")
        ca.assert_command_once(checker, ui, "成功路径",
                               "speaker_off" if speaker_on else "speaker_on")
        checker.check("成功路径 audio_on ≥2", ca.command_count(ui,
                                                              "audio_on") >= 2)
        expected_cfg = 2 + (1 if volume_ok else 0)
        checker.check("成功路径 set_audio_config ≥%d" % expected_cfg,
                      ca.command_count(ui, "set_audio_config") >=
                      expected_cfg)
        checker.check("成功路径 set_audio_processing ≥3",
                      ca.command_count(ui, "set_audio_processing") >= 3)

        faults = [
            ca.wait(900),
            ca.cmdtext("__test_fault audio_switched_failed"),
            ca.wait(700),
            ca.sexpect("lastError", "!=", ""),
            ca.cmdtext("__test_fault audio_device_failed"),
            ca.wait(700),
            ca.sexpect("lastError", "!=", ""),
            ca.cmdtext("__test_fault speaker_state_failed"),
            ca.wait(700),
            ca.sexpect("lastError", "!=", ""),
            "exit 0",
        ]
        fui = new_ui("audio_fault", a.sock, cluster.server_arg(), faults,
                     checker, "失败反馈")
        checker.check("失败反馈 lastError",
                      bool(fui.state().get("lastError")),
                      str(fui.state().get("lastError")))
    finally:
        cluster.stop()
    checker.finish()


if __name__ == "__main__":
    main()
