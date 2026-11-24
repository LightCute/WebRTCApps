#!/usr/bin/env python3
"""PC <-> RK3588 smoke test using the GStreamer MPP helper capture backend.

Board daemon is started with:
  WEBRTC_CAPTURE_BACKEND=gst
  WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper.py

Verifies:
  - registration / call / data channel
  - board helper -> PC video at 1280x720 and 1920x1080
  - H264 codec on both directions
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


def _cpu_ticks(text):
    parts = text.split()
    return (int(parts[13]) + int(parts[14])) / os.sysconf("SC_CLK_TCK")


def _board_cpu(ssh, pid):
    return _cpu_ticks(ssh.check("cat /proc/%d/stat" % pid))


def _pc_cpu(pid):
    with open("/proc/%d/stat" % pid) as f:
        return _cpu_ticks(f.read())


def _board_helper_pid(ssh):
    out = ssh.check(
        "for p in /proc/[0-9]*; do c=$(cat $p/comm 2>/dev/null); "
        "a=$(tr '\\0' ' ' < $p/cmdline 2>/dev/null); "
        "case \"$c\" in mjpeg_gst*) echo ${p#/proc/}; break;; esac; "
        "if [ \"$c\" = python3 ] && echo \"$a\" | grep -q mjpeg_gst_helper.py; "
        "then echo ${p#/proc/}; break; fi; done")
    return int(out.strip()) if out.strip() else 0


def main():
    remote.BOARD_BIN = os.environ.get(
        "WC_BOARD_BIN", "/home/elf/wc_app/webrtc_engine_main")

    pc_env = "/tmp/wc_helper_pc.env"
    with open(pc_env, "w") as f:
        f.write(p.env_text("host"))
    harness.ENV = pc_env
    harness.LOG_DIR = "/tmp/wc_helper_pc_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    ssh = remote.Ssh()
    board_env = "/tmp/wc_helper_board.env"
    with open(board_env, "w") as f:
        f.write(p.env_text("host"))
    ssh.put(board_env, board_env)
    ssh.check("chmod 644 %s" % board_env)

    pc = harness.Daemon("helper_pc", "/tmp/wc_helper_pc.sock")
    board = remote.RemoteDaemon(
        "helper_board", "/tmp/wc_helper_board.sock", board_env, ssh=ssh,
        extra_env={
            "WEBRTC_CAPTURE_BACKEND": "gst",
            "WEBRTC_GST_HELPER": "/home/elf/wc_app/mjpeg_gst_helper",
            "WEBRTC_GST_DMABUF": "1",
        })
    try:
        pc.start()
        pc.connect()
        board.start()
        print("pc pid=%d board pid=%d" % (pc.proc.pid, board.pid))

        pc.send("register helper_pc %s %d" % (SERVER, PORT))
        if p.wait_event(pc, "signal_client.signed_in") is None:
            raise RuntimeError("PC signed_in failed")
        board.send("register helper_board %s %d" % (SERVER, PORT))
        ev = p.wait_event(board, "signal_client.signed_in")
        if ev is None:
            raise RuntimeError("board signed_in failed")
        bid = ev.get("id", 0)

        roster = None
        for _ in range(10):
            pc.drain()
            pc.send("get_roster")
            roster = p.wait_event(pc, "signal_client.roster", timeout=5)
            if roster and any(x.get("name") == "helper_board"
                              for x in roster.get("peers", [])):
                break
            time.sleep(0.5)
        if not roster:
            raise RuntimeError("roster has no board")

        pc_dev = p.pick_device(p.devices(pc), "synthetic")
        board_dev = p.pick_device(p.devices(board), "camera")
        ok, err = p.apply_device_and_profile(pc, pc_dev["id"], 640, 480, 30)
        if not ok:
            raise RuntimeError("PC device/profile: " + err)
        ok, err = p.apply_device_and_profile(board, board_dev["id"],
                                             1280, 720, 30)
        if not ok:
            raise RuntimeError("board device/profile: " + err)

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
        print("720p render: PC remote=%s board remote=%s" % (ra, rb))
        if (ra.get("width"), ra.get("height")) != (1280, 720):
            raise RuntimeError("board->PC is not 1280x720: %s" % ra)
        spc = p.snapshot(pc)
        sboard = p.snapshot(board)
        p.assert_codec(spc, "h264", "PC")
        p.assert_codec(sboard, "h264", "board")
        print("720p H264 OK")

        for i in range(3):
            p.stop_video(pc, board)
            p.start_video(pc, board)
            time.sleep(0.5)
        ra = p.render_info(pc, "remote")
        if (ra.get("width"), ra.get("height")) != (1280, 720):
            raise RuntimeError("in-call video_off/on failed: %s" % ra)
        print("in-call video_off/on x3 OK")

        hpid = _board_helper_pid(ssh)
        b0 = _board_cpu(ssh, board.pid)
        h0 = _board_cpu(ssh, hpid) if hpid else 0.0
        p0 = _pc_cpu(pc.proc.pid)
        t0 = time.time()
        time.sleep(5)
        dt = time.time() - t0
        b1 = _board_cpu(ssh, board.pid)
        h1 = _board_cpu(ssh, hpid) if hpid else 0.0
        p1 = _pc_cpu(pc.proc.pid)
        print("CPU 720p: board daemon %.2f core helper %.2f core pc %.2f core"
              % ((b1 - b0) / dt, (h1 - h0) / dt, (p1 - p0) / dt))

        ok, err = p.apply_device_and_profile(board, board_dev["id"],
                                             1920, 1080, 30)
        if not ok:
            raise RuntimeError("board 1080p profile: " + err)
        time.sleep(3)
        ra = p.render_info(pc, "remote")
        print("1080p render: PC remote=%s" % (ra,))
        if (ra.get("width"), ra.get("height")) != (1920, 1080):
            raise RuntimeError("board->PC is not 1920x1080: %s" % ra)
        print("1080p H264 OK")

        ok, err = p.apply_device_and_profile(board, board_dev["id"],
                                             1280, 720, 30)
        if not ok:
            raise RuntimeError("board 720p profile: " + err)
        # 降档要等 helper 重启 + 编码器重配，轮询最多 10s。
        deadline = time.time() + 10
        ra = {}
        while time.time() < deadline:
            ra = p.render_info(pc, "remote")
            if (ra.get("width"), ra.get("height")) == (1280, 720):
                break
            time.sleep(0.5)
        if (ra.get("width"), ra.get("height")) != (1280, 720):
            raise RuntimeError("board->PC back to 720p failed: %s" % ra)
        print("720p switch back OK")

        p.stop_video(pc, board)
        pc.send("leave")
        p.wait_event(pc, "signal_client.call_ended", timeout=10)
        p.wait_event(board, "signal_client.call_ended", timeout=10)
        print("cross helper smoke ok")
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
