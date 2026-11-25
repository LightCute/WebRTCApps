#!/usr/bin/env python3
"""PC ↔ 板卡 H265 双向：PC libx265 编 + FFmpeg 解，板卡 MPP 编/解。

覆盖 1280x720@30 与 2592x1944@30，检查双方 codec=H265、分辨率与解码帧。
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

from common.harness import fail  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402

PORT = 9962


def video_stats(client):
    client.drain()
    client.send("get_stats")
    return client.wait("stats", timeout=10) or {}


def entries(stats, key):
    return [(s.get("codec"), s.get("frame_width"), s.get("frame_height"),
             s.get("frames_decoded"), s.get("frames_encoded"))
            for s in stats.get(key, []) if s.get("kind") == "video"]


def pick_camera(client):
    client.send("get_video_devices")
    devices = (client.wait("video_devices", timeout=10) or {}).get("devices", [])
    real = [d for d in devices if not d.get("synthetic")]
    return real[0]["id"] if real else "synthetic"


def main():
    os.environ.pop("WEBRTC_VIDEO_CODEC", None)
    transport = os.environ.get("WC_TRANSPORT", "relay")
    cluster = CrossCluster(PORT, transport).start()
    try:
        a = cluster.daemon("a")
        board = cluster.board
        ra = cluster.register(a, "h265_cross_pc")
        rb = cluster.register(board, "h265_cross_board")
        if ra is None or rb is None:
            fail("注册失败")
        pc_dev = pick_camera(a)
        board_dev = pick_camera(board)
        print("devices", pc_dev, board_dev, flush=True)
        a.send("set_video_device %s" % pc_dev)
        a.wait("video_device", timeout=10)
        board.send("set_video_device %s" % board_dev)
        board.wait("video_device", timeout=10)
        for d in (a, board):
            d.send("video_on")
            d.wait("video.state", lambda e: e.get("enabled") is True,
                   timeout=20)
        a.send("get_roster")
        a.wait("signal_client.roster",
               lambda e: len(e.get("peers", [])) == 2, timeout=10)
        a.send("call %d" % rb["id"])
        if a.wait("data_channel.state",
                  lambda e: e.get("state") == "open", timeout=25) is None:
            fail("PC DC 未打开")
        if board.wait("data_channel.state",
                      lambda e: e.get("state") == "open", timeout=25) is None:
            fail("板卡 DC 未打开")

        for w, h, fps in ((1280, 720, 30), (2592, 1944, 30)):
            for d in (a, board):
                d.send("set_video_profile %d %d %d" % (w, h, fps))
                d.wait("video_profile", timeout=12)
            time.sleep(6)
            sa = video_stats(a)
            sb = video_stats(board)
            pc_out = entries(sa, "outbound_rtp")
            pc_in = entries(sa, "inbound_rtp")
            b_out = entries(sb, "outbound_rtp")
            b_in = entries(sb, "inbound_rtp")
            print("%dx%d PC out=%s in=%s board out=%s in=%s" %
                  (w, h, pc_out, pc_in, b_out, b_in), flush=True)
            for codec, _, _, decoded, _ in pc_in + b_in:
                if "H265" not in (codec or ""):
                    fail("inbound 不是 H265: %s" % (pc_in + b_in))
                if decoded <= 0:
                    fail("没有解码帧: %s" % (pc_in + b_in))
            if not any(ww == w and hh == h for _, ww, hh, _, _ in pc_in):
                fail("PC 入分辨率不符 %dx%d: %s" % (w, h, pc_in))
            if not any(ww == w and hh == h for _, ww, hh, _, _ in b_in):
                fail("板卡入分辨率不符 %dx%d: %s" % (w, h, b_in))
        print("PASS H265 cross %s" % transport, flush=True)
    finally:
        cluster.stop()


if __name__ == "__main__":
    main()
