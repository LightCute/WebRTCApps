#!/usr/bin/env python3
"""板卡 UI agent ↔ 假 controller：hello/list/caps/设备/档位/开关/策略。

假 controller 通过 A daemon 的 data_channel_msg 发 rc；板卡 UI（AGENT=1、
PAGE=0）执行现有 IPC 命令并回执。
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
from ui.common.ui_fixture import Checker, Cluster  # noqa: E402
from ui.common.ui_process import UiProcess, traverse  # noqa: E402
from ui.remote.fake_peer import FakeController, parse_rc  # noqa: E402

PORT = 9936


def setup_call(cluster, a, b):
    cluster.register(a, "rc_agent_a")
    cluster.register(b, "rc_agent_b")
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


def start_agent_ui(name, sock, server, allow="1"):
    cfg = tempfile.mkdtemp(prefix="wc_agent_%s_" % name)
    env = {
        "XDG_CONFIG_HOME": cfg,
        "WEBRTC_UI_REMOTE_AGENT": "1",
        "WEBRTC_UI_REMOTE_PAGE": "0",
        "WEBRTC_UI_REMOTE_ALLOW": allow,
    }
    ui = UiProcess(name, sock, server=server, auto_connect=True,
                   exit_after_ms=120000, env=env)
    ui.start(["wait 60000", "exit 0"])
    return ui


def stop_ui(ui):
    if ui.proc is not None and ui.proc.poll() is None:
        ui.proc.kill()
        ui.proc.wait()
    ui.cleanup()


def main():
    cluster = Cluster(PORT).start()
    checker = Checker("remote_agent")
    a = b = None
    ui = None
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        setup_call(cluster, a, b)

        ui = start_agent_ui("agent", b.sock, cluster.server_arg())
        checker.check("agent UI 连上 daemon",
                      ui.wait_state("connection.link", "connected", 12))
        checker.check("agent UI 水合设备",
                      ui.wait_until(
                          lambda s: len(traverse(s, "devices.video") or []) > 0,
                          10))
        ctrl = FakeController(a)

        rc = ctrl.reply_of(ctrl.request("hello"))
        checker.check("hello ok", bool(rc and rc.get("ok")), str(rc))
        checker.check("hello allowed", bool(rc and rc.get("allowed")), str(rc))
        checker.check("hello caps", bool(rc and rc.get("caps")), str(rc))

        rc = ctrl.reply_of(ctrl.request("list"))
        ids = [d.get("id") for d in (rc or {}).get("video_devices", [])]
        checker.check("list 含 synthetic", "synthetic" in ids, str(ids))
        checker.check("list 带 status", "status" in (rc or {}), str(rc)[:200])

        rc = ctrl.reply_of(
            ctrl.request("video.caps", {"id": "synthetic"}))
        checker.check("caps formats", bool((rc or {}).get("formats")),
                      str(rc)[:200])
        checker.check("caps device_id",
                      (rc or {}).get("device_id") == "synthetic", str(rc))

        rc = ctrl.reply_of(
            ctrl.request("video.device", {"id": "synthetic"}))
        checker.check("video.device ok", bool((rc or {}).get("ok")), str(rc))
        checker.check("b 收到 video_device",
                      b.wait("video_device",
                             lambda e: e.get("result") == "success",
                             timeout=8) is not None)

        rc = ctrl.reply_of(
            ctrl.request("video.profile",
                         {"width": 640, "height": 480, "fps": 30}))
        checker.check("video.profile ok", bool((rc or {}).get("ok")), str(rc))
        checker.check("b 收到 video_profile",
                      b.wait("video_profile",
                             lambda e: e.get("result") == "success",
                             timeout=8) is not None)

        rc = ctrl.reply_of(ctrl.request("video.on"))
        checker.check("video.on ok", bool((rc or {}).get("ok")), str(rc))
        checker.check("video.on status",
                      (rc or {}).get("status", {}).get("video_enabled") is True,
                      str(rc)[:200])
        checker.check("b video.state on",
                      b.wait("video.state",
                             lambda e: e.get("enabled") is True,
                             timeout=15) is not None)

        rc = ctrl.reply_of(ctrl.request("video.off"))
        checker.check("video.off ok", bool((rc or {}).get("ok")), str(rc))
        checker.check("b video.state off",
                      b.wait("video.state",
                             lambda e: e.get("enabled") is False,
                             timeout=15) is not None)

        rc = ctrl.reply_of(ctrl.request("audio.on"))
        checker.check("audio.on ok", bool((rc or {}).get("ok")), str(rc))
        checker.check("b audio.state on",
                      b.wait("audio.state",
                             lambda e: e.get("enabled") is True,
                             timeout=15) is not None)
        rc = ctrl.reply_of(ctrl.request("audio.off"))
        checker.check("audio.off ok", bool((rc or {}).get("ok")), str(rc))
        checker.check("b audio.state off",
                      b.wait("audio.state",
                             lambda e: e.get("enabled") is False,
                             timeout=15) is not None)

        list_rc = ctrl.reply_of(ctrl.request("list")) or {}
        audio_in = list_rc.get("audio_in", [])
        if audio_in:
            target = audio_in[0].get("id")
            rc = ctrl.reply_of(
                ctrl.request("audio.in", {"id": target}))
            checker.check("audio.in ok", bool((rc or {}).get("ok")), str(rc))
            checker.check("b 收到 audio_device",
                          b.wait("audio_device",
                                 lambda e: e.get("result") == "success",
                                 timeout=8) is not None)
        else:
            print("SKIP audio.in：无录音设备", flush=True)

        rc = ctrl.reply_of(ctrl.request("bogus"))
        checker.check("未知 op unsupported",
                      (rc or {}).get("code") == "unsupported_op", str(rc))

        # 普通消息不应被 agent 回复。
        a.send("data_channel_msg plain-agent")
        leaked = a.wait(
            "data_channel_msg",
            lambda e: (parse_rc(e.get("text", "")) or {}).get("id") is not None,
            timeout=1.2)
        checker.check("普通消息无 rc 回执", leaked is None, str(leaked))
        stop_ui(ui)
        ui = None
        b.drain()

        # --- 允许开关关闭 ---
        ui = start_agent_ui("deny", b.sock, cluster.server_arg(), allow="0")
        checker.check("deny UI 连上", ui.wait_state("connection.link",
                                                    "connected", 12))
        checker.check("deny UI agentAllowed=false",
                      ui.wait_state("remote.agent.allowed", False, 8))
        ctrl = FakeController(a)
        rc = ctrl.reply_of(ctrl.request("hello"))
        checker.check("deny hello allowed=false",
                      bool(rc) and rc.get("allowed") is False, str(rc))
        rc = ctrl.reply_of(ctrl.request("list"))
        checker.check("deny list code", (rc or {}).get("code") == "denied",
                      str(rc))
        stop_ui(ui)
        ui = None

        checker.finish()
    finally:
        if ui is not None:
            stop_ui(ui)
        cluster.stop()


if __name__ == "__main__":
    main()
