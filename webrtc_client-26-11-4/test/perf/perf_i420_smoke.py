#!/usr/bin/env python3
"""Verify MPP H264 encoder accepts I420 input (WEBRTC_MPP_I420=1).

Board daemon uses the synthetic I420 source, so no RGA/DMA/helper is involved.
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
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import perf_cross_params as p  # noqa: E402
from common import harness  # noqa: E402
from perf.common import remote  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888


def main():
    remote.BOARD_BIN = os.environ.get(
        "WC_BOARD_BIN", "/home/elf/wc_app/webrtc_engine_main")

    pc_env = "/tmp/wc_i420_pc.env"
    with open(pc_env, "w") as f:
        f.write(p.env_text("host"))
    harness.ENV = pc_env
    harness.LOG_DIR = "/tmp/wc_i420_pc_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    ssh = remote.Ssh()
    board_env = "/tmp/wc_i420_board.env"
    with open(board_env, "w") as f:
        f.write(p.env_text("host"))
    ssh.put(board_env, board_env)
    ssh.check("chmod 644 %s" % board_env)

    pc = harness.Daemon("i420_pc", "/tmp/wc_i420_pc.sock")
    board = remote.RemoteDaemon(
        "i420_board", "/tmp/wc_i420_board.sock", board_env, ssh=ssh,
        extra_env={
            "WEBRTC_MPP_I420": "1",
            "WEBRTC_CAPTURE_BACKEND": "webrtc",
        })
    try:
        pc.start()
        pc.connect()
        board.start()
        print("pc pid=%d board pid=%d" % (pc.proc.pid, board.pid))

        pc.send("register i420_pc %s %d" % (SERVER, PORT))
        if p.wait_event(pc, "signal_client.signed_in") is None:
            raise RuntimeError("PC signed_in failed")
        board.send("register i420_board %s %d" % (SERVER, PORT))
        ev = p.wait_event(board, "signal_client.signed_in")
        if ev is None:
            raise RuntimeError("board signed_in failed")
        bid = ev.get("id", 0)

        roster = None
        for _ in range(10):
            pc.drain()
            pc.send("get_roster")
            roster = p.wait_event(pc, "signal_client.roster", timeout=5)
            if roster and any(x.get("name") == "i420_board"
                              for x in roster.get("peers", [])):
                break
            time.sleep(0.5)
        if not roster:
            raise RuntimeError("roster has no board")

        pc_dev = p.pick_device(p.devices(pc), "synthetic")
        board_dev = p.pick_device(p.devices(board), "synthetic")
        print("pc dev=%s board dev=%s" % (pc_dev.get("id"),
                                          board_dev.get("id")))
        ok, err = p.apply_device_and_profile(pc, pc_dev["id"], 640, 480, 30)
        if not ok:
            raise RuntimeError("PC profile: " + err)
        ok, err = p.apply_device_and_profile(board, board_dev["id"],
                                             640, 480, 30)
        if not ok:
            raise RuntimeError("board profile: " + err)

        pc.send("call %d" % bid)
        for c in (pc, board):
            if p.wait_event(c, "peer_connection.state",
                            lambda e: e.get("state") == "connected",
                            25) is None:
                raise RuntimeError("not connected")
            if p.wait_event(c, "data_channel.state",
                            lambda e: e.get("state") == "open", 15) is None:
                raise RuntimeError("data channel not open")
        time.sleep(1)

        p.start_video(pc, board)
        time.sleep(2)
        ra = p.render_info(pc, "remote")
        rb = p.render_info(board, "remote")
        print("render: pc remote=%s board remote=%s" % (ra, rb))
        if (ra.get("width"), ra.get("height")) != (640, 480):
            raise RuntimeError("board->PC is not 640x480: %s" % ra)
        spc = p.snapshot(pc)
        sboard = p.snapshot(board)
        p.assert_codec(spc, "h264", "PC")
        p.assert_codec(sboard, "h264", "board")
        print("I420 encoder smoke OK")

        p.stop_video(pc, board)
        pc.send("leave")
        p.wait_event(pc, "signal_client.call_ended", timeout=10)
        p.wait_event(board, "signal_client.call_ended", timeout=10)
        print("i420 smoke ok")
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
