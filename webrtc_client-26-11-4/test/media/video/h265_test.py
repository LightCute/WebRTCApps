#!/usr/bin/env python3
"""PC 软 H265 编解码：SDP/level-id、双向 codec、帧数与 1280x720 档位。

单进程内先跑 H265 双 daemon，再跑 H264 回退双 daemon。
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
from ui.common.ui_fixture import Cluster  # noqa: E402

PORT = 9960


def video_stats(d):
    d.send("get_stats")
    return d.wait("stats", timeout=8) or {}


def codec_entries(stats, key):
    return [(s.get("codec"), s.get("frame_width"), s.get("frame_height"))
            for s in stats.get(key, []) if s.get("kind") == "video"]


def run_pair(codec_mode, device, profile, port):
    os.environ["WEBRTC_VIDEO_CODEC"] = codec_mode
    cluster = Cluster(port).start()
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        cluster.register(a, "h265_a_%d" % port)
        cluster.register(b, "h265_b_%d" % port)
        w, h, fps = profile
        for d in (a, b):
            d.send("set_video_device %s" % device)
            d.wait("video_device", timeout=8)
            d.send("set_video_profile %d %d %d" % (w, h, fps))
            d.wait("video_profile", timeout=8)
            d.send("video_on")
            d.wait("video.state", lambda e: e.get("enabled") is True,
                   timeout=15)
        a.send("get_roster")
        a.wait("signal_client.roster",
               lambda e: len(e.get("peers", [])) == 2, timeout=8)
        a.send("call 2")
        if a.wait("data_channel.state",
                  lambda e: e.get("state") == "open", timeout=15) is None:
            fail("dc a open timeout")
        if b.wait("data_channel.state",
                  lambda e: e.get("state") == "open", timeout=15) is None:
            fail("dc b open timeout")
        sdp = (a.wait("signal_client.local_sdp", timeout=8) or {}).get("sdp", "")
        if codec_mode == "h265":
            if "H265/90000" not in sdp:
                fail("SDP 未包含 H265/90000")
            if "level-id=186" not in sdp:
                fail("SDP 未包含 level-id=186")
        time.sleep(5)
        sa = video_stats(a)
        sb = video_stats(b)
        return sa, sb
    finally:
        cluster.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--profile", default="1280x720@15")
    args = ap.parse_args()
    wh, pfps = args.profile.split("@")
    pw, ph = [int(x) for x in wh.split("x")]
    pfps = int(pfps)
    os.environ.pop("WEBRTC_VIDEO_CODEC", None)
    sa, sb = run_pair("h265", "synthetic_hd", (pw, ph, pfps), PORT)
    outs = codec_entries(sa, "outbound_rtp")
    ins = codec_entries(sb, "inbound_rtp")
    if not any("H265" in (c or "") for c, _, _ in outs):
        fail("A outbound 不是 H265: %s" % outs)
    if not any("H265" in (c or "") for c, _, _ in ins):
        fail("B inbound 不是 H265: %s" % ins)
    if not any(w == pw and h == ph for _, w, h in ins):
        fail("B inbound 分辨率不是 %dx%d: %s" % (pw, ph, ins))
    frames = sum(s.get("frames_decoded", 0)
                 for s in sb.get("inbound_rtp", [])
                 if s.get("kind") == "video")
    if frames <= 0:
        fail("B 没有解码帧")
    print("PASS H265 %dx%d：%s / %s，decoded=%d" %
          (pw, ph, outs, ins, frames), flush=True)

    # 回退：两端强制 H264 软件，确认仍能通。
    sa, sb = run_pair("h264_sw", "synthetic", (640, 480, 30), PORT + 1)
    outs = codec_entries(sa, "outbound_rtp")
    if not any("H264" in (c or "") for c, _, _ in outs):
        fail("回退不是 H264: %s" % outs)
    frames = sum(s.get("frames_decoded", 0)
                 for s in sb.get("inbound_rtp", [])
                 if s.get("kind") == "video")
    if frames <= 0:
        fail("回退没有解码帧")
    print("PASS H264 回退：%s，decoded=%d" % (outs, frames), flush=True)


if __name__ == "__main__":
    main()
