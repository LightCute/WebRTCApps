#!/usr/bin/env python3
"""音频轨建立时机 A/B/C/D 对照。

A: 呼叫前双方 audio_on
B: 呼叫后双方 audio_on
C: 呼叫前 PC audio_on，板卡呼叫后
D: 呼叫前板卡 audio_on，PC 呼叫后

每个用例排除前 warmup 秒，统计稳定窗口的音频丢包增量。
"""

import argparse
import json
import os
import statistics
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

import perf_cross_params as pcp  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402

PORT = 9979


def audio_on(client):
    client.drain()
    client.send("audio_on")
    return pcp.wait_event(
        client, "audio_switched",
        lambda e: e.get("result") == "success" and e.get("enabled") is True,
        20) is not None


def counters(snapshot):
    for s in snapshot.get("inbound_rtp", []):
        if s.get("kind") == "audio":
            return {
                "recv": int(s.get("packets_received", 0) or 0),
                "lost": int(s.get("packets_lost", 0) or 0),
                "level": s.get("audio_level", 0),
            }
    return {"recv": 0, "lost": 0, "level": 0}


def run(args):
    cluster = CrossCluster(PORT, args.transport).start()
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "order_pc")
        bs = cluster.register(board, "order_board")
        if pcs is None or bs is None:
            raise RuntimeError("注册失败")
        board_id = bs.get("id", 0)
        before_pc = args.order in ("A", "C")
        before_bd = args.order in ("A", "D")
        if before_pc and not audio_on(pc):
            raise RuntimeError("PC 呼叫前 audio_on 失败")
        if before_bd and not audio_on(board):
            raise RuntimeError("Board 呼叫前 audio_on 失败")
        pc.send("call %d" % board_id)
        for c in (pc, board):
            if pcp.wait_event(c, "peer_connection.state",
                              lambda e: e.get("state") == "connected",
                              30) is None:
                raise RuntimeError("未 connected")
        if not before_pc and not audio_on(pc):
            raise RuntimeError("PC 呼叫后 audio_on 失败")
        if not before_bd and not audio_on(board):
            raise RuntimeError("Board 呼叫后 audio_on 失败")
        for c in (pc, board):
            pcp.wait_event(c, "remote_audio.started", timeout=20)
            c.send("set_audio_stats on 500")
        time.sleep(args.warmup)
        baseline_pc = counters(pcp.snapshot(pc))
        baseline_bd = counters(pcp.snapshot(board))
        last_t = time.time()
        samples = []
        end = last_t + args.minutes * 60
        while time.time() < end:
            time.sleep(min(5.0, max(0.1, end - time.time())))
            now = time.time()
            dt = now - last_t
            last_t = now
            p = counters(pcp.snapshot(pc))
            b = counters(pcp.snapshot(board))
            pc_lost = max(0, p["lost"] - baseline_pc["lost"])
            pc_recv = max(0, p["recv"] - baseline_pc["recv"])
            bd_lost = max(0, b["lost"] - baseline_bd["lost"])
            bd_recv = max(0, b["recv"] - baseline_bd["recv"])
            samples.append({
                "t": round(now - end + args.minutes * 60, 1),
                "pc": p, "board": b,
                "pc_loss_pct": round(100.0 * pc_lost /
                                     max(1, pc_lost + pc_recv), 3),
                "board_loss_pct": round(100.0 * bd_lost /
                                        max(1, bd_lost + bd_recv), 3),
            })
            print("[%s %s] pc_loss=%.2f%% board_loss=%.2f%% "
                  "pc_level=%.3f" %
                  (args.order, args.transport, samples[-1]["pc_loss_pct"],
                   samples[-1]["board_loss_pct"], p["level"]), flush=True)
        result = {
            "args": vars(args),
            "baseline": {"pc": baseline_pc, "board": baseline_bd},
            "samples": samples,
            "pc_loss_pct_median": statistics.median(
                [s["pc_loss_pct"] for s in samples]) if samples else None,
            "board_loss_pct_median": statistics.median(
                [s["board_loss_pct"] for s in samples]) if samples else None,
        }
        out = args.out or (
            "test/perf/results/%s/audio_order_%s_%s.json" %
            (time.strftime("%Y-%m-%d"), args.order, args.transport))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("结果: " + out)
        return 0
    finally:
        cluster.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--order", choices=["A", "B", "C", "D"], required=True)
    ap.add_argument("--transport", choices=["host", "relay"], default="relay")
    ap.add_argument("--minutes", type=float, default=1.0)
    ap.add_argument("--warmup", type=float, default=10.0)
    ap.add_argument("--out", default="")
    return run(ap.parse_args())


if __name__ == "__main__":
    sys.exit(main())
