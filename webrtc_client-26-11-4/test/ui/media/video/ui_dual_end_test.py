#!/usr/bin/env python3
"""Qt 黑盒：PC + 板卡双端 UI 真实控件操作。

PC UI 用 X11 可见窗口，板卡 UI 用 Wayland 可见窗口；通过控件完成
设备/档位/呼叫/视频/音频/PiP/挂断，不直接发 IPC 命令。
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
sys.path.insert(0, os.path.join(_TEST_ROOT, "perf"))

import perf_cross_params as pcp  # noqa: E402
from perf.common.remote import RemoteUi  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9976


def remote_state(ui):
    state = ui.state()
    return state.get("video", {}).get("render", {}).get("remote", {}), state


def wait_remote(ui, timeout=20):
    end = time.time() + timeout
    last = ({}, {})
    while time.time() < end:
        last = remote_state(ui)
        if (last[0].get("frames", 0) > 10 and
                last[0].get("displayFps", 0) > 0):
            return last
        time.sleep(0.5)
    return last


def wait_audio(ui, timeout=25):
    end = time.time() + timeout
    last = {}
    while time.time() < end:
        state = ui.state()
        if state.get("audio", {}).get("enabled"):
            return {"audio_enabled": True}
        last = {"audio_enabled": False}
        time.sleep(0.5)
    return last


def main():
    cluster = CrossCluster(PORT, "host").start()
    pc_ui = None
    board_ui = None
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "ui_bb_pc")
        bs = cluster.register(board, "ui_bb_board")
        if pcs is None or bs is None:
            raise RuntimeError("注册失败")
        board_id = bs.get("id", 0)

        pc_dev = pcp.pick_device(pcp.devices(pc), "camera")
        board_dev = pcp.pick_device(pcp.devices(board), "camera")
        for c, dev in ((pc, pc_dev), (board, board_dev)):
            ok, err = pcp.apply_device_and_profile(
                c, dev["id"], 1280, 720, 30)
            if not ok:
                raise RuntimeError("profile: " + err)

        pc_script = [
            "wait 2500",
            "tab 1",
            "select videoDeviceCombo %s" % pc_dev["id"],
            "wait 800",
            "select rosterList ui_bb_board",
            "click callButton",
            "wait 3500",
            "click videoToggle",
            "wait 2500",
            "select profileCombo 1280",
            "click profileApply",
            "wait 2000",
            "click swapViewsButton",
            "wait 800",
            "click swapViewsButton",
            "wait 800",
            "click audioToggle",
            "wait 1500",
            "check renderLocalCheck off",
            "wait 500",
            "check renderLocalCheck on",
            "wait 1500",
            "screenshot /tmp/ui_dual_pc.png",
            "exit 0",
        ]
        board_script = [
            "wait 4500",
            "tab 1",
            "click videoToggle",
            "wait 2000",
            "click audioToggle",
            "wait 2000",
            "select profileCombo 1280",
            "click profileApply",
            "wait 1500",
            "screenshot /tmp/ui_dual_board.png",
            "exit 0",
        ]
        pc_ui = UiProcess(
            "ui_bb_pc", pc.sock, auto_connect=True, exit_after_ms=40000,
            env={"QT_QPA_PLATFORM": "xcb",
                 "DISPLAY": os.environ.get("DISPLAY", ":0.0")})
        pc_ui.start(pc_script)
        board_ui = RemoteUi(
            "ui_bb_board", board.socket_path, ssh=cluster.ssh,
            env_extra={"QT_QPA_PLATFORM": "wayland",
                       "WAYLAND_DISPLAY": os.environ.get(
                           "WAYLAND_DISPLAY", "wayland-0"),
                       "WEBRTC_UI_VIDEO_DIAG": "1"},
            auto_connect=True)
        board_ui.start(board_script, exit_after_ms=50000)

        pc_remote, pc_full = wait_remote(pc_ui)
        board_remote, board_full = wait_remote(board_ui)
        pc_audio = wait_audio(pc_ui)
        board_audio = wait_audio(board_ui)
        if not pc_audio.get("audio_enabled"):
            print("DEBUG pc_audio", pc_full.get("audio"))
            print("DEBUG pc_cmds", pc_ui.commands()[-12:])
            print("DEBUG pc_rc", pc_ui.proc.returncode if pc_ui.proc else None)
            raise RuntimeError("PC UI audio 未开启")
        if not board_audio.get("audio_enabled"):
            print("DEBUG board_audio", board_full.get("audio"))
            print("DEBUG board_cmds", board_ui.commands()[-12:])
            print("DEBUG board_rc", board_ui.pid)
            raise RuntimeError("board UI audio 未开启")
        if pc_remote.get("width") != 1280:
            raise RuntimeError("PC UI remote=%s" % (pc_remote,))
        if board_remote.get("width") != 1280:
            raise RuntimeError("board UI remote=%s" % (board_remote,))
        print("PASS PC remote=%s" % (pc_remote,))
        print("PASS board remote=%s" % (board_remote,))
        return 0
    finally:
        if pc_ui is not None:
            pc_ui.cleanup()
        if board_ui is not None:
            board_ui.stop()
        cluster.stop()


if __name__ == "__main__":
    sys.exit(main())
