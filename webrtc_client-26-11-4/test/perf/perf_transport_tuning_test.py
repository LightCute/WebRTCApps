#!/usr/bin/env python3
"""传输层调参命令自检 / A-B。

默认本地双 daemon + synthetic 视频，验证：
  set_pc_bitrate <min> <start> <max>
  set_jitter_min_delay <ms>
--cross 时在 PC↔板卡 host/relay 上做短时 A/B。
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


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def wait(client, event, pred=None, timeout=15):
    ev = client.wait(event, pred, timeout=timeout)
    if ev is None:
        fail("%s: %s 超时" % (client.role, event))
    return ev


def expect_error(client, cmd, code):
    client.send(cmd)
    ev = client.wait("ipc.error", timeout=10)
    if ev is None or ev.get("code") != code:
        fail("%s: 期望 %s 错误，实际 %s" % (cmd, code, ev))


def start_local_call(port=9982):
    cluster = Cluster(port).start()
    a = cluster.daemon("a")
    b = cluster.daemon("b")
    if not cluster.register(a, "tune_a"):
        fail("A 注册失败")
    rb = cluster.register(b, "tune_b")
    if not rb:
        fail("B 注册失败")
    a.wait("signal_client.roster",
           lambda e: any(p.get("id") == rb["id"]
                         for p in e.get("peers", [])), timeout=15)
    for d in (a, b):
        d.send("set_video_device synthetic")
        wait(d, "video_device", lambda e: e.get("result") == "success")
        d.send("set_video_profile 640 480 30")
        wait(d, "video_profile", lambda e: e.get("result") == "success")
    a.send("call %d" % rb["id"])
    for d in (a, b):
        wait(d, "peer_connection.state",
             lambda e: e.get("state") == "connected", timeout=30)
    for d in (a, b):
        d.send("video_on")
        wait(d, "video_switched",
             lambda e: e.get("result") == "success" and e.get("enabled"))
    wait(a, "remote_video.started", timeout=30)
    wait(b, "remote_video.started", timeout=30)
    return cluster, a, b


def local_smoke():
    cluster = None
    try:
        cluster, a, b = start_local_call()
        a.drain()
        a.send("set_pc_bitrate 300 800 2000")
        ev = wait(a, "video_params",
                  lambda e: e.get("pc_bitrate_max_kbps") == 2000)
        print("pc_bitrate:", json.dumps({
            "min": ev.get("pc_bitrate_min_kbps"),
            "start": ev.get("pc_bitrate_start_kbps"),
            "max": ev.get("pc_bitrate_max_kbps")}))

        a.drain()
        a.send("set_jitter_min_delay 50")
        ev = wait(a, "video_params",
                  lambda e: e.get("jitter_min_delay_ms") == 50)
        print("jitter_min_delay:", ev.get("jitter_min_delay_ms"))

        a.drain()
        a.send("set_jitter_min_delay -1")
        wait(a, "video_params",
             lambda e: e.get("jitter_min_delay_ms") == -1)

        expect_error(a, "set_pc_bitrate 2000 800 1000", "usage")
        expect_error(a, "set_jitter_min_delay 6000", "usage")
        print("PASS: transport tuning commands")
        return 0
    finally:
        if cluster is not None:
            cluster.stop()


def run_cross(args):
    if args.codec in ("h264", "h264_nvenc", "h264_sw"):
        os.environ["WEBRTC_VIDEO_CODEC"] = (
            "h264_nvenc" if args.codec == "h264_nvenc" else "h264_sw")
        os.environ["WC_VIDEO_CODEC"] = "h264_mpp"
        os.environ["WC_PREFER_CODEC"] = "h264"
    else:
        os.environ["WEBRTC_VIDEO_CODEC"] = (
            "h265_nvenc" if args.codec == "h265_nvenc" else "h265_sw")
        os.environ["WC_VIDEO_CODEC"] = "auto"
        os.environ["WC_PREFER_CODEC"] = "h265"

    cluster = CrossCluster(9983, args.transport).start()
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "tune_pc")
        bs = cluster.register(board, "tune_board")
        if not pcs or not bs:
            fail("跨机注册失败")
        pc.wait("signal_client.roster",
                lambda e: any(p.get("id") == bs.get("id")
                              for p in e.get("peers", [])), timeout=15)
        dev = pcp.pick_device(pcp.devices(board), "camera")
        ok, err = pcp.apply_device_and_profile(
            board, dev["id"], 1920, 1080, 30)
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
        time.sleep(args.warmup)

        # PC 接收侧 jitter min delay A/B
        rows = []
        settings = [int(x) for x in args.settings.split(",") if x != ""]
        for delay in settings:
            pc.drain()
            pc.send("set_jitter_min_delay %d" % delay)
            p = pcp.wait_event(pc, "video_params", timeout=10)
            if p is None:
                fail("set_jitter_min_delay 无回显")
            base = pcp.snapshot(pc)
            t0 = time.time()
            time.sleep(args.window)
            cur = pcp.snapshot(pc)
            dt = time.time() - t0
            a = next((x for x in base.get("inbound_rtp", [])
                      if x.get("kind") == "video"), {})
            b = next((x for x in cur.get("inbound_rtp", [])
                      if x.get("kind") == "video"), {})
            em = float(b.get("jitter_buffer_emitted_count") or 0) - float(
                a.get("jitter_buffer_emitted_count") or 0)
            jb = float(b.get("jitter_buffer_delay_ms") or 0) - float(
                a.get("jitter_buffer_delay_ms") or 0)
            dec = float(b.get("frames_decoded") or 0) - float(
                a.get("frames_decoded") or 0)
            rows.append({
                "jitter_min_delay_ms": delay,
                "fps": round(dec / dt, 2) if dt else 0,
                "avg_jitter_buffer_ms": round(jb / em, 2) if em else 0,
                "frames_dropped": int(b.get("frames_dropped") or 0)
                - int(a.get("frames_dropped") or 0),
                "packets_lost": int(b.get("packets_lost") or 0)
                - int(a.get("packets_lost") or 0),
            })
        print(json.dumps(rows, ensure_ascii=False, indent=2))
        out = args.out or (
            "test/perf/results/%s/jitter_min_delay_%s.json" %
            (time.strftime("%Y-%m-%d"), args.transport))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
        with open(out, "w") as f:
            json.dump(rows, f, ensure_ascii=False, indent=2)
        print("结果:", out)
        return 0
    finally:
        cluster.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cross", action="store_true")
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--codec", default="h265_nvenc",
                    choices=["h264", "h265", "h264_nvenc", "h265_nvenc",
                             "h264_sw", "h265_sw"])
    ap.add_argument("--window", type=float, default=20.0)
    ap.add_argument("--warmup", type=float, default=3.0,
                    help="A/B 前先稳定运行的时间")
    ap.add_argument("--settings", default="-1,0,50,200,-1",
                    help="逗号分隔的 jitter_min_delay 序列，-1=默认")
    ap.add_argument("--out", default="")
    args = ap.parse_args()
    if args.cross:
        return run_cross(args)
    return local_smoke()


if __name__ == "__main__":
    sys.exit(main())
