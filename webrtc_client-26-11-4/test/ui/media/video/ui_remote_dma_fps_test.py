#!/usr/bin/env python3
"""板卡远端 DMA 渲染回归：tick / 1080p 页对齐。

用法（PC 上运行，板卡免密 SSH）：
  python3 test/ui/media/video/ui_remote_dma_fps_test.py --mode tick
  python3 test/ui/media/video/ui_remote_dma_fps_test.py --mode 1080p

- tick：板卡 UI offscreen，只开 PC 视频（远端 only），验证 tick=16ms、
  displayFps 不再被 200ms 定时器压到 5fps；
- 1080p：板卡 UI Wayland 可见，验证 OpenGL、1920x1080、
  DmaBuf UV 页对齐与 displayFps。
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

from ui.common.cross_fixture import CrossCluster  # noqa: E402
from perf.common import remote  # noqa: E402
from perf.common.remote import RemoteUi  # noqa: E402

PORT = 9971


def real_camera(client):
    client.drain()
    client.send("get_video_devices")
    ev = client.wait("video_devices", timeout=10) or {}
    for dev in ev.get("devices", []):
        if not dev.get("synthetic"):
            return dev.get("id")
    return "synthetic_hd"


def remote_render(ui):
    state = ui.state()
    return state.get("video", {}).get("render", {}).get("remote", {}), \
        state.get("video", {}).get("render", {})


def wait_remote_frames(ui, timeout=25):
    end = time.time() + timeout
    while time.time() < end:
        remote, render = remote_render(ui)
        if remote.get("frames", 0) > 0:
            return remote, render
        time.sleep(0.5)
    return remote_render(ui)


def wait_remote_size(ui, width, height, timeout=10.0):
    end = time.time() + timeout
    last = {}
    while time.time() < end:
        last = remote_render(ui)[0]
        if (last.get("width"), last.get("height")) == (width, height):
            return last
        time.sleep(0.2)
    raise RuntimeError("远端 UI 未切到 %dx%d: %s" % (width, height, last))


def wait_remote_progress(ui, timeout=10.0):
    """等待远端 frames/displayFps 在最后一次重连后真正恢复。"""
    start = remote_render(ui)[0]
    base = start.get("frames", 0) or 0
    end = time.time() + timeout
    last = start
    while time.time() < end:
        last = remote_render(ui)[0]
        if (last.get("frames", 0) or 0) > base + 2 and \
                (last.get("displayFps", 0) or 0) > 0:
            return last
        time.sleep(0.25)
    return last


def parse_profiles(text):
    out = []
    for item in text.split(","):
        item = item.strip()
        if not item:
            continue
        wh, fps = item.split("@")
        w, h = wh.split("x")
        out.append((int(w), int(h), int(fps)))
    return out


def run_mode(args):
    mode = args.mode
    transport = args.transport
    remote.BOARD_BIN = os.environ.get(
        "WC_BOARD_BIN", "/home/elf/wc_app/webrtc_engine_main")
    remote.BOARD_UI = os.environ.get(
        "WC_BOARD_UI", "/home/elf/wc_app/qt_console")
    cluster = CrossCluster(PORT, transport).start()
    ui = None
    try:
        pc = cluster.daemon("a")
        board = cluster.board
        pcs = cluster.register(pc, "pc_dma_diag")
        bs = cluster.register(board, "board_dma_diag")
        if pcs is None or bs is None:
            raise RuntimeError("注册失败")
        board_id = bs.get("id", 0)

        dev = real_camera(pc)
        pc.send("set_video_device %s" % dev)
        pc.wait("video_device", lambda e: e.get("result") == "success",
                timeout=10)
        # tick 用例用 640x480：offscreen 软件画布在 720p/1080p 下本身很慢，
        # 会掩盖 tick 修复；640 可以单独验证 tick 是否 16ms。
        profile = "1920 1080 30" if mode == "1080p" else "640 480 30"
        pc.send("set_video_profile " + profile)
        pc.wait("video_profile", lambda e: e.get("result") == "success",
                timeout=15)
        pc.send("video_on")
        pc.wait("video.state", lambda e: e.get("enabled") is True,
                timeout=20)
        # 板卡只收远端：video_off 保持默认；本地源不参与 tick。
        pc.send("call %d" % board_id)
        if pc.wait("peer_connection.state",
                   lambda e: e.get("state") == "connected", timeout=30) is None:
            raise RuntimeError("PC 未 connected")
        if board.wait("data_channel.state",
                      lambda e: e.get("state") == "open", timeout=30) is None:
            raise RuntimeError("board DC 未 open")
        time.sleep(1)

        env = {
            "WEBRTC_UI_VIDEO_DIAG": "1",
            "WEBRTC_UI_GL_DEBUG": "1",
        }
        if mode == "1080p":
            env["QT_QPA_PLATFORM"] = "wayland"
            env["WAYLAND_DISPLAY"] = os.environ.get("WAYLAND_DISPLAY",
                                                    "wayland-0")
        ui = RemoteUi("remote_dma_%s" % mode, board.socket_path,
                      ssh=cluster.ssh, env_extra=env, auto_connect=True)
        remote_shot = ""
        if args.screenshot:
            remote_shot = "/tmp/wc_remote_dma_%s.png" % mode
        switches = parse_profiles(args.switch_profiles)
        # 切档本身要占时间；UI 脚本必须活得比“切档 + hold”更久，
        # 否则 stress 轮次会在采样结束前自己 exit，表现为 displayFps=0。
        switch_budget_s = (len(switches) * max(1, args.switch_rounds) *
                           max(1.0, args.render_timeout * 0.5))
        script = ["wait %d" %
                  int((args.hold + 30 + switch_budget_s) * 1000)]
        if remote_shot:
            script.append("screenshot " + remote_shot)
        script.append("exit 0")
        ui.start(script, exit_after_ms=int(
            (args.hold + 90 + switch_budget_s) * 1000))

        remote_stats, render = wait_remote_frames(
            ui, timeout=max(25, args.startup_timeout))
        if not remote_stats or remote_stats.get("frames", 0) <= 0:
            raise RuntimeError("UI 未收到远端帧: %s" % (render,))
        time.sleep(1)

        for round_idx in range(max(1, args.switch_rounds)):
            for (sw, sh, sfps) in switches:
                pc.send("set_video_profile %d %d %d" % (sw, sh, sfps))
                ev = pc.wait("video_profile",
                             lambda e: e.get("result") == "success", timeout=20)
                if ev is None:
                    raise RuntimeError("切换 %dx%d@%d 失败" %
                                       (sw, sh, sfps))
                switched = wait_remote_size(ui, sw, sh, args.render_timeout)
                print("switch[%d] %dx%d@%d -> ui %sx%s frames=%s srcFps=%s" %
                      (round_idx, sw, sh, sfps, switched.get("width"),
                       switched.get("height"), switched.get("frames"),
                       switched.get("sourceFps")), flush=True)

        if switches:
            progress = wait_remote_progress(ui, args.render_timeout)
            print("post-switch ui %sx%s frames=%s dispFps=%s" %
                  (progress.get("width"), progress.get("height"),
                   progress.get("frames"), progress.get("displayFps")),
                  flush=True)
        time.sleep(1)
        s0 = remote_render(ui)[0]
        t0 = time.time()
        last_frames = s0.get("frames", 0) or 0
        last_t = t0
        series = []
        while True:
            elapsed = time.time() - t0
            if elapsed >= args.hold:
                break
            sleep_s = min(args.sample_interval,
                          max(0.1, args.hold - elapsed))
            time.sleep(sleep_s)
            cur, _ = remote_render(ui)
            now = time.time()
            dt = now - last_t
            frames = cur.get("frames", 0) or 0
            fps = (frames - last_frames) / dt if dt > 0 else 0.0
            series.append({"t": round(now - t0, 1), "fps": fps,
                           "frames": frames,
                           "srcFps": cur.get("sourceFps", 0)})
            last_frames, last_t = frames, now

        s1, render = remote_render(ui)
        tail_n = max(3, len(series) // 4)
        tail = series[-tail_n:] or series
        display_fps = statistics.median([x["fps"] for x in tail]) if tail else 0
        src_fps = s1.get("sourceFps", 0)
        switches = parse_profiles(args.switch_profiles)
        expected_w, expected_h = ((switches[-1][0], switches[-1][1])
                                  if switches else (1920, 1080))
        print("mode=%s backend=%s %sx%s srcFps=%.1f dispFps=%.1f "
              "frames=%s hold=%.0fs samples=%d" %
              (mode, render.get("backend"), s1.get("width"),
               s1.get("height"), src_fps, display_fps, s1.get("frames"),
               args.hold, len(series)), flush=True)
        if series:
            print("samples: " + " ".join(
                "%.1f@%.0fs" % (x["fps"], x["t"]) for x in series[-6:]),
                flush=True)

        if remote_shot:
            deadline = time.time() + 90
            while time.time() < deadline:
                if ui.ssh.run("test -s %s" % remote_shot).returncode == 0:
                    break
                time.sleep(2)
            else:
                raise RuntimeError("UI 截图未生成: %s" % remote_shot)
            ui.ssh.get(remote_shot, args.screenshot)
            print("screenshot: " + args.screenshot, flush=True)

        if mode == "1080p":
            if render.get("backend") != "opengl":
                raise RuntimeError("1080p 未走 OpenGL: %s" % render)
            if (s1.get("width"), s1.get("height")) != (expected_w, expected_h):
                raise RuntimeError("远端不是 %dx%d: %s" %
                                   (expected_w, expected_h, s1))
            if display_fps < 20:
                raise RuntimeError("1080p displayFps 过低: %.1f" % display_fps)
            if src_fps > 0 and display_fps < src_fps * 0.6:
                raise RuntimeError("1080p displayFps/source 比例过低: "
                                   "%.1f / %.1f" % (display_fps, src_fps))
        else:
            # offscreen 软件画布本身有转换成本；这里验证的是 tick 不再是 5Hz，
            # 而不是软件渲染的绝对性能。
            if display_fps < 10:
                raise RuntimeError("tick 修复后 displayFps 过低: %.1f" %
                                   display_fps)

        log = ui.ssh.run("grep -E 'dma import disabled|VideoStage diag|"
                         "VideoStage tick interval|GL output avg' "
                         "/tmp/%s.stdout" % ui.name).stdout
        if log.strip():
            print("ui log:", log.strip().replace("\n", " | "), flush=True)
        if mode == "1080p" and "dma import disabled" in log:
            raise RuntimeError("1080p 仍出现 dma import disabled")
        print("PASS mode=%s" % mode, flush=True)
        return 0
    finally:
        if ui is not None:
            ui.stop()
        cluster.stop()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", choices=["tick", "1080p"], required=True)
    ap.add_argument("--transport", choices=["host", "relay"], default="host")
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--hold", type=float, default=6.0,
                    help="首帧后持续采样秒数（长稳用 600）")
    ap.add_argument("--sample-interval", type=float, default=5.0)
    ap.add_argument("--startup-timeout", type=float, default=25.0)
    ap.add_argument("--switch-profiles", default="",
                    help="首帧后依次切到的档位，如 1280x720@30,1920x1080@30")
    ap.add_argument("--switch-rounds", type=int, default=1,
                    help="重复切换序列的轮数")
    ap.add_argument("--render-timeout", type=float, default=10.0)
    ap.add_argument("--screenshot", default="",
                    help="本地 PNG 路径；远端先 screenshot 再 scp 回来")
    args = ap.parse_args()
    return run_mode(args)


if __name__ == "__main__":
    sys.exit(main())
