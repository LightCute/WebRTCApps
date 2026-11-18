#!/usr/bin/env python3
"""SHM 本地视频渲染（local 通道）+ video_on/video_off 统一语义测试。

两个本地 daemon + 云端信令。验证：

  T1 空闲 video_on：开采集 + local 预览，video.state + video_render{local}
  T2 空闲 video_off：停采集/预览，video.state + video_render_stopped{local}，
     日志出现 Video source released（证明采集停止，不只是停 sink）
  T3 预览 + 通话：local 继续，remote 通道开始；两段同时 probe
  T4 通话中 video_off/on：local+remote 停/恢复，local 同名段复用
  T5 挂断：local 停止；空闲 video_on 复用同名段恢复
  T6 预览中切 synthetic_hd：local 帧头 1280x720
  T7 Qt viewer 读 local 段 smoke
"""

import glob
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
harness.LOG_DIR = "/tmp/wc_local_render_logs"
LOG_DIR = harness.LOG_DIR

PROBE = paths.SHM_PROBE
VIEWER = paths.VIEWER
SOCK_O = "/tmp/wc_local_render_o.sock"
SOCK_A = "/tmp/wc_local_render_a.sock"


def read_logs():
    text = ""
    for path in glob.glob(os.path.join(LOG_DIR, "webrtc_engine_*.log")):
        try:
            text += open(path, errors="ignore").read()
        except OSError:
            pass
    return text


def probe(name, frames=30, timeout=10):
    r = subprocess.run(
        [PROBE, "--shm-name", name, "--frames", str(frames),
         "--timeout", str(timeout)],
        capture_output=True, text=True)
    lines = [l for l in r.stdout.splitlines() if l.strip().startswith("{")]
    if not lines:
        fail(f"probe 无输出 rc={r.returncode}: {r.stderr[-300:]}")
    return json.loads(lines[-1]), r.returncode


def wait_video_state(d, enabled, timeout=10):
    ev = d.wait("video.state",
                lambda e: e.get("enabled") is enabled, timeout=timeout)
    if ev is None:
        fail(f"{d.role}: 未收到 video.state enabled={enabled}")
    return ev


def wait_render(d, channel, timeout=20, ready=True):
    ev = d.wait("video_render",
                lambda e: e.get("channel") == channel
                and e.get("ready") is ready, timeout=timeout)
    if ev is None:
        fail(f"{d.role}: 未收到 video_render channel={channel} ready={ready}")
    return ev


def wait_render_stopped(d, channel, timeout=15):
    ev = d.wait("video_render_stopped",
                lambda e: e.get("channel") == channel, timeout=timeout)
    if ev is None:
        fail(f"{d.role}: 未收到 video_render_stopped channel={channel}")
    return ev


def wait_video_switched(d, enabled, timeout=25):
    ev = d.wait("video_switched",
                lambda e: e.get("enabled") is enabled
                and e.get("result") == "success", timeout=timeout)
    if ev is None:
        fail(f"{d.role}: 未收到 video_switched enabled={enabled}")
    return ev


def start_call(offerer, answerer):
    aid = None
    for _ in range(10):
        drop_event(offerer, "signal_client.roster")
        offerer.send("get_roster")
        ev = offerer.wait("signal_client.roster", timeout=5)
        if ev:
            for p in ev.get("peers", []):
                if p["name"] == "shm_local_a":
                    aid = p["id"]
        if aid:
            break
        time.sleep(0.5)
    if not aid:
        fail("roster 中找不到 answerer")
    drop_event(offerer, "peer_connection.state")
    drop_event(answerer, "peer_connection.state")
    offerer.send(f"call {aid}")
    for d in (offerer, answerer):
        if not d.wait("peer_connection.state",
                      lambda e: e.get("state") == "connected", 20):
            fail(f"{d.role}: 未 connected")


def main():
    offerer = Daemon("shm_local_o", SOCK_O)
    answerer = Daemon("shm_local_a", SOCK_A)
    try:
        # 清掉上一次运行的日志，避免 T2 的 "Video source released" 命中旧日志。
        os.makedirs(LOG_DIR, exist_ok=True)
        for path in glob.glob(os.path.join(LOG_DIR, "webrtc_engine_*.log")):
            try:
                os.unlink(path)
            except OSError:
                pass
        for d in (offerer, answerer):
            d.start()
        for d in (offerer, answerer):
            d.connect()
        offerer.send(f"register shm_local_o {SERVER} {PORT}")
        answerer.send(f"register shm_local_a {SERVER} {PORT}")
        for d in (offerer, answerer):
            if not d.wait("signal_client.signed_in", timeout=10):
                fail(f"{d.role}: not signed in")
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 5):
            fail("set_video_device synthetic 失败")

        # T1 空闲 video_on：采集 + local 预览
        drop_event(offerer, "video.state")
        drop_event(offerer, "video_render")
        offerer.send("video_on")
        wait_video_state(offerer, True)
        ev = wait_render(offerer, "local")
        name = ev["name"]
        if not name.startswith("/wc_video_local_"):
            fail(f"local SHM 名异常: {name}")
        res, rc = probe(name)
        if rc != 0 or res["frames"] < 20:
            fail(f"T1 local 帧不足: {res} rc={rc}")
        if res["width"] != 640 or res["height"] != 480:
            fail(f"T1 local 尺寸异常: {res}")
        drop_event(offerer, "video_render")
        offerer.send("get_video_render local")
        ev = wait_render(offerer, "local", timeout=5)
        if ev["name"] != name:
            fail(f"T1 get_video_render local 名字不一致: {name} -> {ev['name']}")
        print(f"T1 idle video_on local={name} {res['width']}x{res['height']} OK")

        # T2 空闲 video_off：停采集/预览
        drop_event(offerer, "video.state")
        drop_event(offerer, "video_render_stopped")
        offerer.send("video_off")
        wait_video_state(offerer, False)
        wait_render_stopped(offerer, "local")
        res_off, rc_off = probe(name, frames=1, timeout=2)
        if rc_off == 0:
            fail(f"T2 video_off 后仍读到帧: {res_off}")
        time.sleep(0.3)
        if "Video source released" not in read_logs():
            fail("T2 日志中未看到 Video source released（采集未停止？）")
        print("T2 idle video_off stopped capture + local preview OK")

        # T3 预览 + 通话：local 继续、remote 开始
        drop_event(offerer, "video.state")
        drop_event(offerer, "video_render")
        offerer.send("video_on")
        wait_video_state(offerer, True)
        ev = wait_render(offerer, "local")
        if ev["name"] != name:
            fail(f"T3 重新 video_on 后 local 名变了: {name} -> {ev['name']}")
        drop_event(answerer, "video_render")
        start_call(offerer, answerer)
        remote = wait_render(answerer, "remote")
        rname = remote["name"]
        if not rname.startswith("/wc_video_remote_"):
            fail(f"remote SHM 名异常: {rname}")
        res_l, rcl = probe(name)
        res_r, rcr = probe(rname)
        if rcl != 0 or rcr != 0 or res_l["frames"] < 10 or res_r["frames"] < 10:
            fail(f"T3 双通道帧不足: local={res_l} rc={rcl} remote={res_r} rc={rcr}")
        print(f"T3 preview+call local={name} remote={rname} OK")

        # T4 通话中 video_off/on
        drop_event(offerer, "video_switched")
        drop_event(offerer, "video_render_stopped")
        drop_event(answerer, "video_render_stopped")
        offerer.send("video_off")
        wait_video_switched(offerer, False)
        wait_render_stopped(offerer, "local")
        wait_render_stopped(answerer, "remote")
        res_off, rc_off = probe(name, frames=1, timeout=2)
        if rc_off == 0:
            fail(f"T4 video_off 后 local 仍读到帧: {res_off}")
        drop_event(offerer, "video_switched")
        drop_event(offerer, "video_render")
        drop_event(answerer, "video_render")
        offerer.send("video_on")
        wait_video_switched(offerer, True)
        ev = wait_render(offerer, "local")
        if ev["name"] != name:
            fail(f"T4 video_on 后 local 名变了: {name} -> {ev['name']}")
        wait_render(answerer, "remote")
        res_l, rcl = probe(name, frames=15)
        res_r, rcr = probe(rname, frames=15)
        if rcl != 0 or rcr != 0 or res_l["frames"] < 8 or res_r["frames"] < 8:
            fail(f"T4 恢复后帧不足: local={res_l} remote={res_r}")
        print("T4 in-call video_off/on local+remote resume OK")

        # T5 挂断：local 停止；空闲 video_on 复用同名段
        drop_event(offerer, "video_render_stopped")
        drop_event(offerer, "signal_client.call_ended")
        drop_event(answerer, "signal_client.call_ended")
        offerer.send("leave")
        offerer.wait("signal_client.call_ended", timeout=10)
        answerer.wait("signal_client.call_ended", timeout=10)
        wait_render_stopped(offerer, "local")
        res_off, rc_off = probe(name, frames=1, timeout=2)
        if rc_off == 0:
            fail(f"T5 挂断后 local 仍读到帧: {res_off}")
        time.sleep(0.3)
        drop_event(offerer, "video.state")
        drop_event(offerer, "video_render")
        offerer.send("video_on")
        wait_video_state(offerer, True)
        ev = wait_render(offerer, "local")
        if ev["name"] != name:
            fail(f"T5 挂断后重新 video_on 名变了: {name} -> {ev['name']}")
        res_l, rcl = probe(name, frames=15)
        if rcl != 0 or res_l["frames"] < 8:
            fail(f"T5 挂断后 local 无帧: {res_l}")
        print("T5 hangup stops local; idle video_on resumes same segment OK")

        # T6 预览中切 720p
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic_hd")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 10):
            fail("T6 切 synthetic_hd 失败")
        res_hd, rc_hd = probe(name, frames=15)
        if rc_hd != 0 or res_hd["width"] != 1280 or res_hd["height"] != 720:
            fail(f"T6 720p 帧头异常: {res_hd}")
        drop_event(offerer, "video_device")
        offerer.send("set_video_device synthetic")
        if not offerer.wait("video_device",
                            lambda e: e.get("result") == "success", 10):
            fail("T6 切回 synthetic 失败")
        print("T6 local preview follows device switch 1280x720 OK")

        # T7 viewer 读 local 段
        ppm = "/tmp/wc_local_render.ppm"
        env = os.environ.copy()
        env["QT_QPA_PLATFORM"] = "offscreen"
        r = subprocess.run(
            [VIEWER, "--shm-name", name, "--frames", "30",
             "--timeout", "12", "--dump-ppm", ppm],
            capture_output=True, text=True, env=env, timeout=25)
        if r.returncode != 0:
            fail(f"T7 viewer 失败 rc={r.returncode}: {r.stderr[-400:]}")
        with open(ppm, "rb") as f:
            if f.readline().strip() != b"P6":
                fail("T7 PPM 头异常")
            dims = f.readline().strip().split()
            if dims != [b"640", b"480"]:
                fail(f"T7 PPM 尺寸异常: {dims}")
            maxv = f.readline().strip()
            pixels = f.read()
        if maxv != b"255" or len(pixels) != 640 * 480 * 3:
            fail(f"T7 PPM 数据异常: maxv={maxv} len={len(pixels)}")
        if not any(b > 16 for b in pixels[::97]):
            fail("T7 PPM 画面疑似全黑")
        print("T7 viewer local segment smoke OK")

        print("shm local render test ok")
    finally:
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
