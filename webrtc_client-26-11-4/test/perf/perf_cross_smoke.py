#!/usr/bin/env python3
"""PC ↔ RK3588 板卡跨机冒烟：注册、通话、DC 消息、挂断。

用法：
  python3 test/perf/perf_cross_smoke.py [--transport host|relay]
默认 host（同 LAN 直连）。
"""

import argparse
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

from common import harness  # noqa: E402
from perf.common.remote import RemoteDaemon, Ssh  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888


def env_text(transport):
    return (
        "WEBRTC_SERVER=%s\n"
        "WEBRTC_SERVER_PORT=%d\n"
        "WEBRTC_STUN=stun:stun.l.google.com:19302\n"
        "WEBRTC_TURN_SERVER=turn:120.79.210.6:3478\n"
        "WEBRTC_TURN_USER=test\n"
        "WEBRTC_TURN_PASSWORD=123\n"
        "ICE_TRANSPORTS=%s\n"
        "WEBRTC_MIN_PORT=49152\n"
        "WEBRTC_MAX_PORT=65535\n" % (SERVER, PORT, transport))


def wait_event(client, event, pred=None, timeout=20):
    return client.wait(event, pred, timeout) is not None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    args = ap.parse_args()

    pc_env = "/tmp/wc_cross_pc.env"
    with open(pc_env, "w") as f:
        f.write(env_text(args.transport))
    harness.ENV = pc_env
    harness.LOG_DIR = "/tmp/wc_cross_pc_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    ssh = Ssh()
    board_env = "/tmp/wc_cross_board.env"
    with open("/tmp/wc_cross_board.env", "w") as f:
        f.write(env_text(args.transport))
    ssh.put("/tmp/wc_cross_board.env", board_env)
    ssh.check("chmod 644 %s" % board_env)

    pc = harness.Daemon("pc", "/tmp/wc_cross_pc.sock")
    board = RemoteDaemon("board", "/tmp/wc_cross_board.sock", board_env, ssh=ssh)
    try:
        pc.start()
        pc.connect()
        board.start()
        print("pc pid=%d board pid=%d" % (pc.proc.pid, board.pid))

        pc.send("register cross_pc %s %d" % (SERVER, PORT))
        if not wait_event(pc, "signal_client.signed_in"):
            raise RuntimeError("PC 未 signed_in")
        board.send("register cross_board %s %d" % (SERVER, PORT))
        ev = board.wait("signal_client.signed_in", timeout=20)
        if ev is None:
            raise RuntimeError("板卡未 signed_in")
        board_id = ev.get("id", 0)

        roster = None
        for _ in range(10):
            pc.send("get_roster")
            ev = pc.wait("signal_client.roster", timeout=5)
            if ev and any(p.get("name") == "cross_board"
                          for p in ev.get("peers", [])):
                roster = ev
                break
            time.sleep(0.5)
        if roster is None:
            raise RuntimeError("PC roster 未出现板卡")

        pc.send("call %d" % board_id)
        if not wait_event(pc, "peer_connection.state",
                          lambda e: e.get("state") == "connected", 25):
            raise RuntimeError("PC 未 connected")
        if not wait_event(board, "peer_connection.state",
                          lambda e: e.get("state") == "connected", 25):
            raise RuntimeError("板卡未 connected")
        print("connected: PC ↔ board (%s)" % args.transport)

        if not wait_event(pc, "data_channel.state",
                          lambda e: e.get("state") == "open", 15):
            raise RuntimeError("PC DC 未 open")
        if not wait_event(board, "data_channel.state",
                          lambda e: e.get("state") == "open", 15):
            raise RuntimeError("板卡 DC 未 open")

        pc.send("data_channel_msg cross-hello")
        if not wait_event(board, "data_channel_msg",
                          lambda e: e.get("text") == "cross-hello", 10):
            raise RuntimeError("板卡未收到 DC 消息")
        print("data channel message delivered")

        pc.send("leave")
        if not wait_event(pc, "signal_client.call_ended", timeout=10):
            raise RuntimeError("PC 未 call_ended")
        if not wait_event(board, "signal_client.call_ended", timeout=10):
            raise RuntimeError("板卡未 call_ended")
        print("cross smoke ok")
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
