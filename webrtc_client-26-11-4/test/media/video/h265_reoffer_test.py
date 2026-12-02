#!/usr/bin/env python3
"""首次通话中途对端开视频（reoffer）时，PC 仍必须能解 H265。

现场 bug：双方首次通话时视频都关着，PC 控制板卡开视频；板卡 reoffer 的
第一个 H265 是 level-id=93，而 PC 的 H265 工厂只宣告了 level-id=186。
WebRTC 协商 H265 时 answer level = min(local, offer)，于是 PC 的 answer 也
变成 93；解码器工厂按 name+parameters 精确匹配找不到 93，接收流退回
NullVideoDecoder，PC 黑屏（frames_decoded=0，frames_dropped 持续增长）。
PC 再开本端视频时 PC 自己发 offer（186 优先），板卡 answer 186，解码恢复。

本用例在板卡真机上复现：先关视频建通话，再让板卡开视频，断言 PC 立即
拿到可解码帧，不需要 PC 再开视频。
"""

import os
import re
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

PORT = 9966


def video_stats(client):
    client.drain()
    client.send("get_stats")
    return client.wait("stats", timeout=10) or {}


def video_entries(stats, key):
    return [s for s in stats.get(key, []) if s.get("kind") == "video"]


def totals(entries):
    decoded = sum(s.get("frames_decoded") or 0 for s in entries)
    dropped = sum(s.get("frames_dropped") or 0 for s in entries)
    return decoded, dropped


def pick_camera(client):
    client.drain()
    client.send("get_video_devices")
    devices = (client.wait("video_devices", timeout=10) or {}).get("devices", [])
    real = [d for d in devices if not d.get("synthetic")]
    return real[0]["id"] if real else "synthetic"


def wait_dc_open(client, who, timeout=25):
    if client.wait("data_channel.state",
                  lambda e: e.get("state") == "open", timeout=timeout) is None:
        fail("%s DC 未打开" % who)


def main():
    os.environ.pop("WEBRTC_VIDEO_CODEC", None)
    transport = os.environ.get("WC_TRANSPORT", "relay")
    cluster = CrossCluster(PORT, transport).start()
    try:
        a = cluster.daemon("a")
        board = cluster.board
        ra = cluster.register(a, "h265_reoffer_pc")
        rb = cluster.register(board, "h265_reoffer_board")
        if ra is None or rb is None:
            fail("注册失败")

        # 只选设备，不开启视频（保持首次通话的初始状态）。
        pc_dev = pick_camera(a)
        board_dev = pick_camera(board)
        print("devices", pc_dev, board_dev, flush=True)
        a.send("set_video_device %s" % pc_dev)
        a.wait("video_device", timeout=10)
        board.send("set_video_device %s" % board_dev)
        board.wait("video_device", timeout=10)
        profile = os.environ.get("WC_H265_PROFILE", "")
        want = None
        if profile:
            wh, pfps = profile.split("@")
            pw, ph = [int(x) for x in wh.split("x")]
            want = (pw, ph)
            for d in (a, board):
                d.send("set_video_profile %d %d %d" % (pw, ph, int(pfps)))
                if d.wait("video_profile",
                          lambda e: e.get("result") == "success",
                          timeout=15) is None:
                    fail("set_video_profile %s 失败" % profile)
            print("profile", profile, flush=True)

        a.send("get_roster")
        a.wait("signal_client.roster",
               lambda e: len(e.get("peers", [])) == 2, timeout=10)
        a.drain()
        a.send("call %d" % rb["id"])
        wait_dc_open(a, "PC")
        wait_dc_open(board, "板卡")

        # PC 作为 offerer 的 SDP：必须宣告对端可能选中的所有 H265 level。
        offer = a.wait(
            "signal_client.local_sdp",
            lambda e: e.get("type") == "offer" and "H265/90000" in e.get("sdp", ""),
            timeout=10)
        if offer is None:
            fail("PC 未产生含 H265 的 offer")

        # 板卡在通话中途开启视频（等同 PC 远端设备页点「开启视频」）。
        board.drain()
        board.send("video_on")
        if board.wait("video.state",
                      lambda e: e.get("enabled") is True, timeout=25) is None:
            fail("板卡 video_on 超时")
        answer = a.wait(
            "signal_client.local_sdp",
            lambda e: e.get("type") == "answer" and "H265/90000" in e.get("sdp", ""),
            timeout=15)
        if answer is None:
            fail("PC 未对板卡 reoffer 生成含 H265 的 answer")

        time.sleep(8)
        sa = video_stats(a)
        pc_in = video_entries(sa, "inbound_rtp")
        decoded, dropped = totals(pc_in)
        print("PC inbound=%s decoded=%d dropped=%d" %
              (pc_in, decoded, dropped), flush=True)
        if not pc_in:
            fail("PC 没有 inbound 视频流")
        if not any("H265" in (s.get("codec") or "") for s in pc_in):
            fail("PC inbound 不是 H265: %s" % pc_in)
        if decoded <= 0:
            fail("PC 没有解码帧（黑屏），dropped=%d，answer=%s" %
                 (dropped, answer.get("sdp", "")))
        if want and not any(
                s.get("frame_width") == want[0] and
                s.get("frame_height") == want[1] for s in pc_in):
            fail("PC inbound 分辨率不是 %dx%d: %s" % (want[0], want[1], pc_in))

        # 诊断：协商出来的 level 通常是对端 offer 与本地列表的较小值
        # （板卡旧版本 offer 93 → answer 93）。它必须能在 PC 工厂里精确匹配。
        levels = re.findall(r"(?<!profile-)level-id=(\d+)",
                            answer.get("sdp", ""))
        print("negotiated H265 level(s): %s" % (levels or "?"), flush=True)

        # 回归原「自愈」路径：PC 再开本端视频，双向仍正常。
        a.drain()
        a.send("video_on")
        if a.wait("video.state",
                  lambda e: e.get("enabled") is True, timeout=20) is None:
            fail("PC video_on 超时")
        time.sleep(8)
        sb = video_stats(board)
        board_in = video_entries(sb, "inbound_rtp")
        board_decoded, _ = totals(board_in)
        pc_out = video_entries(video_stats(a), "outbound_rtp")
        print("board inbound=%s decoded=%d / PC outbound=%s" %
              (board_in, board_decoded, pc_out), flush=True)
        if board_decoded <= 0:
            fail("板卡没有解到 PC 视频: %s" % board_in)
        print("PASS H265 reoffer %s" % transport, flush=True)
    finally:
        cluster.stop()


if __name__ == "__main__":
    main()
