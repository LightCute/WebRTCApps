#!/usr/bin/env python3
"""SHM viewer 自适应渲染（phase 2）测试。

两个本地 daemon + 云端信令：offerer 用合成源发视频，answerer 写 SHM。
viewer 以 offscreen 模式运行，写 `--stats-json` 周期快照；测试据此断言：

  T1 显示节拍：--render-fps 5 → display≈5、source≈30、skipped>0
  T2 帧率变化：set_framerate 10 → source≈10；恢复 30 → ≈30
  T3 分辨率变化：切 synthetic_hd → 1280x720；切回 640x480
  T4 无信号：video_off → stale=true；video_on → stale=false 且恢复
"""

import json
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import audio_config_test  # noqa: E402
from audio_config_test import Daemon, SERVER, PORT, fail, drop_event  # noqa
if os.environ.get("WC_TEST_ENV"):
    audio_config_test.ENV = os.environ["WC_TEST_ENV"]
audio_config_test.LOG_DIR = "/tmp/wc_shm_viewer_adapt_logs"

VIEWER = ("/home/light/webrtc/checkout/src/apps/ui/qt_shm_viewer/"
          "build/qt_shm_viewer")
SOCK_O = "/tmp/wc_shm_viewer_adapt_o.sock"
SOCK_A = "/tmp/wc_shm_viewer_adapt_a.sock"
STATS = "/tmp/wc_shm_viewer_adapt_stats.json"
ERRLOG = "/tmp/wc_shm_viewer_adapt_stderr.log"


def read_stats():
    try:
        with open(STATS) as f:
            lines = [l for l in f if l.strip().startswith("{")]
        return json.loads(lines[-1]) if lines else None
    except (OSError, json.JSONDecodeError):
        return None


def wait_stats(pred, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        st = read_stats()
        if st is not None and pred(st):
            return st
        time.sleep(0.05)
    fail(f"stats 条件未满足: {read_stats()}")


def start_viewer(name, timeout_s, render_fps=60):
    if os.path.exists(STATS):
        os.unlink(STATS)
    env = os.environ.copy()
    env["QT_QPA_PLATFORM"] = "offscreen"
    cmd = [VIEWER, "--shm-name", name, "--frames", "0",
           "--timeout", str(timeout_s), "--render-fps", str(render_fps),
           "--stale-ms", "1000", "--stats-json", STATS,
           "--stats-interval-ms", "200"]
    return subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                            stderr=open(ERRLOG, "w"), env=env)


def wait_viewer(proc, timeout):
    try:
        rc = proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        fail("viewer 超时未退出")
    if rc != 0:
        try:
            err = open(ERRLOG).read()[-600:]
        except OSError:
            err = ""
        fail(f"viewer rc={rc}: {err}")


def check_alive(*ds):
    for d in ds:
        rc = d.proc.poll()
        if rc is not None:
            fail(f"{d.role}: daemon 已退出 rc={rc}")


def setup_call(offerer, answerer):
    for d in (offerer, answerer):
        d.start()
    for d in (offerer, answerer):
        d.connect()
    offerer.send(f"register shm_view_o {SERVER} {PORT}")
    answerer.send(f"register shm_view_a {SERVER} {PORT}")
    for d in (offerer, answerer):
        if not d.wait("signal_client.signed_in", timeout=10):
            fail(f"{d.role}: not signed in")
    offerer.send("set_video_device synthetic")
    if not offerer.wait("video_device",
                        lambda e: e.get("result") == "success", 5):
        fail("set_video_device synthetic 失败")
    offerer.send("start_video")
    if not offerer.wait("video.state",
                        lambda e: e.get("enabled") is True, 5):
        fail("start_video 失败")
    aid = None
    for _ in range(10):
        offerer.send("get_roster")
        ev = offerer.wait("signal_client.roster", timeout=5)
        if ev:
            for p in ev.get("peers", []):
                if p["name"] == "shm_view_a":
                    aid = p["id"]
        if aid:
            break
        time.sleep(0.5)
    if not aid:
        fail("roster 中找不到 answerer")
    offerer.send(f"call {aid}")
    for d in (offerer, answerer):
        if not d.wait("peer_connection.state",
                      lambda e: e.get("state") == "connected", 20):
            fail(f"{d.role}: 未 connected")
    ev = answerer.wait("video_render",
                       lambda e: e.get("ready") is True, timeout=20)
    if ev is None:
        fail("answerer 未收到 video_render(ready)")
    return ev["name"]


def main():
    offerer = Daemon("shm_view_o", SOCK_O)
    answerer = Daemon("shm_view_a", SOCK_A)
    viewer = None
    try:
        name = setup_call(offerer, answerer)
        check_alive(offerer, answerer)

        # T1 显示节拍：render 5fps，源 30fps
        viewer = start_viewer(name, timeout_s=5, render_fps=5)
        st = wait_stats(lambda s: s["frames"] >= 5, timeout=4)
        if not (2 <= st["display_fps"] <= 8):
            fail(f"T1 display_fps 异常: {st}")
        if not (20 <= st["source_fps"] <= 40):
            fail(f"T1 source_fps 异常: {st}")
        if st["skipped"] <= 0:
            fail(f"T1 未产生跳过: {st}")
        if st["stale"]:
            fail(f"T1 不应 stale: {st}")
        wait_viewer(viewer, timeout=15)
        viewer = None
        print(f"T1 pacing OK display={st['display_fps']:.1f} "
              f"source={st['source_fps']:.1f} skipped={st['skipped']}")

        # T2 帧率变化：30 → 10 → 30
        viewer = start_viewer(name, timeout_s=10, render_fps=60)
        wait_stats(lambda s: 20 <= s["source_fps"] <= 40, timeout=4)
        drop_event(offerer, "video_switched")
        offerer.send("set_framerate 10")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success", 10):
            fail("set_framerate 10 失败")
        st10 = wait_stats(lambda s: 5 <= s["source_fps"] <= 15, timeout=4)
        drop_event(offerer, "video_switched")
        offerer.send("set_framerate 30")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success", 10):
            fail("set_framerate 30 失败")
        st30 = wait_stats(lambda s: 20 <= s["source_fps"] <= 40, timeout=4)
        wait_viewer(viewer, timeout=20)
        viewer = None
        print(f"T2 fps change OK 10fps→{st10['source_fps']:.1f} "
              f"30fps→{st30['source_fps']:.1f}")

        # T3 分辨率变化：640x480 → 1280x720 → 640x480
        viewer = start_viewer(name, timeout_s=9, render_fps=60)
        wait_stats(lambda s: s["width"] == 640 and s["height"] == 480,
                   timeout=4)
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic_hd")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 10):
            fail("切 synthetic_hd 失败")
        st_hd = wait_stats(lambda s: s["width"] == 1280 and s["height"] == 720,
                           timeout=5)
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 10):
            fail("切回 synthetic 失败")
        st_sd = wait_stats(lambda s: s["width"] == 640 and s["height"] == 480,
                           timeout=5)
        wait_viewer(viewer, timeout=20)
        viewer = None
        print(f"T3 resolution OK {st_hd['width']}x{st_hd['height']} → "
              f"{st_sd['width']}x{st_sd['height']}")

        # T4 无信号：video_off → stale，video_on → 恢复
        viewer = start_viewer(name, timeout_s=10, render_fps=60)
        st_ok = wait_stats(lambda s: s["frames"] >= 5 and not s["stale"],
                           timeout=4)
        drop_event(offerer, "video_switched")
        offerer.send("video_off")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success"
                            and e.get("enabled") is False, 20):
            fail("video_off 失败")
        st_off = wait_stats(lambda s: s["stale"] is True, timeout=5)
        frames_off = st_off["frames"]
        drop_event(offerer, "video_switched")
        offerer.send("video_on")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success"
                            and e.get("enabled") is True, 20):
            fail("video_on 失败")
        st_on = wait_stats(lambda s: s["stale"] is False
                           and s["frames"] > frames_off, timeout=6)
        check_alive(offerer, answerer)
        wait_viewer(viewer, timeout=20)
        viewer = None
        print(f"T4 stale OK frames {st_ok['frames']}→{frames_off}→"
              f"{st_on['frames']}")

        print("shm viewer adapt test ok")
    finally:
        if viewer is not None:
            try:
                viewer.kill()
                viewer.wait(timeout=5)
            except Exception:
                pass
        for d in (offerer, answerer):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        for d in (offerer, answerer):
            if d.proc is not None:
                try:
                    d.proc.terminate()
                    d.proc.wait(timeout=5)
                except Exception:
                    pass


if __name__ == "__main__":
    main()
