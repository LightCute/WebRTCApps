#!/usr/bin/env python3
"""PC UI ↔ 板卡 UI agent 跨机（relay/auto）：远端页真机验证 + 摄像头热插拔。

板卡侧：CrossCluster 启动 cross daemon，RemoteUi 以 offscreen 跑 agent UI。
PC 侧：本地 daemon + PC UI；通过云信令通话。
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
from perf.common import remote  # noqa: E402
from ui.common import control_assert as ca  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402
from ui.common.ui_fixture import Checker  # noqa: E402
from ui.common.ui_process import UiProcess, traverse  # noqa: E402

PORT = 9939
TRANSPORT = os.environ.get("WC_TRANSPORT", "relay")


def wait_state_pred(ui, pred, timeout=30):
    deadline = time.time() + timeout
    while time.time() < deadline:
        state = ui.state()
        if pred(state):
            return state
        time.sleep(0.25)
    return {}


def remote_video_count(state):
    return len(traverse(state, "remote.videoDevices") or [])


def board_video_count(state):
    return len(traverse(state, "devices.video") or [])


def main():
    remote.BOARD_UI = os.environ.get(
        "WC_BOARD_UI", "/home/elf/wc_app/qt_console")
    cluster = CrossCluster(PORT, TRANSPORT).start()
    checker = Checker("remote_cross")
    a = None
    agent = None
    pc = None
    try:
        a = cluster.daemon("a")
        board = cluster.board
        ev_a = cluster.register(a, "rc_cross_pc")
        ev_b = cluster.register(board, "rc_cross_board")
        if ev_a is None or ev_b is None:
            fail("跨机注册失败")
        board_id = ev_b.get("id")
        print("[info] pc=%s board=%s transport=%s" %
              (ev_a.get("id"), board_id, TRANSPORT), flush=True)
        board.send("set_video_device synthetic")
        board.wait("video_device", timeout=8)

        agent = remote.RemoteUi(
            "rc_cross_agent", board.socket_path, ssh=cluster.ssh,
            env_extra={
                "WEBRTC_UI_REMOTE_AGENT": "1",
                "WEBRTC_UI_REMOTE_PAGE": "0",
                "WEBRTC_UI_REMOTE_ALLOW": "1",
                "WEBRTC_UI_ROBOT_AGENT": "1",
                "WEBRTC_ROBOT_TTY": "/dev/ttyS9",
            }, auto_connect=True)
        agent.start(["wait 120000"], exit_after_ms=180000)
        checker.check("板卡 agent 连上 daemon",
                      agent.wait_state("connection.link", "connected", 20))
        checker.check("板卡 agent 水合设备",
                      bool(wait_state_pred(
                          agent, lambda s: board_video_count(s) > 0, 20)))

        a.send("get_roster")
        if a.wait("signal_client.roster",
                  lambda e: len(e.get("peers", [])) == 2, timeout=10) is None:
            fail("跨机 roster 未收齐")
        a.send("call %d" % board_id)
        if a.wait("data_channel.state", lambda e: e.get("state") == "open",
                  timeout=25) is None:
            fail("PC DC 未打开")
        if board.wait("data_channel.state",
                      lambda e: e.get("state") == "open",
                      timeout=25) is None:
            fail("板卡 DC 未打开")

        cfg = tempfile.mkdtemp(prefix="wc_cross_pc_")
        script = [
            ca.wait(2500),
            ca.tab(4),
            ca.wait(4000),
            ca.sexpect("remote.supported", "==", "true"),
            ca.sexpect("remote.present", "==", "true"),
            ca.click("remoteRefreshButton"),
            ca.wait(2000),
            ca.select("remoteVideoDeviceCombo", "Synthetic"),
            ca.wait(2000),
            ca.sexpect("remote.status.videoDeviceId", "==", "synthetic"),
            ca.select("remoteVideoProfileCombo", "640"),
            ca.click("remoteVideoApply"),
            ca.wait(2000),
            ca.sexpect("remote.status.width", "==", "640"),
            ca.click("remoteVideoToggle"),
            ca.wait(4500),
            ca.sexpect("remote.status.videoEnabled", "==", "true"),
            ca.click("remoteVideoToggle"),
            ca.wait(4500),
            ca.sexpect("remote.status.videoEnabled", "==", "false"),
            ca.click("remoteAudioToggle"),
            ca.wait(5000),
            ca.sexpect("remote.status.audioEnabled", "==", "true"),
            ca.click("remoteAudioToggle"),
            ca.wait(5000),
            ca.sexpect("remote.status.audioEnabled", "==", "false"),
            ca.check("robotEnableCheck", True),
            ca.wait(400),
            ca.sexpect("robot.enabled", "==", "true"),
            "keydown w",
            ca.wait(700),
            "keyup w",
            ca.wait(300),
            ca.sexpect("robot.sent", ">", "0"),
            ca.check("robotEnableCheck", False),
            ca.wait(400),
            ca.sexpect("robot.enabled", "==", "false"),
            ca.wait(12000),
            "exit 0",
        ]
        pc = UiProcess("cross_pc", a.sock, server="", auto_connect=True,
                       exit_after_ms=120000,
                       env={"XDG_CONFIG_HOME": cfg})
        pc.start(script)

        # 等核心操作完成（最后一条 remote_audio_off 进入历史）。
        def core_done(state):
            history = [e.get("command") for e in
                       (traverse(state, "actions.history") or [])]
            return "remote_audio_off" in history

        checker.check("PC 远端页完成核心操作",
                      bool(wait_state_pred(pc, core_done, 60)))

        # 摄像头热插拔：unbind → 设备列表减少 → bind → 恢复。
        out = cluster.ssh.run("ls /sys/bus/usb/drivers/uvcvideo/ | "
                              "grep ':1.0$' | head -1").stdout.strip()
        if out:
            before = remote_video_count(pc.state())
            cluster.ssh.run("echo %s > /sys/bus/usb/drivers/uvcvideo/unbind"
                            % out)
            shrunk = wait_state_pred(
                pc, lambda s: remote_video_count(s) < before, 8)
            checker.check("unbind 后 PC 设备减少", bool(shrunk),
                          "before=%d now=%d" %
                          (before, remote_video_count(pc.state())))
            cluster.ssh.run("echo %s > /sys/bus/usb/drivers/uvcvideo/bind"
                            % out)
            restored = wait_state_pred(
                pc, lambda s: remote_video_count(s) >= before, 8)
            checker.check("bind 后 PC 设备恢复", bool(restored),
                          "expect>=%d now=%d" %
                          (before, remote_video_count(pc.state())))
        else:
            print("SKIP 摄像头热插拔：未找到 uvcvideo 设备", flush=True)

        rc = pc.wait(120)
        checker.check("PC UI 退出 0/5", rc in (0, 5), "rc=%s" % rc)
        ca.check_softfails(checker, "跨机", pc)
        state = pc.state()
        checker.check("跨机 supported",
                      traverse(state, "remote.supported") is True)
        checker.check("跨机档位生效",
                      traverse(state, "remote.status.width") == 640,
                      str(traverse(state, "remote.status.width")))
        checker.check("跨机视频最终关闭",
                      traverse(state, "remote.status.videoEnabled") is False)
        history = [e.get("command") for e in
                   (traverse(state, "actions.history") or [])]
        for cmd in ("remote_video_on", "remote_video_off",
                    "remote_set_video_profile", "remote_audio_on"):
            checker.check("跨机动作 %s" % cmd, cmd in history, str(history[-10:]))

        bstate = agent.state()
        checker.check("板卡视频最终关闭",
                      traverse(bstate, "video.enabled") is False,
                      str(traverse(bstate, "video.enabled")))
        checker.check("板卡档位 640",
                      traverse(bstate, "video.capture.width") == 640,
                      str(traverse(bstate, "video.capture")))
        checker.check("PC 机器人有发送",
                      (traverse(state, "robot.sent") or 0) > 0,
                      str(traverse(state, "robot")))
        checker.check("PC 看到串口已打开",
                      traverse(state, "robot.serialOpen") is True,
                      str(traverse(state, "robot")))
        checker.check("板卡串口已打开",
                      traverse(bstate, "robot.serialOpen") is True,
                      str(traverse(bstate, "robot")))

        checker.finish()
    finally:
        if pc is not None:
            if pc.proc is not None and pc.proc.poll() is None:
                pc.proc.kill()
                pc.proc.wait()
            pc.cleanup()
        if agent is not None:
            agent.stop()
        cluster.stop()


if __name__ == "__main__":
    main()
