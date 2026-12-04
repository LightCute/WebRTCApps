#!/usr/bin/env python3
"""PC ↔ RK3588 跨机参数/性能测试。

拓扑：PC daemon ↔ 板卡 daemon（云端信令；host 或 relay 媒体）。
测：分辨率/帧率/码率参数是否生效，以及两端 daemon 的 CPU/PSS/线程。

用法示例：
  python3 test/perf/perf_cross_params.py --transport host
  python3 test/perf/perf_cross_params.py --profiles 640x480@30,1280x720@30 \
      --bitrates 500,1500 --audio
"""

import argparse
import json
import os
import sys
import threading
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from common import harness  # noqa: E402
from perf.common.remote import RemoteDaemon, RemoteProbe, Ssh  # noqa: E402
from perf.common.perf_probe import PerfSampler, summarize  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888


def env_text(transport, prefer_codec=""):
    text = (
        "WEBRTC_SERVER=%s\nWEBRTC_SERVER_PORT=%d\n"
        "WEBRTC_STUN=stun:stun.l.google.com:19302\n"
        "WEBRTC_TURN_SERVER=turn:120.79.210.6:3478\n"
        "WEBRTC_TURN_USER=test\nWEBRTC_TURN_PASSWORD=123\n"
        "ICE_TRANSPORTS=%s\n"
        "WEBRTC_MIN_PORT=49152\nWEBRTC_MAX_PORT=65535\n"
        % (SERVER, PORT, transport))
    if prefer_codec:
        text += "WEBRTC_PREFER_CODEC=%s\n" % prefer_codec
    return text


def wait_event(client, event, pred=None, timeout=20):
    return client.wait(event, pred, timeout)


def devices(client):
    client.drain()
    client.send("get_video_devices")
    ev = wait_event(client, "video_devices", timeout=10)
    if ev is None:
        raise RuntimeError("%s: get_video_devices 超时" % client)
    return ev.get("devices", [])


def pick_device(devs, mode):
    if mode == "synthetic":
        for d in devs:
            if d.get("synthetic"):
                return d
        raise RuntimeError("没有 synthetic 设备")
    for d in devs:
        if not d.get("synthetic") and "USB" in (d.get("name") or ""):
            return d
    for d in devs:
        if not d.get("synthetic"):
            return d
    raise RuntimeError("没有真实摄像头")


def profile_supported(client, dev_id, w, h, fps):
    client.drain()
    client.send("get_video_device_capabilities " + dev_id)
    ev = wait_event(client, "video_device_capabilities", timeout=10)
    if ev is None:
        return False
    for fmt in ev.get("formats", []):
        for size in fmt.get("sizes", []):
            if (size.get("width") == w and size.get("height") == h
                    and size.get("selectable")
                    and fps in size.get("fps", [])):
                return True
    return False


def capability_profiles(client, dev_id):
    """返回设备所有 selectable 的 (w, h, fps, pixel_format)。"""
    client.drain()
    client.send("get_video_device_capabilities " + dev_id)
    ev = wait_event(client, "video_device_capabilities", timeout=10)
    if ev is None:
        raise RuntimeError("get_video_device_capabilities 超时")
    out = []
    for fmt in ev.get("formats", []):
        for size in fmt.get("sizes", []):
            if not size.get("selectable"):
                continue
            for fps in size.get("fps", []):
                out.append((int(size.get("width", 0)),
                            int(size.get("height", 0)), int(fps),
                            fmt.get("pixel_format", "")))
    return sorted(set(out), key=lambda x: (x[0] * x[1], x[0], x[1], x[2]))


def wait_render_resolution(client, channel, width, height, timeout):
    """等待 render 通道实际尺寸稳定到目标值。"""
    deadline = time.time() + timeout
    last = {}
    while time.time() < deadline:
        last = render_info(client, channel)
        if (last.get("width"), last.get("height")) == (width, height):
            return last, True
        time.sleep(0.2)
    return last, False


def apply_device_and_profile(client, dev_id, w, h, fps):
    client.drain()
    client.send("set_video_device " + dev_id)
    ev = wait_event(client, "video_device", timeout=15)
    if ev is None or ev.get("result") != "success":
        return False, "set_video_device: %s" % ev
    client.send("set_video_profile %d %d %d" % (w, h, fps))
    ev = wait_event(client, "video_profile", timeout=20)
    if ev is None or ev.get("result") != "success":
        return False, "set_video_profile: %s" % ev
    return True, ""


def start_video(pc, board):
    pc.drain()
    board.drain()
    pc.send("video_on")
    if wait_event(board, "remote_video.started", timeout=25) is None:
        raise RuntimeError("board 未收到 PC 视频")
    board.send("video_on")
    if wait_event(pc, "remote_video.started", timeout=25) is None:
        raise RuntimeError("PC 未收到 board 视频")


def stop_video(pc, board):
    pc.drain()
    board.drain()
    pc.send("video_off")
    if wait_event(board, "remote_video.stopped", timeout=20) is None:
        raise RuntimeError("board 未收到 PC 视频停止")
    board.send("video_off")
    if wait_event(pc, "remote_video.stopped", timeout=20) is None:
        raise RuntimeError("PC 未收到 board 视频停止")


def start_audio(pc, board):
    pc.drain()
    board.drain()
    pc.send("audio_on")
    if wait_event(pc, "audio_switched",
                  lambda e: e.get("result") == "success", 20) is None:
        raise RuntimeError("PC audio_on 失败")
    if wait_event(board, "remote_audio.started", timeout=20) is None:
        raise RuntimeError("board 未收到 PC 音频")
    board.send("audio_on")
    if wait_event(board, "audio_switched",
                  lambda e: e.get("result") == "success", 20) is None:
        raise RuntimeError("board audio_on 失败")
    if wait_event(pc, "remote_audio.started", timeout=20) is None:
        raise RuntimeError("PC 未收到 board 音频")
    for c in (pc, board):
        c.send("set_audio_stats on 1000")
        if wait_event(c, "audio_stats", timeout=10) is None:
            raise RuntimeError("audio_stats 未上报")


def set_rates(client, kbps, fps):
    client.drain()
    client.send("set_bitrate %d" % kbps)
    wait_event(client, "video_params", timeout=10)
    client.send("set_framerate %d" % fps)
    wait_event(client, "video_params", timeout=10)


def video_status(client):
    client.drain()
    client.send("get_video_status")
    return wait_event(client, "video_params", timeout=10) or {}


def audio_stats(client):
    client.drain()
    return wait_event(client, "audio_stats", timeout=5) or {}


def render_info(client, channel="remote", timeout=20.0):
    """查询对端视频在 SHM 通道里的实际分辨率。

    软解（PC H265）首帧可能比硬解（板卡）晚若干秒，固定 1s 查询会读到
    width=0 的旧状态；这里轮询到首帧尺寸就绪或超时。"""
    last = {"width": None, "height": None, "name": None}
    deadline = time.time() + timeout
    while True:
        client.drain()
        client.send("get_video_render " + channel)
        ev = wait_event(client, "video_render", timeout=10) or {}
        last = {"width": ev.get("width"), "height": ev.get("height"),
                "name": ev.get("name")}
        if last["width"] and last["height"]:
            return last
        if time.time() >= deadline:
            return last
        time.sleep(0.5)


def assert_codec(stats, expected, side):
    if expected == "any":
        return
    codecs = []
    for key in ("inbound_rtp", "outbound_rtp"):
        for s in stats.get(key, []):
            if s.get("kind") == "video":
                codecs.append((s.get("codec") or "").lower())
    if not any(expected in c for c in codecs):
        raise RuntimeError("%s 视频 codec 不是 %s: %s" %
                           (side, expected, codecs))


def snapshot(client):
    client.drain()
    client.send("get_stats")
    ev = wait_event(client, "stats", timeout=10) or {}
    out = {"inbound_rtp": [], "outbound_rtp": []}
    for key in out:
        for s in ev.get(key, []):
            if s.get("kind") in ("video", "audio"):
                out[key].append({k: s.get(k) for k in (
                    "kind", "codec", "ssrc", "width", "height", "fps",
                    "packets_received", "packets_sent", "bytes_received",
                    "bytes_sent", "packets_lost", "jitter_ms",
                    "frames_decoded", "frames_dropped", "audio_level",
                    "frames_received", "key_frames_decoded",
                    "jitter_buffer_delay_ms",
                    "jitter_buffer_emitted_count",
                    "total_decode_time_ms", "total_processing_delay_ms",
                    "freeze_count", "total_freezes_duration_ms",
                    "nack_count", "pli_count", "fir_count",
                    "retransmitted_packets_received",
                    "retransmitted_packets_sent",
                    "jitter_buffer_flushes", "packets_discarded",
                    "frames_sent", "total_encode_time_ms",
                    "total_packet_send_delay_ms",
                    "decoder_implementation")})
    out["candidate_pair"] = ev.get("candidate_pair", {})
    return out


def sample_window(pc_pid, board_pid, probe, seconds, interval=0.5):
    pc_sampler = PerfSampler({"pc-daemon": pc_pid}, interval=interval)
    pc_sampler.start()
    remote = {}

    def run_remote():
        remote["samples"] = probe.sample(
            {"board-daemon": board_pid}, seconds, interval)

    t = threading.Thread(target=run_remote)
    t.start()
    time.sleep(seconds)
    pc_sampler.stop()
    t.join()
    pc_summary = summarize(pc_sampler.samples,
                           pc_sampler.samples[0]["t"] if pc_sampler.samples else 0,
                           pc_sampler.samples[-1]["t"] if pc_sampler.samples else 0)
    rs = remote.get("samples", [])
    if len(rs) >= 2:
        board_summary = summarize(rs, rs[0]["t"], rs[-1]["t"])
    else:
        board_summary = {}
    return {"pc": pc_summary, "board": board_summary}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--profiles", default="640x480@30,1280x720@30")
    ap.add_argument("--bitrates", default="500,1500")
    ap.add_argument("--framerates", default="30")
    ap.add_argument("--direction", choices=["pc", "board"], default="pc")
    ap.add_argument("--pc-device", choices=["camera", "synthetic"], default="camera")
    ap.add_argument("--board-device", choices=["camera", "synthetic"], default="camera")
    ap.add_argument("--warmup", type=float, default=5.0)
    ap.add_argument("--window", type=float, default=10.0)
    ap.add_argument("--audio", action="store_true")
    ap.add_argument("--expect-codec",
                    choices=["any", "h264", "h265", "vp8", "vp9"],
                    default="any")
    ap.add_argument("--prefer-codec", choices=["", "h264", "h265"],
                    default="")
    ap.add_argument("--strict-render", action="store_true",
                    help="等待并断言两端 render 分辨率等于请求档位")
    ap.add_argument("--render-timeout", type=float, default=8.0)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    # PC 编解码工厂只认进程环境 WEBRTC_VIDEO_CODEC，不读 .env 里的
    # WEBRTC_PREFER_CODEC；H264 用 h264_sw 强制软件 H264。
    if args.prefer_codec == "h264":
        os.environ["WEBRTC_VIDEO_CODEC"] = "h264_sw"
        board_codec = "h264_mpp"
    elif args.prefer_codec == "h265":
        os.environ["WEBRTC_VIDEO_CODEC"] = "auto"
        board_codec = "auto"
    else:
        board_codec = os.environ.get("WC_VIDEO_CODEC", "auto")

    pc_env = "/tmp/wc_cross_pc.env"
    with open(pc_env, "w") as f:
        f.write(env_text(args.transport, args.prefer_codec))
    harness.ENV = pc_env
    harness.LOG_DIR = "/tmp/wc_cross_pc_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    ssh = Ssh()
    board_env = "/tmp/wc_cross_board.env"
    with open(board_env, "w") as f:
        f.write(env_text(args.transport, args.prefer_codec))
    ssh.put(board_env, "/tmp/wc_cross_board.env")
    ssh.check("chmod 644 /tmp/wc_cross_board.env")

    pc = harness.Daemon("pc", "/tmp/wc_cross_pc.sock")
    board_extra = {
        "WEBRTC_CAPTURE_BACKEND": os.environ.get("WC_CAPTURE", "gst"),
        "WEBRTC_GST_HELPER": "/home/elf/wc_app/mjpeg_gst_helper",
        "WEBRTC_GST_DMABUF": os.environ.get("WC_GST_DMABUF", "1"),
        "WEBRTC_REMOTE_DMABUF": os.environ.get("WC_REMOTE_DMABUF", "1"),
        "WEBRTC_VIDEO_CODEC": board_codec,
    }
    if args.prefer_codec:
        board_extra["WEBRTC_PREFER_CODEC"] = args.prefer_codec
    board = RemoteDaemon(
        "board", "/tmp/wc_cross_board.sock", "/tmp/wc_cross_board.env",
        ssh=ssh, extra_env=board_extra)
    probe = RemoteProbe(ssh)
    results = []
    try:
        pc.start()
        pc.connect()
        board.start()
        pc.send("register cross_pc %s %d" % (SERVER, PORT))
        if wait_event(pc, "signal_client.signed_in") is None:
            raise RuntimeError("PC signed_in 失败")
        board.send("register cross_board %s %d" % (SERVER, PORT))
        ev = wait_event(board, "signal_client.signed_in")
        if ev is None:
            raise RuntimeError("board signed_in 失败")
        board_id = ev.get("id", 0)

        pc_devs = devices(pc)
        board_devs = devices(board)
        pc_dev = pick_device(pc_devs, args.pc_device)
        board_dev = pick_device(board_devs, args.board_device)
        print("PC device: %s | board device: %s" %
              (pc_dev.get("id"), board_dev.get("id")))

        if args.direction == "pc":
            pc.send("call %d" % board_id)
        else:
            pc.send("get_roster")
            roster = wait_event(pc, "signal_client.roster", timeout=5) or {}
            pc_id = next((p["id"] for p in roster.get("peers", [])
                          if p.get("name") == "cross_pc"), 0)
            board.send("call %d" % pc_id)
        if wait_event(pc, "peer_connection.state",
                      lambda e: e.get("state") == "connected", 25) is None:
            raise RuntimeError("PC 未 connected")
        if wait_event(board, "peer_connection.state",
                      lambda e: e.get("state") == "connected", 25) is None:
            raise RuntimeError("board 未 connected")
        time.sleep(0.5)

        if args.profiles == "all":
            cap_profiles = capability_profiles(pc, pc_dev["id"])
            seen = set()
            profiles = []
            for (w, h, fps, _fmt) in cap_profiles:
                key = (w, h, fps)
                if key in seen:
                    continue
                seen.add(key)
                profiles.append(key)
            print("ALL profiles: %s" %
                  ", ".join("%dx%d@%d" % p for p in profiles), flush=True)
        else:
            profiles = []
            for p in args.profiles.split(","):
                wh, fps = p.split("@")
                w, h = wh.split("x")
                profiles.append((int(w), int(h), int(fps)))
        bitrates = [int(x) for x in args.bitrates.split(",")]
        framerates = [int(x) for x in args.framerates.split(",")]

        video_on = False
        for (w, h, pfps) in profiles:
            if not profile_supported(pc, pc_dev["id"], w, h, pfps):
                print("SKIP PC profile %dx%d@%d" % (w, h, pfps))
                continue
            if not profile_supported(board, board_dev["id"], w, h, pfps):
                print("SKIP board profile %dx%d@%d" % (w, h, pfps))
                continue
            ok, err = apply_device_and_profile(pc, pc_dev["id"], w, h, pfps)
            if not ok:
                print("SKIP PC apply: " + err)
                continue
            ok, err = apply_device_and_profile(board, board_dev["id"], w, h, pfps)
            if not ok:
                print("SKIP board apply: " + err)
                continue
            if not video_on:
                start_video(pc, board)
                video_on = True
            time.sleep(1.0)
            if args.strict_render:
                pc_render, pc_ok = wait_render_resolution(
                    pc, "remote", w, h, args.render_timeout)
                board_render, board_ok = wait_render_resolution(
                    board, "remote", w, h, args.render_timeout)
                if not (pc_ok and board_ok):
                    raise RuntimeError(
                        "strict render 失败 %dx%d: board->PC=%sx%s "
                        "PC->board=%sx%s" %
                        (w, h, pc_render.get("width"), pc_render.get("height"),
                         board_render.get("width"), board_render.get("height")))
                render_ok = True
            else:
                pc_render = render_info(pc, "remote")
                board_render = render_info(board, "remote")
                render_ok = True
                if (pc_render.get("width"), pc_render.get("height")) != (w, h):
                    render_ok = False
                    print("WARN board->PC 实际 %sx%s，期望 %dx%d（可能被 QualityScaler 降档）"
                          % (pc_render.get("width"), pc_render.get("height"),
                             w, h), flush=True)
                if (board_render.get("width"), board_render.get("height")) != (w, h):
                    render_ok = False
                    print("WARN PC->board 实际 %sx%s，期望 %dx%d（可能被 QualityScaler 降档）"
                          % (board_render.get("width"), board_render.get("height"),
                             w, h), flush=True)
            for kbps in bitrates:
                for fps in framerates:
                    set_rates(pc, kbps, fps)
                    set_rates(board, kbps, fps)
                    time.sleep(args.warmup)
                    sample = sample_window(pc.proc.pid, board.pid, probe,
                                           args.window)
                    pc_stats = snapshot(pc)
                    board_stats = snapshot(board)
                    assert_codec(pc_stats, args.expect_codec, "PC")
                    assert_codec(board_stats, args.expect_codec, "board")
                    results.append({
                        "transport": args.transport,
                        "direction": args.direction,
                        "profile": "%dx%d@%d" % (w, h, pfps),
                        "bitrate_kbps": kbps,
                        "fps": fps,
                        "pc_status": video_status(pc),
                        "board_status": video_status(board),
                        "pc_render": pc_render,
                        "board_render": board_render,
                        "render_ok": render_ok,
                        "pc_stats": pc_stats,
                        "board_stats": board_stats,
                        "sample": sample,
                    })
                    print("PASS %dx%d@%d %dkbps %dfps pc_cpu=%.1f%% board_cpu=%.1f%%"
                          % (w, h, pfps, kbps, fps,
                             sample["pc"].get("procs", {}).get(
                                 "pc-daemon", {}).get("cpu_percent", 0),
                             sample["board"].get("procs", {}).get(
                                 "board-daemon", {}).get("cpu_percent", 0)),
                          flush=True)

        if args.audio:
            if video_on:
                stop_video(pc, board)
                video_on = False
            start_audio(pc, board)
            time.sleep(args.warmup)
            sample = sample_window(pc.proc.pid, board.pid, probe, args.window)
            results.append({"transport": args.transport, "audio": True,
                            "pc_audio": audio_stats(pc),
                            "board_audio": audio_stats(board),
                            "pc_status": video_status(pc),
                            "board_status": video_status(board),
                            "pc_stats": snapshot(pc),
                            "board_stats": snapshot(board),
                            "sample": sample})
            print("PASS audio pc_cpu=%.1f%% board_cpu=%.1f%%" %
                  (sample["pc"].get("procs", {}).get(
                      "pc-daemon", {}).get("cpu_percent", 0),
                   sample["board"].get("procs", {}).get(
                      "board-daemon", {}).get("cpu_percent", 0)))

        print("cross params ok: %d cases" % len(results))
    finally:
        try:
            pc.send("quit")
        except Exception:
            pass
        try:
            board.send("quit")
        except Exception:
            pass
        time.sleep(0.5)
        try:
            board.stop()
        except Exception:
            pass
        try:
            pc.proc.terminate()
        except Exception:
            pass

    out = args.out or os.path.join(
        _TEST_ROOT, "perf", "results", time.strftime("%Y-%m-%d"),
        "cross_params_%s.json" % time.strftime("%H%M%S"))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w") as f:
        json.dump({"config": vars(args), "results": results}, f, indent=1)
    print("结果: " + out)


if __name__ == "__main__":
    main()
