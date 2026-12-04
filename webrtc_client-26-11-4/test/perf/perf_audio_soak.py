#!/usr/bin/env python3
"""PC ↔ 板卡音频长稳（双向 Opus）。

用法：
  python3 test/perf/perf_audio_soak.py --transport host --minutes 1
  python3 test/perf/perf_audio_soak.py --transport host --minutes 10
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

PORT = 9978


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--minutes", type=float, default=1.0)
    ap.add_argument("--interval", type=float, default=10.0)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    cluster = CrossCluster(PORT, args.transport).start()
    samples = []
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "audio_pc")
        bs = cluster.register(board, "audio_board")
        if pcs is None or bs is None:
            raise RuntimeError("注册失败")
        board_id = bs.get("id", 0)
        pc.send("call %d" % board_id)
        for c in (pc, board):
            if pcp.wait_event(c, "peer_connection.state",
                              lambda e: e.get("state") == "connected",
                              30) is None:
                raise RuntimeError("未 connected")
        pcp.start_audio(pc, board)
        start = time.time()
        while time.time() - start < args.minutes * 60:
            time.sleep(min(args.interval,
                           max(0.1, args.minutes * 60 -
                               (time.time() - start))))
            pc_stats = pcp.snapshot(pc)
            board_stats = pcp.snapshot(board)
            sample = {
                "t": round(time.time() - start, 1),
                "pc": pc_stats,
                "board": board_stats,
            }
            samples.append(sample)
            recv = {}
            for s in pc_stats.get("inbound_rtp", []):
                if s.get("kind") == "audio":
                    recv = s
            print("[%5.0fs] pc_audio codec=%s lost=%s jitter=%s level=%s" %
                  (sample["t"], recv.get("codec"), recv.get("packets_lost"),
                   recv.get("jitter_ms"), recv.get("audio_level")),
                  flush=True)
        result = {"args": vars(args), "samples": samples}
        out = args.out or (
            "test/perf/results/%s/audio_soak_%s.json" %
            (time.strftime("%Y-%m-%d"), args.transport))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("结果: " + out)
        return 0
    finally:
        cluster.stop()


if __name__ == "__main__":
    sys.exit(main())
