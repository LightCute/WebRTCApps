#!/usr/bin/env python3
"""PC ↔ 板卡 H265 双向：PC libx265 编 + FFmpeg 解，板卡 MPP 编/解。

覆盖 1280x720@30 与 2592x1944@30，检查双方 codec=H265、分辨率与解码帧。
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


def frames(stats, key, field):
    return sum((s.get(field) or 0) for s in stats.get(key, [])
               if s.get("kind") == "video")


def pick_camera(client):
    client.send("get_video_devices")
    devices = (client.wait("video_devices", timeout=10) or {}).get("devices", [])
    real = [d for d in devices if not d.get("synthetic")]
    return real[0]["id"] if real else "synthetic"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--profiles", default="1280x720@30,1920x1080@30")
    ap.add_argument("--transport", choices=["host", "relay"], default=None)
    ap.add_argument("--hold", type=float, default=6.0)
    ap.add_argument("--min-fps", type=float, default=0.0,
                    help="双向 decoded/encoded 最低 fps，0=只记录")
    args = ap.parse_args()
    os.environ.pop("WEBRTC_VIDEO_CODEC", None)
    transport = args.transport or os.environ.get("WC_TRANSPORT", "relay")
    profiles = []
    for item in args.profiles.split(","):
        wh, pfps = item.split("@")
        pw, ph = [int(x) for x in wh.split("x")]
        profiles.append((pw, ph, int(pfps)))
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

        for w, h, fps in profiles:
            for d in (a, board):
                d.send("set_video_profile %d %d %d" % (w, h, fps))
                d.wait("video_profile", timeout=12)
            time.sleep(2)
            s0a = video_stats(a)
            s0b = video_stats(board)
            time.sleep(args.hold)
            sa = video_stats(a)
            sb = video_stats(board)
            pc_out = entries(sa, "outbound_rtp")
            pc_in = entries(sa, "inbound_rtp")
            b_out = entries(sb, "outbound_rtp")
            b_in = entries(sb, "inbound_rtp")
            fps_pc_out = (frames(sa, "outbound_rtp", "frames_encoded") -
                          frames(s0a, "outbound_rtp", "frames_encoded")) / args.hold
            fps_pc_in = (frames(sa, "inbound_rtp", "frames_decoded") -
                         frames(s0a, "inbound_rtp", "frames_decoded")) / args.hold
            fps_b_out = (frames(sb, "outbound_rtp", "frames_encoded") -
                         frames(s0b, "outbound_rtp", "frames_encoded")) / args.hold
            fps_b_in = (frames(sb, "inbound_rtp", "frames_decoded") -
                        frames(s0b, "inbound_rtp", "frames_decoded")) / args.hold
            print("%dx%d fps pc_out=%.1f pc_in=%.1f b_out=%.1f b_in=%.1f "
                  "PC out=%s in=%s board out=%s in=%s" %
                  (w, h, fps_pc_out, fps_pc_in, fps_b_out, fps_b_in,
                   pc_out, pc_in, b_out, b_in), flush=True)
            for codec, _, _, decoded, _ in pc_in + b_in:
                if "H265" not in (codec or ""):
                    fail("inbound 不是 H265: %s" % (pc_in + b_in))
                if decoded <= 0:
                    fail("没有解码帧: %s" % (pc_in + b_in))
            if not any(ww == w and hh == h for _, ww, hh, _, _ in pc_in):
                fail("PC 入分辨率不符 %dx%d: %s" % (w, h, pc_in))
            if not any(ww == w and hh == h for _, ww, hh, _, _ in b_in):
                fail("板卡入分辨率不符 %dx%d: %s" % (w, h, b_in))
            if args.min_fps > 0:
                for name, value in (("pc_out", fps_pc_out),
                                    ("pc_in", fps_pc_in),
                                    ("board_out", fps_b_out),
                                    ("board_in", fps_b_in)):
                    if value < args.min_fps:
                        fail("%dx%d %s fps 低于 %.1f: %.1f" %
                             (w, h, name, args.min_fps, value))
        print("PASS H265 cross %s" % transport, flush=True)
    finally:
        cluster.stop()


if __name__ == "__main__":
    main()
