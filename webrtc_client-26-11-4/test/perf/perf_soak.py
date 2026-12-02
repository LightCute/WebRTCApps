#!/usr/bin/env python3
"""PC ↔ 板卡跨机长稳（持久性）测试。

默认 relay + 720p + 30 分钟，每 30s 采样：
- 两端进程存活、daemon/helper CPU 与 RSS；
- 双向 RTP fps、丢包；
- 结束时判定：末段 fps 中位数 ≥20、helper RSS 增长 ≤50MB、无掉线。

用法：
  python3 test/perf/perf_soak.py --minutes 30
  python3 test/perf/perf_soak.py --transport relay --profile 1280x720@30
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

from common import harness  # noqa: E402
from perf.common.remote import RemoteDaemon, Ssh  # noqa: E402
import perf_cross_params as pcp  # noqa: E402


def board_proc(ssh, pid):
    r = ssh.run("ps -o rss=,%%cpu= -p %d" % pid)
    if r.returncode != 0 or not r.stdout.strip():
        return {"rss_kb": 0, "cpu": 0.0}
    parts = r.stdout.split()
    return {"rss_kb": int(parts[0]), "cpu": float(parts[1])}


def board_helpers(ssh):
    # comm 会被截断到 15 字符，用 args 过滤。
    # 用 [m] 技巧避免把远端 shell/grep 自身算进去。
    r = ssh.run("ps -eo rss=,args= | grep '[m]jpeg_gst_helper --device'")
    rss = 0
    count = 0
    for line in r.stdout.splitlines():
        parts = line.split(None, 1)
        if parts and parts[0].isdigit():
            rss += int(parts[0])
            count += 1
    return {"count": count, "rss_kb": rss}


def cleanup_board(ssh, sock_path):
    """清掉上一次运行残留的 daemon/helper（会额外占一个 helper 计数）。"""
    ssh.run("pkill -f 'mjpeg_gst_helper --device /dev/video21'")
    ssh.run("pkill -f '%s'" % sock_path)
    for _ in range(20):
        r = ssh.run("ps -eo args= | grep -c '[m]jpeg_gst_helper --device'")
        if r.stdout.strip() in ("", "0"):
            break
        time.sleep(0.3)
    time.sleep(0.5)


def pc_rss(pid):
    try:
        with open(f"/proc/{pid}/status") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return 0


def latest_video_stats(client):
    """丢弃积压后取最新一条 video_stats（发送侧 fps）。"""
    client.drain()
    ev = client.wait("video_stats", timeout=4)
    return ev or {}


def video_lost(snapshot):
    total = 0
    for s in snapshot.get("inbound_rtp", []):
        if s.get("kind") == "video":
            total += s.get("packets_lost", 0) or 0
    return total


def video_counters(snapshot):
    """取视频入站累计计数，用于采样窗口差分。"""
    for s in snapshot.get("inbound_rtp", []):
        if s.get("kind") == "video":
            return {
                "decoded": int(s.get("frames_decoded", 0) or 0),
                "dropped": int(s.get("frames_dropped", 0) or 0),
                "lost": int(s.get("packets_lost", 0) or 0),
                "received": int(s.get("packets_received", 0) or 0),
            }
    return {"decoded": 0, "dropped": 0, "lost": 0, "received": 0}


def window_rates(now, prev, seconds):
    """把累计计数差分成接收 fps 和窗口丢包率。"""
    seconds = max(0.001, seconds)
    lost = max(0, now["lost"] - prev["lost"])
    received = max(0, now["received"] - prev["received"])
    return {
        "decoded_fps": max(0, now["decoded"] - prev["decoded"]) / seconds,
        "dropped": max(0, now["dropped"] - prev["dropped"]),
        "lost": lost,
        "loss_pct": 100.0 * lost / max(1, lost + received),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--transport", choices=["host", "relay"], default="relay")
    ap.add_argument("--profile", default="1280x720@30")
    ap.add_argument("--bitrate", type=int, default=1500)
    ap.add_argument("--minutes", type=float, default=30.0)
    ap.add_argument("--interval", type=float, default=30.0)
    ap.add_argument("--max-loss-pct", type=float, default=5.0)
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    w, h, fps = [int(v) for v in args.profile.replace("@", "x").split("x")]
    pc_env = "/tmp/wc_soak_pc.env"
    with open(pc_env, "w") as f:
        f.write(pcp.env_text(args.transport))
    harness.ENV = pc_env
    harness.LOG_DIR = "/tmp/wc_soak_pc_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    ssh = Ssh()
    board_env = "/tmp/wc_soak_board.env"
    with open(board_env, "w") as f:
        f.write(pcp.env_text(args.transport))
    ssh.put(board_env, "/tmp/wc_soak_board.env")
    ssh.check("chmod 644 /tmp/wc_soak_board.env")

    pc = harness.Daemon("pc", "/tmp/wc_soak_pc.sock")
    board = RemoteDaemon(
        "board", "/tmp/wc_soak_board.sock", "/tmp/wc_soak_board.env",
        ssh=ssh,
        extra_env={
            "WEBRTC_CAPTURE_BACKEND": os.environ.get("WC_CAPTURE", "gst"),
            "WEBRTC_GST_HELPER": "/home/elf/wc_app/mjpeg_gst_helper",
            "WEBRTC_GST_DMABUF": os.environ.get("WC_GST_DMABUF", "1"),
            "WEBRTC_REMOTE_DMABUF": os.environ.get("WC_REMOTE_DMABUF", "1"),
        })
    samples = []
    started = time.time()
    try:
        cleanup_board(ssh, board.socket_path)
        pc.start()
        pc.connect()
        board.start()
        pc.send("register soak_pc %s %d" % (pcp.SERVER, pcp.PORT))
        if pcp.wait_event(pc, "signal_client.signed_in") is None:
            raise SystemExit("PC signed_in 失败")
        board.send("register soak_board %s %d" % (pcp.SERVER, pcp.PORT))
        ev = pcp.wait_event(board, "signal_client.signed_in")
        if ev is None:
            raise SystemExit("board signed_in 失败")
        board_id = ev.get("id", 0)

        pc_dev = pcp.pick_device(pcp.devices(pc), "camera")
        board_dev = pcp.pick_device(pcp.devices(board), "camera")
        for c, d in ((pc, pc_dev), (board, board_dev)):
            ok, err = pcp.apply_device_and_profile(c, d["id"], w, h, fps)
            if not ok:
                raise SystemExit("apply profile 失败: " + err)
        pc.send("call %d" % board_id)
        if pcp.wait_event(pc, "peer_connection.state",
                          lambda e: e.get("state") == "connected",
                          25) is None:
            raise SystemExit("PC 未 connected")
        if pcp.wait_event(board, "peer_connection.state",
                          lambda e: e.get("state") == "connected",
                          25) is None:
            raise SystemExit("board 未 connected")
        # 通话建立后再开视频（空闲 video_on 不会建远端轨）。
        pcp.start_video(pc, board)
        pcp.set_rates(pc, args.bitrate, fps)
        pcp.set_rates(board, args.bitrate, fps)
        # get_stats 里没有 fps 字段，持续统计要用 video_stats。
        for c in (pc, board):
            c.send("set_video_stats on 1000")
        time.sleep(1.0)
        last_t = time.time()
        soak_start = last_t
        prev_pc = video_counters(pcp.snapshot(pc))
        prev_bd = video_counters(pcp.snapshot(board))
        print("长稳开始：%s %s %dkbps %.0f 分钟" %
              (args.transport, args.profile, args.bitrate, args.minutes),
              flush=True)

        deadline = soak_start + args.minutes * 60
        idx = 0
        while time.time() < deadline:
            time.sleep(args.interval)
            idx += 1
            pc_alive = pc.proc.poll() is None
            board_alive = ssh.run("test -d /proc/%d" % board.pid).returncode == 0
            if not (pc_alive and board_alive):
                raise SystemExit("进程退出: pc=%s board=%s" %
                                 (pc_alive, board_alive))
            p_stats = pcp.snapshot(pc)
            b_stats = pcp.snapshot(board)
            now_t = time.time()
            dt = now_t - last_t
            cur_pc = video_counters(p_stats)
            cur_bd = video_counters(b_stats)
            pc_rates = window_rates(cur_pc, prev_pc, dt)
            bd_rates = window_rates(cur_bd, prev_bd, dt)
            prev_pc, prev_bd, last_t = cur_pc, cur_bd, now_t
            vs_pc = latest_video_stats(pc)
            vs_bd = latest_video_stats(board)
            helpers = board_helpers(ssh)
            bp = board_proc(ssh, board.pid)
            sample = {
                "t": round(time.time() - soak_start, 1),
                "pc_rss_kb": pc_rss(pc.proc.pid),
                "board_rss_kb": bp["rss_kb"],
                "board_cpu": bp["cpu"],
                "helper_count": helpers["count"],
                "helper_rss_kb": helpers["rss_kb"],
                "pc_out_fps": vs_pc.get("fps", 0),
                "board_out_fps": vs_bd.get("fps", 0),
                "pc_in_fps": round(pc_rates["decoded_fps"], 1),
                "board_in_fps": round(bd_rates["decoded_fps"], 1),
                "pc_in_dropped": pc_rates["dropped"],
                "board_in_dropped": bd_rates["dropped"],
                "pc_loss_pct": round(pc_rates["loss_pct"], 3),
                "board_loss_pct": round(bd_rates["loss_pct"], 3),
                "pc_lost": video_lost(p_stats),
                "board_lost": video_lost(b_stats),
                "candidate": p_stats.get("candidate_pair", {}),
            }
            samples.append(sample)
            print("[%4.0fs] fps pc_out=%.0f board_out=%.0f "
                  "in pc=%.1f board=%.1f helper=%d/%dMB "
                  "lost=%d/%d loss=%.2f%%/%.2f%%" %
                  (sample["t"], sample["pc_out_fps"], sample["board_out_fps"],
                   sample["pc_in_fps"], sample["board_in_fps"],
                   helpers["count"], helpers["rss_kb"] // 1024,
                   sample["pc_lost"], sample["board_lost"],
                   sample["pc_loss_pct"], sample["board_loss_pct"]),
                  flush=True)

        tail = samples[len(samples) // 2:] or samples
        tail = [s for s in tail if s["t"] >= samples[-1]["t"] - 600] or tail
        fps_med = {
            "pc_out": statistics.median([s["pc_out_fps"] for s in tail]),
            "board_out": statistics.median([s["board_out_fps"] for s in tail]),
            "pc_in": statistics.median([s["pc_in_fps"] for s in tail]),
            "board_in": statistics.median([s["board_in_fps"] for s in tail]),
        }
        loss_max = max([max(s["pc_loss_pct"], s["board_loss_pct"])
                        for s in samples] or [0.0])
        base = next((s["helper_rss_kb"] for s in samples if s["t"] >= 120),
                    samples[0]["helper_rss_kb"])
        growth = samples[-1]["helper_rss_kb"] - base
        result = {
            "args": vars(args),
            "started": time.strftime("%Y-%m-%d %H:%M:%S",
                                     time.localtime(started)),
            "samples": samples,
            "tail_fps_median": fps_med,
            "max_window_loss_pct": loss_max,
            "helper_rss_growth_kb": growth,
        }
        print("结束：末段 fps 中位数 pc_out=%.1f board_out=%.1f "
              "pc_in=%.1f board_in=%.1f 最大窗口丢包=%.2f%% "
              "helper RSS 增长=%.0fMB" %
              (fps_med["pc_out"], fps_med["board_out"], fps_med["pc_in"],
               fps_med["board_in"], loss_max, growth / 1024))

        ok = True
        if (fps_med["pc_out"] < 20 or fps_med["board_out"] < 20 or
                fps_med["pc_in"] < 20 or fps_med["board_in"] < 20):
            print("FAIL: 末段 fps 低于 20"); ok = False
        if loss_max > args.max_loss_pct:
            print("FAIL: 窗口丢包率超过 %.1f%%" % args.max_loss_pct)
            ok = False
        if growth > 50 * 1024:
            print("FAIL: helper RSS 增长超过 50MB"); ok = False
        if any(s["helper_count"] > 1 for s in samples):
            print("FAIL: 长稳期间出现多个 helper"); ok = False

        out = args.out or ("test/perf/results/" +
                           time.strftime("%Y-%m-%d") + "/soak_%dx%d.json" %
                           (w, h))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print("结果: " + out)
        print("soak ok" if ok else "soak FAILED")
        return 0 if ok else 1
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


if __name__ == "__main__":
    sys.exit(main())
