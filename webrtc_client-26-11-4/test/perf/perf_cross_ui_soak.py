#!/usr/bin/env python3
"""PC + 板卡双端 UI 长稳：双向视频 + 双向音频。

拓扑：
  PC daemon + PC qt_console (X11)
    <-> 云信令 / host|relay
  板卡 daemon + 板卡 qt_console (Wayland)

两端 UI 都保持可见；脚本只采样 state/进程指标，不改 UI 代码。

用法：
  python3 test/perf/perf_cross_ui_soak.py --minutes 1 \
      --profile 1280x720@30 --codec h264
  python3 test/perf/perf_cross_ui_soak.py --minutes 30 \
      --profile 1920x1080@30 --codec h265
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

import perf_cross_params as pcp  # noqa: E402
from common import harness  # noqa: E402
from perf.common.perf_probe import sample_process  # noqa: E402
from perf.common.remote import RemoteUi  # noqa: E402
from ui.common.cross_fixture import CrossCluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9975


def proc_stat(pid):
    sample = sample_process(pid)
    if not sample:
        return {}
    return {
        "cpu_ticks": sample.get("ticks", 0),
        "rss_kb": sample.get("rss_kb", 0),
        "threads": sample.get("thread_count", 0),
    }


def board_stat(ssh, pid):
    r = ssh.run("ps -o rss=,pcpu= -p %d" % pid)
    if r.returncode != 0 or not r.stdout.strip():
        return {}
    parts = r.stdout.split()
    return {"rss_kb": int(parts[0]), "cpu": float(parts[1])}


def board_helpers(ssh):
    r = ssh.run("ps -eo rss=,args= | grep '[m]jpeg_gst_helper.*--device'")
    rss = 0
    count = 0
    for line in r.stdout.splitlines():
        parts = line.split(None, 1)
        if parts and parts[0].isdigit():
            rss += int(parts[0])
            count += 1
    return {"count": count, "rss_kb": rss}


def ui_remote(ui):
    state = ui.state()
    render = state.get("video", {}).get("render", {})
    remote = render.get("remote", {})
    return {
        "in_call": state.get("call", {}).get("inCall"),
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
        "frame_id": remote.get("frameId", 0),
        "main_channel": render.get("mainChannel", ""),
    }


def wait_ui(ui, remote=True, timeout=20):
    end = time.time() + timeout
    while time.time() < end:
        s = ui_remote(ui)
        if s.get("in_call") and s.get("remote_frames", 0) > 0:
            return s
        time.sleep(0.5)
    return ui_remote(ui)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=1.0)
    ap.add_argument("--profile", default="1280x720@30")
    ap.add_argument("--codec", choices=["h264", "h265", "h264_nvenc", "h265_nvenc", "h264_sw", "h265_sw"], default="h264")
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--interval", type=float, default=10.0)
    ap.add_argument("--out", default="")
    ap.add_argument("--no-audio", action="store_true")
    ap.add_argument("--board-kbps", type=int, default=1500,
                    help="板卡发送码率上限（kbps）")
    ap.add_argument("--bwe-min", type=int, default=-1,
                    help="板卡 BWE 最低码率（kbps，-1=不设置）")
    ap.add_argument("--bwe-start", type=int, default=-1,
                    help="板卡 BWE 起始码率（kbps，-1=不设置）")
    ap.add_argument("--bwe-max", type=int, default=-1,
                    help="板卡 BWE 最高码率（kbps，-1=不设置）")
    ap.add_argument("--recv-only", action="store_true",
                    help="只让板卡发视频，PC 只接收")
    ap.add_argument("--software-render", action="store_true")
    ap.add_argument("--rc-schedule", default="",
                    help="连续切档，格式 kbps:秒,kbps:秒,...；"
                         "会同时设置板卡编码目标和 BWE min/start/max")
    args = ap.parse_args()

    w, h, fps = [int(v) for v in args.profile.replace("@", "x").split("x")]
    rc_schedule = []
    if args.rc_schedule:
        for part in args.rc_schedule.split(","):
            kbps_s, sec_s = part.split(":")
            rc_schedule.append((int(kbps_s), float(sec_s)))
    if args.codec in ("h264", "h264_nvenc", "h264_sw"):
        os.environ["WEBRTC_VIDEO_CODEC"] = (
            "h264_nvenc" if args.codec == "h264_nvenc" else "h264_sw")
        os.environ["WC_VIDEO_CODEC"] = "h264_mpp"
        os.environ["WC_PREFER_CODEC"] = "h264"
    else:
        os.environ["WEBRTC_VIDEO_CODEC"] = (
            "h265_nvenc" if args.codec == "h265_nvenc"
            else "h265_sw" if args.codec == "h265_sw" else "auto")
        os.environ["WC_VIDEO_CODEC"] = "auto"
        os.environ["WC_PREFER_CODEC"] = "h265"

    duration = args.minutes * 60.0
    cluster = CrossCluster(PORT, args.transport).start()
    pc_ui = None
    board_ui = None
    samples = []
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "ui_soak_pc")
        bs = cluster.register(board, "ui_soak_board")
        if pcs is None or bs is None:
            raise RuntimeError("注册失败")
        board_id = bs.get("id", 0)

        pc_dev = pcp.pick_device(pcp.devices(pc), "camera")
        board_dev = pcp.pick_device(pcp.devices(board), "camera")
        for c, dev in ((pc, pc_dev), (board, board_dev)):
            ok, err = pcp.apply_device_and_profile(
                c, dev["id"], w, h, fps)
            if not ok:
                raise RuntimeError("apply profile: " + err)

        pc.send("call %d" % board_id)
        for c in (pc, board):
            if pcp.wait_event(c, "peer_connection.state",
                              lambda e: e.get("state") == "connected",
                              30) is None:
                raise RuntimeError("未 connected")
        if args.recv_only:
            board.send("video_on")
            if pcp.wait_event(pc, "remote_video.started", timeout=25) is None:
                raise RuntimeError("PC 未收到板卡视频")
        else:
            pcp.start_video(pc, board)
        if not args.no_audio:
            pcp.start_audio(pc, board)
        pcp.set_rates(pc, 1500, fps)
        if args.board_kbps > 0:
            pcp.set_rates(board, args.board_kbps, fps)
        if args.bwe_min >= 0 or args.bwe_start >= 0 or args.bwe_max >= 0:
            board.send("set_pc_bitrate %d %d %d" %
                       (args.bwe_min, args.bwe_start, args.bwe_max))
            if pcp.wait_event(board, "video_params", timeout=10) is None:
                raise RuntimeError("set_pc_bitrate 无回显")

        def apply_rc(kbps):
            pcp.set_rates(board, kbps, fps)
            board.send("set_pc_bitrate %d %d %d" % (kbps, kbps, kbps))
            print("rc switch -> %dk" % kbps, flush=True)

        if rc_schedule:
            apply_rc(rc_schedule[0][0])
        for c in (pc, board):
            c.send("set_video_stats on 1000")
            c.send("set_audio_stats on 1000")

        ui_duration_ms = int((duration + 60) * 1000)
        script = ["wait %d" % int((duration + 30) * 1000), "exit 0"]
        pc_env = {"QT_QPA_PLATFORM": "xcb",
                  "DISPLAY": os.environ.get("DISPLAY", ":0.0"),
                  "WEBRTC_UI_VIDEO_DIAG": "1"}
        if args.software_render:
            pc_env["WEBRTC_UI_RENDER"] = "sw"
        pc_ui = UiProcess(
            "pc_ui_soak", pc.sock, auto_connect=True,
            exit_after_ms=ui_duration_ms, env=pc_env)
        pc_ui.start(script)
        if not args.recv_only:
            board_ui = RemoteUi(
                "board_ui_soak", board.socket_path, ssh=cluster.ssh,
                env_extra={"QT_QPA_PLATFORM": "wayland",
                           "WAYLAND_DISPLAY": os.environ.get(
                               "WAYLAND_DISPLAY", "wayland-0"),
                           "WEBRTC_UI_VIDEO_DIAG": "1"},
                auto_connect=True)
            board_ui.start(script, exit_after_ms=ui_duration_ms)

        pc_state = wait_ui(pc_ui)
        if pc_state.get("remote_frames", 0) <= 0:
            raise RuntimeError("PC UI 无远端帧: %s" % pc_state)
        if board_ui is not None:
            board_state = wait_ui(board_ui)
            if board_state.get("remote_frames", 0) <= 0:
                raise RuntimeError("board UI 无远端帧: %s" % board_state)
            print("UI ready PC=%s board=%s" % (pc_state, board_state),
                  flush=True)
        else:
            print("UI ready PC=%s" % (pc_state,), flush=True)

        start = time.time()
        last = time.time()
        prev_pc = pcp.snapshot(pc)
        prev_bd = pcp.snapshot(board)

        def counters(snap):
            out = {}
            for s in snap.get("inbound_rtp", []):
                if s.get("kind") == "video":
                    out["decoded"] = int(s.get("frames_decoded", 0) or 0)
                    out["lost"] = int(s.get("packets_lost", 0) or 0)
                    out["recv"] = int(s.get("packets_received", 0) or 0)
            return out

        prev_pc_c = counters(prev_pc)
        prev_bd_c = counters(prev_bd)
        rc_idx = 0
        rc_switch_at = start + (rc_schedule[0][1] if rc_schedule else 0)
        while time.time() - start < duration:
            time.sleep(min(args.interval, max(0.1, duration -
                                              (time.time() - start))))
            now = time.time()
            dt = now - last
            last = now
            while (rc_idx + 1 < len(rc_schedule) and now >= rc_switch_at):
                rc_idx += 1
                apply_rc(rc_schedule[rc_idx][0])
                rc_switch_at += rc_schedule[rc_idx][1]
            p_stats = pcp.snapshot(pc)
            b_stats = pcp.snapshot(board)
            pc_c = counters(p_stats)
            bd_c = counters(b_stats)
            pc_in = (pc_c.get("decoded", 0) - prev_pc_c.get("decoded", 0)) / dt
            bd_in = (bd_c.get("decoded", 0) - prev_bd_c.get("decoded", 0)) / dt
            prev_pc_c, prev_bd_c = pc_c, bd_c
            helpers = board_helpers(cluster.ssh)
            sample = {
                "t": round(now - start, 1),
                "pc_in_fps": round(pc_in, 1),
                "board_in_fps": round(bd_in, 1),
                "pc_stats": p_stats,
                "board_stats": b_stats,
                "pc_proc": proc_stat(pc.proc.pid),
                "pc_ui_proc": proc_stat(pc_ui.proc.pid),
                "board_proc": board_stat(cluster.ssh, board.pid),
                "helper": helpers,
                "pc_ui": ui_remote(pc_ui),
                "board_ui": ui_remote(board_ui) if board_ui else {},
                "rc_kbps": rc_schedule[rc_idx][0] if rc_schedule else 0,
            }
            samples.append(sample)
            print("[%5.0fs] pc_in=%.1f board_in=%.1f "
                  "pcUI=%s/%s@%.1f boardUI=%s/%s@%.1f helper=%d" %
                  (sample["t"], pc_in, bd_in,
                   sample["pc_ui"].get("remote_width"),
                   sample["pc_ui"].get("remote_height"),
                   sample["pc_ui"].get("remote_display_fps", 0),
                   sample["board_ui"].get("remote_width"),
                   sample["board_ui"].get("remote_height"),
                   sample["board_ui"].get("remote_display_fps", 0),
                   helpers["count"]), flush=True)

        result = {
            "args": vars(args),
            "samples": samples,
            "pc_ui_final": ui_remote(pc_ui),
            "board_ui_final": ui_remote(board_ui) if board_ui else {},
        }
        out = args.out or (
            "test/perf/results/%s/ui_soak_%s_%s.json" %
            (time.strftime("%Y-%m-%d"), args.codec, args.profile))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("结果: " + out)
        print("pc_ui_final=" + json.dumps(result["pc_ui_final"]))
        print("board_ui_final=" + json.dumps(result["board_ui_final"]))
        return 0
    finally:
        if pc_ui is not None:
            pc_ui.cleanup()
        if board_ui is not None:
            board_ui.stop()
        cluster.stop()


if __name__ == "__main__":
    sys.exit(main())
