#!/usr/bin/env python3
"""传输层统计字段自检。

先用于 Phase 1：确认 get_stats / video_stats 暴露 jitter buffer、
NACK/RTX、解码耗时等字段。默认跑本地双 daemon + synthetic 视频，
可用 --cross 跑 PC/板卡跨机（host/relay）。
"""

import argparse
import json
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

from ui.common.ui_fixture import Cluster  # noqa: E402
import perf_cross_params as pcp  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402

INBOUND_FIELDS = [
    "jitter_buffer_delay_ms",
    "jitter_buffer_emitted_count",
    "frames_received",
    "total_decode_time_ms",
    "total_processing_delay_ms",
    "freeze_count",
    "nack_count",
    "pli_count",
    "retransmitted_packets_received",
]

VIDEO_STATS_FIELDS = [
    "recv_jitter_buffer_delay_ms",
    "recv_jitter_buffer_emitted_count",
    "recv_total_decode_time_ms",
    "recv_total_processing_delay_ms",
    "recv_frames_decoded",
    "recv_frames_dropped",
    "recv_freeze_count",
    "recv_nack_count",
]


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def wait(client, event, pred=None, timeout=20):
    ev = client.wait(event, pred, timeout=timeout)
    if ev is None:
        fail("%s: %s 超时" % (client.role, event))
    return ev


def get_stats(client):
    client.drain()
    client.send("get_stats")
    return wait(client, "stats", timeout=15)


def video_stats(client):
    return wait(client, "video_stats", timeout=15)


def run_local():
    port = 9980
    cluster = Cluster(port).start()
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        if not cluster.register(a, "stats_a"):
            fail("A 注册失败")
        signed_b = cluster.register(b, "stats_b")
        if not signed_b:
            fail("B 注册失败")
        # 等 A 的 roster 真正看到 B，避免 call 撞上 peer_offline。
        wait(a, "signal_client.roster",
             lambda e: any(p.get("id") == signed_b["id"]
                           for p in e.get("peers", [])), timeout=10)

        for d in (a, b):
            d.send("set_video_device synthetic")
            wait(d, "video_device", lambda e: e.get("result") == "success")
            d.send("set_video_profile 640 480 30")
            wait(d, "video_profile", lambda e: e.get("result") == "success")

        a.send("call %d" % signed_b["id"])
        for d in (a, b):
            wait(d, "peer_connection.state",
                 lambda e: e.get("state") == "connected", timeout=30)

        for d in (a, b):
            d.send("video_on")
            wait(d, "video_switched",
                 lambda e: e.get("result") == "success" and e.get("enabled"))
        wait(a, "remote_video.started", timeout=30)
        wait(b, "remote_video.started", timeout=30)

        for d in (a, b):
            d.send("set_video_stats on 1000")
        vs = video_stats(a)
        time.sleep(5)
        stats = get_stats(a)
        vs = video_stats(a)
        return stats, vs
    finally:
        cluster.stop()


def check(stats, vs):
    inbound = [s for s in stats.get("inbound_rtp", [])
               if s.get("kind") == "video"]
    if not inbound:
        fail("get_stats 没有 inbound video")
    recv = inbound[0]
    missing = [k for k in INBOUND_FIELDS if k not in recv]
    if missing:
        fail("inbound_rtp 缺字段: %s" % missing)
    if recv.get("jitter_buffer_emitted_count", 0) <= 0:
        fail("jitter_buffer_emitted_count 未增长: %s" % recv)

    missing = [k for k in VIDEO_STATS_FIELDS if k not in vs]
    if missing:
        fail("video_stats 缺字段: %s" % missing)
    if vs.get("recv_jitter_buffer_emitted_count", 0) <= 0:
        fail("video_stats jitter_buffer_emitted_count 未增长: %s" % vs)
    print("stats sample:", json.dumps(recv, ensure_ascii=False))
    print("video_stats sample:", json.dumps(vs, ensure_ascii=False))
    print("PASS: transport stats fields")


def _video_in(stats):
    for s in stats.get("inbound_rtp", []):
        if s.get("kind") == "video":
            return s
    return {}


def _summary(samples, dt):
    if len(samples) < 2:
        return {}
    a = _video_in(samples[0]["stats"])
    b = _video_in(samples[-1]["stats"])

    def d(key):
        return float(b.get(key) or 0) - float(a.get(key) or 0)

    emitted = d("jitter_buffer_emitted_count")
    decoded = d("frames_decoded")
    out = {
        "seconds": round(dt, 1),
        "frames_decoded": int(decoded),
        "fps": round(decoded / dt, 2) if dt > 0 else 0,
        "frames_dropped": int(d("frames_dropped")),
        "packets_lost": int(d("packets_lost")),
        "nack_count": int(d("nack_count")),
        "pli_count": int(d("pli_count")),
        "retransmitted_packets": int(d("retransmitted_packets_received")),
        "freeze_count": int(d("freeze_count")),
        "jitter_ms": round(float(b.get("jitter_ms") or 0), 2),
    }
    if emitted > 0:
        out["avg_jitter_buffer_ms"] = round(
            d("jitter_buffer_delay_ms") / emitted, 2)
    if decoded > 0:
        out["avg_decode_ms"] = round(
            d("total_decode_time_ms") / decoded, 2)
        out["avg_processing_ms"] = round(
            d("total_processing_delay_ms") / decoded, 2)
    return out


def run_cross(args):
    codec = args.codec
    if codec in ("h264", "h264_nvenc", "h264_sw"):
        os.environ["WEBRTC_VIDEO_CODEC"] = (
            "h264_nvenc" if codec == "h264_nvenc" else "h264_sw")
        os.environ["WC_VIDEO_CODEC"] = "h264_mpp"
        os.environ["WC_PREFER_CODEC"] = "h264"
    else:
        os.environ["WEBRTC_VIDEO_CODEC"] = (
            "h265_nvenc" if codec == "h265_nvenc" else "h265_sw")
        os.environ["WC_VIDEO_CODEC"] = "auto"
        os.environ["WC_PREFER_CODEC"] = "h265"

    w, h, fps = [int(v) for v in args.profile.replace("@", "x").split("x")]
    cluster = CrossCluster(9980, args.transport).start()
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "stats_pc")
        bs = cluster.register(board, "stats_board")
        if not pcs or not bs:
            fail("跨机注册失败")
        # 等 PC 的 roster 看到 board，避免 peer_offline。
        pc.wait("signal_client.roster",
                lambda e: any(p.get("id") == bs.get("id")
                              for p in e.get("peers", [])), timeout=15)

        dev = pcp.pick_device(pcp.devices(board), "camera")
        ok, err = pcp.apply_device_and_profile(board, dev["id"], w, h, fps)
        if not ok:
            fail(err)

        pc.send("call %d" % bs["id"])
        for c in (pc, board):
            if pcp.wait_event(c, "peer_connection.state",
                              lambda e: e.get("state") == "connected",
                              30) is None:
                fail("%s 未 connected" % c.role)
        board.send("video_on")
        if pcp.wait_event(pc, "remote_video.started", timeout=30) is None:
            fail("PC 未收到板卡视频")
        pc.send("set_video_stats on 1000")
        time.sleep(args.warmup)

        samples = []
        start = time.time()
        last = start
        while time.time() - start < args.minutes * 60.0:
            time.sleep(min(args.interval,
                           max(0.1, args.minutes * 60.0 -
                               (time.time() - start))))
            now = time.time()
            s = pcp.snapshot(pc)
            samples.append({"t": round(now - start, 1), "stats": s})
            print("[%5.1fs] %s" % (now - start, _summary(samples, now - start)),
                  flush=True)

        dt = time.time() - start
        result = {
            "args": vars(args),
            "summary": _summary(samples, dt),
            "samples": samples,
        }
        out = args.out or (
            "test/perf/results/%s/transport_stats_%s_%s.json" %
            (time.strftime("%Y-%m-%d"), args.transport, codec))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("summary:", json.dumps(result["summary"], ensure_ascii=False))
        print("结果:", out)
        return 0
    finally:
        cluster.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cross", action="store_true",
                    help="PC/板卡跨机采集；否则本地字段自检")
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--profile", default="1920x1080@30")
    ap.add_argument("--codec", default="h265_nvenc",
                    choices=["h264", "h265", "h264_nvenc", "h265_nvenc",
                             "h264_sw", "h265_sw"])
    ap.add_argument("--minutes", type=float, default=1.0)
    ap.add_argument("--warmup", type=float, default=10.0,
                    help="开始采样前先稳定运行的时间")
    ap.add_argument("--interval", type=float, default=5.0)
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    if args.cross:
        return run_cross(args)
    stats, vs = run_local()
    check(stats, vs)
    return 0


if __name__ == "__main__":
    sys.exit(main())
