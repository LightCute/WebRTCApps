#!/usr/bin/env python3
"""PC <-> board bidirectional A/V CPU/PSS sampler.

Runs a real call with video + audio on, then samples daemon CPU/PSS on both
ends for a fixed window. Signalling/TURN use the cloud server by default.

Usage:
  python3 test/perf/perf_av_cpu.py --transport host --profile 640x480@30
  python3 test/perf/perf_av_cpu.py --transport relay --profile 1280x720@30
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
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import perf_cross_params as pcp  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402

HZ = os.sysconf("SC_CLK_TCK")


def read_stat_local(pid):
    with open("/proc/%d/stat" % pid) as f:
        parts = f.read().split()
    return int(parts[13]) + int(parts[14])


def read_stat_remote(ssh, pid):
    r = ssh.run("cat /proc/%d/stat 2>/dev/null" % pid)
    if r.returncode != 0 or not r.stdout.strip():
        return None
    parts = r.stdout.split()
    return int(parts[13]) + int(parts[14])


def pss_kb_local(pid):
    try:
        with open("/proc/%d/smaps_rollup" % pid) as f:
            for line in f:
                if line.startswith("Pss:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return 0


def pss_kb_remote(ssh, pid):
    r = ssh.run("grep '^Pss:' /proc/%d/smaps_rollup 2>/dev/null" % pid)
    if r.returncode != 0 or not r.stdout.strip():
        return 0
    try:
        return int(r.stdout.split()[1])
    except (ValueError, IndexError):
        return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--profile", default="640x480@30")
    ap.add_argument("--bitrate", type=int, default=2500)
    ap.add_argument("--warmup", type=float, default=5.0)
    ap.add_argument("--window", type=float, default=30.0)
    ap.add_argument("--interval", type=float, default=1.0)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    w, h, fps = [int(v) for v in args.profile.replace("@", "x").split("x")]
    cluster = CrossCluster(9982, args.transport).start()
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "av_cpu_pc")
        bs = cluster.register(board, "av_cpu_board")
        if pcs is None or bs is None:
            raise RuntimeError("register failed")

        pc_dev = pcp.pick_device(pcp.devices(pc), "camera")
        board_dev = pcp.pick_device(pcp.devices(board), "camera")
        for c, dev in ((pc, pc_dev), (board, board_dev)):
            ok, err = pcp.apply_device_and_profile(c, dev["id"], w, h, fps)
            if not ok:
                raise RuntimeError("apply profile: " + err)

        pc.send("call %d" % bs["id"])
        for c in (pc, board):
            if pcp.wait_event(c, "peer_connection.state",
                              lambda e: e.get("state") == "connected",
                              30) is None:
                raise RuntimeError("%s not connected" % c.role)

        pcp.start_video(pc, board)
        pcp.start_audio(pc, board)
        pcp.set_rates(pc, args.bitrate, fps)
        pcp.set_rates(board, args.bitrate, fps)
        for c in (pc, board):
            c.send("set_video_stats on 1000")
            c.send("set_audio_stats on 1000")
        time.sleep(args.warmup)

        t0 = time.time()
        pc0 = read_stat_local(pc.proc.pid)
        bd0 = read_stat_remote(cluster.ssh, board.pid)
        samples = []
        while time.time() - t0 < args.window:
            time.sleep(min(args.interval, max(0.1, args.window - (time.time() - t0))))
            now = time.time()
            pc1 = read_stat_local(pc.proc.pid)
            bd1 = read_stat_remote(cluster.ssh, board.pid)
            if bd0 is None or bd1 is None:
                raise RuntimeError("board stat read failed")
            dt = now - t0
            samples.append({
                "t": round(dt, 1),
                "pc_cpu": round((pc1 - pc0) / HZ / dt * 100.0, 1),
                "board_cpu": round((bd1 - bd0) / HZ / dt * 100.0, 1),
            })

        pc_stats = pcp.snapshot(pc)
        board_stats = pcp.snapshot(board)
        result = {
            "args": vars(args),
            "pc_cpu": samples[-1]["pc_cpu"] if samples else 0,
            "board_cpu": samples[-1]["board_cpu"] if samples else 0,
            "pc_pss_kb": pss_kb_local(pc.proc.pid),
            "board_pss_kb": pss_kb_remote(cluster.ssh, board.pid),
            "pc_audio": pcp.audio_stats(pc),
            "board_audio": pcp.audio_stats(board),
            "pc_stats": pc_stats,
            "board_stats": board_stats,
            "samples": samples,
        }
        out = args.out or (
            "test/perf/results/%s/av_cpu_%s_%s.json" %
            (time.strftime("%Y-%m-%d"), args.transport,
             args.profile.replace("@", "_")))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("PASS %s %s pc_cpu=%.1f%% board_cpu=%.1f%% pc_pss=%dKB board_pss=%dKB" %
              (args.transport, args.profile, result["pc_cpu"],
               result["board_cpu"], result["pc_pss_kb"],
               result["board_pss_kb"]))
        print("result:", out)
    finally:
        cluster.stop()


if __name__ == "__main__":
    main()
