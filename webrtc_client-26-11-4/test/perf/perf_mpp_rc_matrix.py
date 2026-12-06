#!/usr/bin/env python3
"""Run a small MPP RC matrix and collect board/PC parameters.

Each case starts a fresh board daemon (so MPP Init env applies), runs a
recv-only host call, then keeps the board log lines that explain RC behavior.
"""
import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOAK = ROOT / "test/perf/perf_cross_ui_soak.py"
BOARD = os.environ.get("WC_BOARD_HOST", "192.168.1.203")
BOARD_BIN = "/home/elf/wc_app/webrtc_engine_diag"
BOARD_HELPER = os.environ.get("WC_BOARD_HELPER", "/home/elf/wc_app/mjpeg_gst_helper")

CASES = [
    ("base_1500", {"WEBRTC_MPP_RC_MODE": "1"}),
    ("stats1", {"WEBRTC_MPP_RC_MODE": "1", "WEBRTC_MPP_STATS_TIME": "1"}),
    ("maxreenc", {"WEBRTC_MPP_RC_MODE": "1", "WEBRTC_MPP_MAX_REENC": "1"}),
    ("tight_cbr", {
        "WEBRTC_MPP_RC_MODE": "1",
        "WEBRTC_MPP_RC_MIN_PCT": "100",
        "WEBRTC_MPP_RC_MAX_PCT": "105",
    }),
    ("vbr", {"WEBRTC_MPP_RC_MODE": "0"}),
    ("drop1", {"WEBRTC_MPP_RC_MODE": "1", "WEBRTC_MPP_DROP_MODE": "1"}),
    ("init500", {"WEBRTC_MPP_RC_MODE": "1", "WEBRTC_MPP_INIT_BPS": "500000"}),
]

RC_GREP = (
    "InitEncoder|ENC_SET_CFG|RC readback|MppEncoder out|"
    "Call stats|New selected connection|Current BWE"
)


def ssh(cmd, timeout=20):
    return subprocess.check_output(
        ["ssh", "-o", "BatchMode=yes", f"root@{BOARD}", cmd],
        text=True, timeout=timeout)


def board_log_after(started):
    try:
        out = ssh("ls -t /tmp/wc_cross_logs/webrtc_engine_*.log | head -1")
        path = out.strip()
        if not path:
            return "", []
        st = ssh(f"stat -c %Y '{path}'").strip()
        if int(st) + 2 < started:
            return path, []
        text = ssh(f"grep -E '{RC_GREP}' '{path}' | tail -200")
        return path, text.splitlines()
    except Exception as exc:  # noqa: BLE001
        return "", [f"log fetch failed: {exc}"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=0.5)
    ap.add_argument("--profile", default="640x480@30")
    ap.add_argument("--codec", default="h265_nvenc")
    ap.add_argument("--board-kbps", type=int, default=1500)
    ap.add_argument("--out-dir", default="test/perf/results/2026-12-04/rc_matrix")
    ap.add_argument("--interval", type=float, default=1.0)
    ap.add_argument("--repeat", type=int, default=2)
    ap.add_argument("--transport", default="host")
    ap.add_argument("--tag", default="")
    ap.add_argument("--only", default="", help="comma separated case names")
    args = ap.parse_args()

    out_dir = ROOT / args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)
    only = {x for x in args.only.split(",") if x}
    results = []

    for rep in range(args.repeat):
        for name, extra in CASES:
            if only and name not in only:
                continue
            case = f"{name}_r{rep + 1}"
            if args.tag:
                case = f"{args.tag}_{case}"
            started = int(time.time())
            out = out_dir / f"{case}.json"
            cmd = [
                sys.executable, str(SOAK),
                "--minutes", str(args.minutes),
                "--profile", args.profile,
                "--codec", args.codec,
                "--transport", args.transport,
                "--recv-only", "--no-audio",
                "--interval", str(args.interval),
                "--board-kbps", str(args.board_kbps),
                "--bwe-min", str(args.board_kbps),
                "--bwe-start", str(args.board_kbps),
                "--bwe-max", str(args.board_kbps),
                "--out", str(out),
            ]
            env = os.environ.copy()
            env.update({
                "WC_BOARD_HOST": BOARD,
                "WC_BOARD_BIN": BOARD_BIN,
                "WC_BOARD_HELPER": BOARD_HELPER,
                "WC_GST_DMABUF": "1",
                "WC_HELPER_DIAG": "1",
                "DISPLAY": os.environ.get("DISPLAY", ":0.0"),
            })
            env.update(extra)
            log_path = out_dir / f"{case}.log"
            print(f"=== {case} {extra}", flush=True)
            with open(log_path, "w") as logf:
                proc = subprocess.run(cmd, cwd=str(ROOT), env=env,
                                      stdout=logf, stderr=subprocess.STDOUT,
                                      timeout=int(args.minutes * 60 + 90))
            board_path, board_lines = board_log_after(started)
            summary = {
                "case": case,
                "env": extra,
                "returncode": proc.returncode,
                "json": str(out),
                "run_log": str(log_path),
                "board_log": board_path,
                "board_lines": board_lines,
            }
            if out.exists():
                data = json.loads(out.read_text())
                summary["pc_ui_final"] = data.get("pc_ui_final", {})
                summary["samples"] = len(data.get("samples", []))
            results.append(summary)
            print(json.dumps({k: summary[k] for k in
                              ("case", "returncode", "board_log")},
                             ensure_ascii=False), flush=True)

    stamp = time.strftime("%Y%m%d_%H%M%S")
    result_path = out_dir / f"summary_{stamp}.json"
    result_path.write_text(json.dumps(results, ensure_ascii=False, indent=2))
    print("summary: " + str(result_path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
