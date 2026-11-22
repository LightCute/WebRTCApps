#!/usr/bin/env python3
"""PC ↔ RK3588 H.264 生命周期验证：关键帧、分辨率、video_off/on、leave/重呼。"""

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
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import perf_cross_params as p  # noqa: E402
from common import harness  # noqa: E402
from perf.common.remote import RemoteDaemon, Ssh  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888


def main():
    pc_env = "/tmp/wc_lifecycle_pc.env"
    with open(pc_env, "w") as f:
        f.write(p.env_text("host"))
    harness.ENV = pc_env
    harness.LOG_DIR = "/tmp/wc_lifecycle_pc_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    ssh = Ssh()
    board_env = "/tmp/wc_lifecycle_board.env"
    with open(board_env, "w") as f:
        f.write(p.env_text("host"))
    ssh.put(board_env, "/tmp/wc_lifecycle_board.env")
    ssh.check("chmod 644 /tmp/wc_lifecycle_board.env")

    pc = harness.Daemon("pc", "/tmp/wc_lifecycle_pc.sock")
    board = RemoteDaemon("lifecycle", "/tmp/wc_lifecycle_board.sock",
                         "/tmp/wc_lifecycle_board.env", ssh=ssh)
    try:
        pc.start()
        pc.connect()
        board.start()
        pc.send("register lc_pc %s %d" % (SERVER, PORT))
        if p.wait_event(pc, "signal_client.signed_in") is None:
            raise RuntimeError("PC signed_in 失败")
        board.send("register lc_board %s %d" % (SERVER, PORT))
        ev = p.wait_event(board, "signal_client.signed_in")
        if ev is None:
            raise RuntimeError("board signed_in 失败")
        bid = ev.get("id", 0)
        roster = None
        for _ in range(10):
            pc.drain()
            pc.send("get_roster")
            roster = p.wait_event(pc, "signal_client.roster", timeout=5)
            if roster and any(x.get("name") == "lc_board"
                              for x in roster.get("peers", [])):
                break
            time.sleep(0.5)
        if not roster:
            raise RuntimeError("roster 无 board")

        pc_dev = p.pick_device(p.devices(pc), "camera")
        board_dev = p.pick_device(p.devices(board), "camera")
        p.apply_device_and_profile(pc, pc_dev["id"], 640, 480, 30)
        p.apply_device_and_profile(board, board_dev["id"], 640, 480, 30)

        pc.send("call %d" % bid)
        for c in (pc, board):
            if p.wait_event(c, "peer_connection.state",
                            lambda e: e.get("state") == "connected",
                            25) is None:
                raise RuntimeError("未 connected" )
        time.sleep(1.5)
        p.start_video(pc, board)
        time.sleep(1)
        st = p.snapshot(pc)
        if not any("h264" in (x.get("codec") or "").lower()
                   for x in st.get("outbound_rtp", [])):
            raise RuntimeError("PC 不是 H264: %s" % st)
        print("T1 H264 video_on OK")

        for c in (pc, board):
            c.drain()
            c.send("request_keyframe")
            if p.wait_event(c, "keyframe_requested",
                            lambda e: e.get("result") == "success",
                            10) is None:
                raise RuntimeError("keyframe 失败")
        print("T2 request_keyframe OK")

        ok, err = p.apply_device_and_profile(pc, pc_dev["id"], 1280, 720, 30)
        if not ok:
            raise RuntimeError("PC 720p profile: " + err)
        ok, err = p.apply_device_and_profile(board, board_dev["id"], 1280, 720, 30)
        if not ok:
            raise RuntimeError("board 720p profile: " + err)
        time.sleep(2)
        ra = p.render_info(pc, "remote")
        rb = p.render_info(board, "remote")
        if (ra.get("width"), ra.get("height")) != (1280, 720):
            raise RuntimeError("720p board->PC 分辨率错误: %s" % ra)
        if (rb.get("width"), rb.get("height")) != (1280, 720):
            raise RuntimeError("720p PC->board 分辨率错误: %s" % rb)
        print("T3 profile 640->720 OK")
        p.apply_device_and_profile(pc, pc_dev["id"], 640, 480, 30)
        p.apply_device_and_profile(board, board_dev["id"], 640, 480, 30)

        for i in range(5):
            p.stop_video(pc, board)
            p.start_video(pc, board)
            time.sleep(0.5)
        print("T4 video_off/on x5 OK")

        pc.send("leave")
        p.wait_event(pc, "signal_client.call_ended", timeout=10)
        p.wait_event(board, "signal_client.call_ended", timeout=10)
        time.sleep(1.5)
        pc.drain(); board.drain()
        pc.send("call %d" % bid)
        if p.wait_event(pc, "signal_client.local_sdp", timeout=10) is None:
            raise RuntimeError("重呼未产生新 offer")
        for c in (pc, board):
            if p.wait_event(c, "peer_connection.state",
                            lambda e: e.get("state") == "connected",
                            25) is None:
                raise RuntimeError("重呼未 connected")
            if p.wait_event(c, "data_channel.state",
                            lambda e: e.get("state") == "open",
                            15) is None:
                raise RuntimeError("重呼 DC 未 open")
        time.sleep(1.0)
        # 重呼后显式清一次视频状态，避免旧 track/source 状态残留。
        for c in (pc, board):
            c.send("video_off")
            p.wait_event(c, "video.state",
                         lambda e: e.get("enabled") is False, 10)
        time.sleep(0.5)
        p.start_video(pc, board)
        time.sleep(1)
        st = p.snapshot(pc)
        if not any("h264" in (x.get("codec") or "").lower()
                   for x in st.get("outbound_rtp", [])):
            raise RuntimeError("重呼后不是 H264")
        print("T5 leave/重呼 H264 恢复 OK")

        print("cross lifecycle ok")
    finally:
        for d in (pc, board):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        try:
            board.stop()
        except Exception:
            pass
        try:
            pc.proc.terminate()
        except Exception:
            pass


if __name__ == "__main__":
    main()
