#!/usr/bin/env python3
"""UI-driven PC <-> board A/V performance test.

Both ends run daemon + qt_console. All call/video/audio/bitrate commands are
issued through the Qt UI (cmdtext / select / click), not via direct daemon IPC.
Samples UI and daemon CPU/PSS on both ends, plus UI e2e/fps and daemon stats.

Usage:
  python3 test/perf/perf_ui_av.py --transport host --mode av --profile 640x480@30
  python3 test/perf/perf_ui_av.py --transport relay --mode v --profile 1280x720@30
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
from ui.common.ui_process import UiProcess  # noqa: E402
from perf.common.remote import RemoteUi  # noqa: E402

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


def pss_local(pid):
    try:
        with open("/proc/%d/smaps_rollup" % pid) as f:
            for line in f:
                if line.startswith("Pss:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return 0


def pss_remote(ssh, pid):
    r = ssh.run("grep '^Pss:' /proc/%d/smaps_rollup 2>/dev/null" % pid)
    if r.returncode != 0 or not r.stdout.strip():
        return 0
    try:
        return int(r.stdout.split()[1])
    except (ValueError, IndexError):
        return 0


def ui_remote(ui):
    state = ui.state()
    render = state.get("video", {}).get("render", {})
    remote = render.get("remote", {})
    return {
        "in_call": state.get("call", {}).get("inCall"),
        "pc_state": state.get("call", {}).get("pcState"),
        "video_enabled": state.get("video", {}).get("enabled"),
        "audio_enabled": state.get("audio", {}).get("enabled"),
        "remote_width": remote.get("width", 0),
        "remote_height": remote.get("height", 0),
        "remote_frames": remote.get("frames", 0),
        "remote_source_fps": remote.get("sourceFps", 0),
        "remote_display_fps": remote.get("displayFps", 0),
        "frame_age_ms": remote.get("frameAgeMs", 0),
        "e2e_age_ms": remote.get("e2eAgeMs", 0),
        "capture_to_recv_ms": remote.get("captureToRecvMs", 0),
        "jitter_ms": remote.get("jitterMs", 0),
        "decode_ms": remote.get("decodeMs", 0),
        "shm_ms": remote.get("shmMs", 0),
        "pipeline_ms": remote.get("pipelineMs", 0),
        "ui_wait_ms": remote.get("uiWaitMs", 0),
    }


def wait_ui_ready(ui, timeout=25, require_video=True):
    deadline = time.time() + timeout
    last = {}
    while time.time() < deadline:
        last = ui_remote(ui)
        ok = last.get("pc_state") == "connected"
        if require_video:
            ok = ok and last.get("remote_frames", 0) > 0
        if ok:
            return last
        time.sleep(0.5)
    return last


def board_ui_pid(ssh, script_path):
    r = ssh.run(
        "for p in $(pgrep -f -- '--script %s'); do "
        "case $(cat /proc/$p/comm 2>/dev/null) in qt_console*) "
        "echo $p; break;; esac; done" % script_path)
    try:
        return int(r.stdout.strip())
    except (ValueError, AttributeError):
        return 0


def pct(values, p):
    values = sorted(v for v in values if v is not None)
    if not values:
        return 0
    idx = int(round((len(values) - 1) * p))
    return values[max(0, min(len(values) - 1, idx))]


def summarize_ui(states):
    e2e = [s.get("e2e_age_ms") for s in states if s.get("e2e_age_ms")]
    fps = [s.get("remote_display_fps") for s in states if s.get("remote_display_fps")]
    return {
        "e2e_p50": pct(e2e, 0.5),
        "e2e_p95": pct(e2e, 0.95),
        "e2e_max": max(e2e) if e2e else 0,
        "fps_p50": pct(fps, 0.5),
        "fps_p95": pct(fps, 0.95),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--mode", choices=["v", "a", "av"], default="av")
    ap.add_argument("--profile", default="640x480@30")
    ap.add_argument("--bitrate", type=int, default=2500)
    ap.add_argument("--warmup", type=float, default=5.0)
    ap.add_argument("--window", type=float, default=30.0)
    ap.add_argument("--interval", type=float, default=1.0)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    w, h, fps = [int(v) for v in args.profile.replace("@", "x").split("x")]
    video_cmd = "cmdtext video_off" if args.mode == "a" else "cmdtext video_on"
    audio_cmd = "cmdtext audio_on" if args.mode in ("a", "av") else "cmdtext audio_off"

    cluster = CrossCluster(9984, args.transport).start()
    pc_ui = None
    board_ui = None
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        # Do not register the daemons: the Qt UIs are the signalling clients
        # under test.  The daemon clients are only used for device setup and
        # metrics.
        pc_dev = pcp.pick_device(pcp.devices(pc), "camera")
        board_dev = pcp.pick_device(pcp.devices(board), "camera")
        for c, dev in ((pc, pc_dev), (board, board_dev)):
            ok, err = pcp.apply_device_and_profile(c, dev["id"], w, h, fps)
            if not ok:
                raise RuntimeError("apply profile: " + err)

        total_ms = int((args.warmup + args.window + 20) * 1000)
        board_script = [
            "wait 500",
            video_cmd,
            audio_cmd,
            "cmdtext set_video_stats on 1000",
            "cmdtext set_audio_stats on 1000",
            "cmdtext register ui_test_board",
            "wait %d" % (total_ms + 10000),
            "exit 0",
        ]
        # Board UI: Wayland by default (real display path).
        board_env = {
            "QT_QPA_PLATFORM": "wayland",
            "WAYLAND_DISPLAY": os.environ.get("WAYLAND_DISPLAY", "wayland-0"),
            "WEBRTC_UI_VIDEO_DIAG": "1",
        }
        board_ui = RemoteUi("ui_test_board", board.socket_path, ssh=cluster.ssh,
                            env_extra=board_env, auto_connect=True)
        board_ui.start(board_script, exit_after_ms=total_ms + 15000)
        if not board_ui.wait_state("connection.signedIn", True, timeout=20):
            raise RuntimeError("board UI not signed in")
        bd_ui_pid = board_ui_pid(cluster.ssh, board_ui.script_path) or board_ui.pid

        pc_script = [
            "wait 500",
            video_cmd,
            audio_cmd,
            "cmdtext set_video_stats on 1000",
            "cmdtext set_audio_stats on 1000",
            "cmdtext register ui_test_pc",
            "wait 1500",
            "click refreshButton",
            "wait 1000",
            "select rosterList ui_test_board",
            "click callButton",
            "wait 5000",
            "cmdtext set_bitrate %d" % args.bitrate,
            "cmdtext set_framerate %d" % fps,
            "wait %d" % (total_ms + 5000),
            "exit 0",
        ]
        pc_env = {
            "QT_QPA_PLATFORM": "xcb",
            "DISPLAY": os.environ.get("DISPLAY", ":0.0"),
            "WEBRTC_UI_VIDEO_DIAG": "1",
        }
        pc_ui = UiProcess(
            "ui_test_pc", pc.sock, auto_connect=True,
            exit_after_ms=total_ms + 10000, env=pc_env)
        pc_ui.start(pc_script)

        need_video = args.mode in ("v", "av")
        pc_state = wait_ui_ready(pc_ui, timeout=30, require_video=need_video)
        board_state = wait_ui_ready(board_ui, timeout=30, require_video=need_video)
        if pc_state.get("pc_state") != "connected":
            raise RuntimeError("PC UI not connected: %s" % pc_state)
        if board_state.get("pc_state") != "connected":
            raise RuntimeError("board UI not connected: %s" % board_state)

        time.sleep(args.warmup)
        t0 = time.time()
        pc_daemon0 = read_stat_local(pc.proc.pid)
        pc_ui0 = read_stat_local(pc_ui.proc.pid)
        bd_daemon0 = read_stat_remote(cluster.ssh, board.pid)
        bd_ui0 = read_stat_remote(cluster.ssh, bd_ui_pid)
        samples = []
        while time.time() - t0 < args.window:
            time.sleep(min(args.interval, max(0.1, args.window - (time.time() - t0))))
            now = time.time()
            dt = now - t0
            pc_daemon1 = read_stat_local(pc.proc.pid)
            pc_ui1 = read_stat_local(pc_ui.proc.pid)
            bd_daemon1 = read_stat_remote(cluster.ssh, board.pid)
            bd_ui1 = read_stat_remote(cluster.ssh, bd_ui_pid)
            if bd_daemon0 is None or bd_daemon1 is None or bd_ui0 is None or bd_ui1 is None:
                raise RuntimeError("board /proc stat read failed")
            samples.append({
                "t": round(dt, 1),
                "pc_daemon_cpu": round((pc_daemon1 - pc_daemon0) / HZ / dt * 100.0, 1),
                "pc_ui_cpu": round((pc_ui1 - pc_ui0) / HZ / dt * 100.0, 1),
                "board_daemon_cpu": round((bd_daemon1 - bd_daemon0) / HZ / dt * 100.0, 1),
                "board_ui_cpu": round((bd_ui1 - bd_ui0) / HZ / dt * 100.0, 1),
                "pc_ui": ui_remote(pc_ui),
                "board_ui": ui_remote(board_ui),
            })

        result = {
            "args": vars(args),
            "pc_ui_state": ui_remote(pc_ui),
            "board_ui_state": ui_remote(board_ui),
            "pc_ui_summary": summarize_ui([s.get("pc_ui", {}) for s in samples]),
            "board_ui_summary": summarize_ui([s.get("board_ui", {}) for s in samples]),
            "pc_daemon_pss_kb": pss_local(pc.proc.pid),
            "pc_ui_pss_kb": pss_local(pc_ui.proc.pid),
            "board_daemon_pss_kb": pss_remote(cluster.ssh, board.pid),
            "board_ui_pss_kb": pss_remote(cluster.ssh, bd_ui_pid),
            "pc_stats": pcp.snapshot(pc),
            "board_stats": pcp.snapshot(board),
            "pc_audio": pcp.audio_stats(pc),
            "board_audio": pcp.audio_stats(board),
            "samples": samples,
        }
        out = args.out or (
            "test/perf/results/%s/ui_av_%s_%s_%s.json" %
            (time.strftime("%Y-%m-%d"), args.transport, args.mode,
             args.profile.replace("@", "_")))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        s = samples[-1] if samples else {}
        print("PASS %s %s %s pc_daemon=%.1f%% pc_ui=%.1f%% board_daemon=%.1f%% board_ui=%.1f%%" %
              (args.transport, args.mode, args.profile,
               s.get("pc_daemon_cpu", 0), s.get("pc_ui_cpu", 0),
               s.get("board_daemon_cpu", 0), s.get("board_ui_cpu", 0)))
        print("result:", out)
    finally:
        if pc_ui is not None:
            try:
                pc_ui.proc.terminate()
            except Exception:
                pass
        if board_ui is not None:
            try:
                board_ui.stop()
            except Exception:
                pass
        cluster.stop()


if __name__ == "__main__":
    main()
