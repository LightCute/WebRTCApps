#!/usr/bin/env python3
"""PC ↔ 板卡连接性能：注册/呼叫/DC/挂断/重呼。

用法：
  python3 test/perf/perf_connection_test.py --transport host --cycles 20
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

PORT = 9977


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--cycles", type=int, default=20)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    cluster = CrossCluster(PORT, args.transport).start()
    rows = []
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "conn_pc")
        bs = cluster.register(board, "conn_board")
        if pcs is None or bs is None:
            raise RuntimeError("注册失败")
        board_id = bs.get("id", 0)
        for i in range(args.cycles):
            pc.drain()
            board.drain()
            t0 = time.time()
            pc.send("call %d" % board_id)
            pc_ev = pcp.wait_event(
                pc, "peer_connection.state",
                lambda e: e.get("state") == "connected", 30)
            if pc_ev is None:
                rows.append({"cycle": i, "ok": False, "stage": "pc_connect"})
                break
            t_pc = time.time() - t0
            board_ev = pcp.wait_event(
                board, "peer_connection.state",
                lambda e: e.get("state") == "connected", 30)
            if board_ev is None:
                rows.append({"cycle": i, "ok": False, "stage": "board_connect"})
                break
            t_both = time.time() - t0
            dc_pc = pcp.wait_event(pc, "data_channel.state",
                                   lambda e: e.get("state") == "open", 10)
            dc_bd = pcp.wait_event(board, "data_channel.state",
                                   lambda e: e.get("state") == "open", 10)
            t_dc = time.time() - t0
            snap = pcp.snapshot(pc)
            cand = snap.get("candidate_pair", {})
            rows.append({
                "cycle": i, "ok": bool(dc_pc and dc_bd),
                "pc_connect_ms": round(t_pc * 1000, 1),
                "both_connect_ms": round(t_both * 1000, 1),
                "dc_open_ms": round(t_dc * 1000, 1),
                "candidate": {
                    "local_type": (cand.get("local_candidate") or {}).get("candidate_type"),
                    "remote_type": (cand.get("remote_candidate") or {}).get("candidate_type"),
                    "rtt": cand.get("current_round_trip_time"),
                    "available_out": cand.get("available_outgoing_bitrate"),
                },
            })
            print("[%02d] pc=%.0fms both=%.0fms dc=%.0fms type=%s/%s" %
                  (i, t_pc * 1000, t_both * 1000, t_dc * 1000,
                   (cand.get("local_candidate") or {}).get("candidate_type"),
                   (cand.get("remote_candidate") or {}).get("candidate_type")),
                  flush=True)
            pc.send("leave")
            pcp.wait_event(pc, "signal_client.call_ended", timeout=10)
            pcp.wait_event(board, "signal_client.call_ended", timeout=10)
            time.sleep(0.5)
        ok = [r for r in rows if r.get("ok")]
        result = {"args": vars(args), "rows": rows}
        if ok:
            result["pc_connect_median_ms"] = statistics.median(
                [r["pc_connect_ms"] for r in ok])
            result["dc_open_median_ms"] = statistics.median(
                [r["dc_open_ms"] for r in ok])
            result["success"] = len(ok)
        out = args.out or (
            "test/perf/results/%s/connection_%s.json" %
            (time.strftime("%Y-%m-%d"), args.transport))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("结果: " + out)
        return 0 if len(ok) == args.cycles else 1
    finally:
        cluster.stop()


if __name__ == "__main__":
    sys.exit(main())
