#!/usr/bin/env python3
"""Summarize video_matrix JSON + board_lines into p50/p95/max tables."""
import argparse
import json
import re
import statistics
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / "test/perf/results/2026-12-04/video_matrix"


def pct(values, q):
    if not values:
        return None
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * q))]


def summarize_run(run_json, board_lines):
    data = json.loads(run_json.read_text())
    ui = [s.get("pc_ui", {}) for s in data.get("samples", [])]
    e2e = [x["e2e_age_ms"] for x in ui if x.get("e2e_age_ms")]
    jit = [x["jitter_ms"] for x in ui if x.get("jitter_ms")]
    fps = [x["remote_display_fps"] for x in ui if x.get("remote_display_fps")]
    out_kbps, targets, qps = [], [], []
    pacers, bwes = [], []
    for line in board_lines:
        m = re.search(
            r"MppEncoder out .*fps=([\d.]+) kbps=([\d.]+).*"
            r"target_kbps=(\d+) qp_avg=(-?\d+)", line)
        if m:
            out_kbps.append(float(m.group(2)))
            targets.append(int(m.group(3)))
            qps.append(int(m.group(4)))
        m = re.search(r"Call stats: .*pacer_delay_ms: (\d+)", line)
        if m:
            pacers.append(int(m.group(1)))
        m = re.search(r"Current BWE (\d+)", line)
        if m:
            bwes.append(int(m.group(1)))
    return {
        "e2e": {"p50": pct(e2e, .5), "p95": pct(e2e, .95), "max": max(e2e) if e2e else None},
        "jitter": {"p50": pct(jit, .5), "p95": pct(jit, .95)},
        "fps": {"p50": pct(fps, .5), "p95": pct(fps, .95)},
        "pacer": {"p50": pct(pacers, .5), "p95": pct(pacers, .95),
                  "max": max(pacers) if pacers else None},
        "mpp": {
            "target_p50": pct(targets, .5),
            "kbps_p50": pct(out_kbps, .5),
            "kbps_p95": pct(out_kbps, .95),
            "qp_p50": pct(qps, .5),
        },
        "bwe_p50": pct(bwes, .5),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default=str(BASE))
    ap.add_argument("--scene", default="static")
    args = ap.parse_args()
    base = Path(args.base)
    rows = []
    for case_dir in sorted(p for p in base.glob("*") if p.is_dir()):
        for run in sorted(case_dir.glob("*_r*.json")):
            name = run.stem
            board = run.with_name(name + ".board_lines.txt")
            lines = board.read_text(errors="replace").splitlines() if board.exists() else []
            s = summarize_run(run, lines)
            s["case"] = case_dir.name
            s["run"] = name
            rows.append(s)
    out = {"base": str(base), "scene": args.scene, "runs": rows}
    print(json.dumps(out, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
