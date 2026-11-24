#!/usr/bin/env python3
"""SHM viewer 自适应渲染（phase 2）测试。

两个本地 daemon + 云端信令：offerer 用合成源发视频，answerer 写 SHM。
viewer 以 offscreen 模式运行，写 `--stats-json` 周期快照；测试据此断言：

  T0 RateMeter 纯逻辑单测（1s 窗口 / 长间隔恢复 / 稀疏 5fps / 停流归零）
  T1 显示节拍：--render-fps 5 → display≈5、source≈30、skipped>0、pending≤1
  T2 帧率变化：set_framerate 10 → source≈10；恢复 30 → ≈30
  T3 分辨率变化：切 synthetic_hd → 1280x720；切回 640x480
  T4 无信号/恢复：video_off → stale=true 且 fps 归零；video_on → stale=false、fps≈30
"""

import json
import os
import subprocess
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

import common.harness as harness  # noqa: E402
from common import paths  # noqa: E402
from common.harness import Daemon, SERVER, PORT, fail, drop_event  # noqa
if os.environ.get("WC_TEST_ENV"):
    harness.ENV = os.environ["WC_TEST_ENV"]
harness.LOG_DIR = "/tmp/wc_shm_viewer_adapt_logs"

VIEWER = paths.VIEWER
VIEWER_SRC = paths.VIEWER_SRC
# rate_meter.h 已随 UI common 重构迁到 apps/ui/common/shm_video/。
COMMON_SHM_SRC = os.path.normpath(
    os.path.join(paths.VIEWER_SRC, "..", "..", "common", "shm_video"))
RATE_METER_SRC = os.path.normpath(
    os.path.join(paths.VIEWER_SRC, "..", "test", "rate_meter_test.cc"))
RATE_METER_BIN = "/tmp/wc_rate_meter_test"
SOCK_O = "/tmp/wc_shm_viewer_adapt_o.sock"
SOCK_A = "/tmp/wc_shm_viewer_adapt_a.sock"
STATS = "/tmp/wc_shm_viewer_adapt_stats.json"
ERRLOG = "/tmp/wc_shm_viewer_adapt_stderr.log"


def run_rate_meter_unit():
    r = subprocess.run(
        ["g++", "-std=c++17", "-O2", "-I", VIEWER_SRC, "-I", COMMON_SHM_SRC,
         RATE_METER_SRC, "-o", RATE_METER_BIN],
        capture_output=True, text=True)
    if r.returncode != 0:
        fail(f"RateMeter 编译失败: {r.stderr[-500:]}")
    r = subprocess.run([RATE_METER_BIN], capture_output=True, text=True)
    if r.returncode != 0:
        fail(f"RateMeter 单测失败: {r.stdout} {r.stderr}")
    print("T0 RateMeter unit OK")


def read_stats():
    try:
        with open(STATS) as f:
            lines = [l for l in f if l.strip().startswith("{")]
        return json.loads(lines[-1]) if lines else None
    except (OSError, json.JSONDecodeError):
        return None


def wait_stats(proc, pred, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            try:
                err = open(ERRLOG).read()[-600:]
            except OSError:
                err = ""
            fail(f"viewer 提前退出 rc={proc.returncode}: {err}")
        st = read_stats()
        if st is not None and pred(st):
            return st
        time.sleep(0.05)
    fail(f"stats 条件未满足: {read_stats()}")


def start_viewer(name, timeout_s=60, render_fps=60):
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


def stop_viewer(proc):
    if proc is None:
        return
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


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
    offerer.send("video_on")
    if not offerer.wait("video.state",
                        lambda e: e.get("enabled") is True, 5):
        fail("video_on 失败")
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
                       lambda e: e.get("channel") == "remote"
                       and e.get("ready") is True, timeout=20)
    if ev is None:
        fail("answerer 未收到 remote video_render(ready)")
    return ev["name"]


def main():
    offerer = Daemon("shm_view_o", SOCK_O)
    answerer = Daemon("shm_view_a", SOCK_A)
    viewer = None
    try:
        run_rate_meter_unit()
        name = setup_call(offerer, answerer)
        check_alive(offerer, answerer)

        # T1 显示节拍：render 5fps，源 30fps；pending 恒 0/1，skipped>0
        #（旧队列模型会读满所有帧、skipped=0，因此这条断言区分新模型）。
        viewer = start_viewer(name, 60, render_fps=5)
        st = wait_stats(viewer, lambda s: s["frames"] >= 5, timeout=5)
        if not (2 <= st["display_fps"] <= 8):
            fail(f"T1 display_fps 异常: {st}")
        if not (20 <= st["source_fps"] <= 40):
            fail(f"T1 source_fps 异常: {st}")
        if st["skipped"] <= 0:
            fail(f"T1 未产生跳过: {st}")
        if st["pending"] > 1:
            fail(f"T1 pending 超过 1: {st}")
        if st["stale"]:
            fail(f"T1 不应 stale: {st}")
        stop_viewer(viewer)
        viewer = None
        print(f"T1 pacing OK display={st['display_fps']:.1f} "
              f"source={st['source_fps']:.1f} skipped={st['skipped']} "
              f"pending={st['pending']}")

        # T2 帧率变化：30 → 10 → 30（1s 窗口内收敛）
        viewer = start_viewer(name, 60, render_fps=60)
        wait_stats(viewer, lambda s: 20 <= s["source_fps"] <= 40, timeout=4)
        drop_event(offerer, "video_switched")
        offerer.send("set_framerate 10")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success", 10):
            fail("set_framerate 10 失败")
        st10 = wait_stats(viewer, lambda s: 5 <= s["source_fps"] <= 15,
                          timeout=4)
        drop_event(offerer, "video_switched")
        offerer.send("set_framerate 30")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success", 10):
            fail("set_framerate 30 失败")
        st30 = wait_stats(viewer, lambda s: 20 <= s["source_fps"] <= 40,
                          timeout=4)
        if st10["pending"] > 1 or st30["pending"] > 1:
            fail(f"T2 pending 超过 1: {st10} {st30}")
        stop_viewer(viewer)
        viewer = None
        print(f"T2 fps change OK 10fps→{st10['source_fps']:.1f} "
              f"30fps→{st30['source_fps']:.1f}")

        # T3 分辨率变化：640x480 → 1280x720 → 640x480
        viewer = start_viewer(name, 60, render_fps=60)
        wait_stats(viewer, lambda s: s["width"] == 640 and s["height"] == 480,
                   timeout=4)
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic_hd")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 10):
            fail("切 synthetic_hd 失败")
        st_hd = wait_stats(viewer,
                           lambda s: s["width"] == 1280 and s["height"] == 720,
                           timeout=5)
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 10):
            fail("切回 synthetic 失败")
        st_sd = wait_stats(viewer,
                           lambda s: s["width"] == 640 and s["height"] == 480,
                           timeout=5)
        stop_viewer(viewer)
        viewer = None
        print(f"T3 resolution OK {st_hd['width']}x{st_hd['height']} → "
              f"{st_sd['width']}x{st_sd['height']}")

        # T4 无信号：video_off → 1s 后 stale 且 fps 归零；video_on → 恢复
        viewer = start_viewer(name, 60, render_fps=60)
        st_ok = wait_stats(viewer,
                           lambda s: s["frames"] >= 5 and not s["stale"],
                           timeout=4)
        drop_event(offerer, "video_switched")
        offerer.send("video_off")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success"
                            and e.get("enabled") is False, 20):
            fail("video_off 失败")
        st_off = wait_stats(viewer, lambda s: s["stale"] is True, timeout=3)
        if st_off["source_fps"] > 0.01 or st_off["display_fps"] > 0.01:
            fail(f"T4 stale 时 fps 未归零: {st_off}")
        if st_off["pending"] > 1:
            fail(f"T4 pending 超过 1: {st_off}")
        frames_off = st_off["frames"]
        drop_event(offerer, "video_switched")
        offerer.send("video_on")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success"
                            and e.get("enabled") is True, 20):
            fail("video_on 失败")
        st_on = wait_stats(viewer,
                           lambda s: s["stale"] is False
                           and s["frames"] > frames_off
                           and s["source_fps"] >= 20, timeout=5)
        if st_on["pending"] > 1:
            fail(f"T4 pending 超过 1: {st_on}")
        check_alive(offerer, answerer)
        stop_viewer(viewer)
        viewer = None
        print(f"T4 stale/recover OK frames {st_ok['frames']}→{frames_off}→"
              f"{st_on['frames']} fps {st_off['source_fps']:.1f}→"
              f"{st_on['source_fps']:.1f}")

        print("shm viewer adapt test ok")
    finally:
        stop_viewer(viewer)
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
