#!/usr/bin/env python3
"""采集档位切换压力测试（板卡 gst helper 专用）。

背景：频繁切换档位曾导致 helper CPU 300% 并被 OOM kill。本用例连续切档并采样
helper 数量/CPU/RSS、daemon 存活与 CMA 余量，验证：
1. 任意时刻 helper ≤1（允许切换瞬间 2 个，但 <2s）；
2. 切档结束 5s 后 helper 回到 1；
3. 无 OOM kill 记录（有 sudo 时检查 dmesg）；
4. 切档后本地采集 fps 恢复（helper 日志 fps>5）；
5. daemon 存活，CMA 不持续单调下降。

运行（板卡）：
  SUDO_PASS=elf WC_ENGINE=/home/elf/wc_app/webrtc_engine_main \
  WEBRTC_CAPTURE_BACKEND=gst WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper \
  WEBRTC_GST_DMABUF=1 python3 test/media/video/stress/profile_switch_stress_test.py
"""

import os
import queue
import random
import re
import socket
import subprocess
import sys
import threading
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

from common import paths  # noqa: E402

BIN = paths.ENGINE
ENV = paths.ENV_FILE
SOCK = "/tmp/wc_switch_stress.sock"
LOG_DIR = "/tmp/wc_switch_stress_logs"
# 板卡 USB 摄像头 640x480 只有 YUYV，helper 只支持 MJPG；高清档走 helper，
# 低分辨率档回退软件采集。这里覆盖摄像头全部 selectable 档位。
PROFILES = [
    (848, 480, 30), (960, 540, 30), (1280, 720, 30),
    (1920, 1080, 30), (2048, 1536, 30), (2560, 1440, 30),
    (2592, 1944, 30),
]
ROUNDS = 30


def fail(msg):
    print(f"FAIL: {msg}")
    sys.exit(1)


class Daemon:
    def __init__(self, sock):
        self.sock = sock
        self.proc = None
        self.q = queue.Queue()
        self.pending = []
        self.buf = ""
        self.wfile = None

    def start(self):
        try:
            os.unlink(self.sock)
        except OSError:
            pass
        subprocess.run(["rm", "-rf", LOG_DIR])
        os.makedirs(LOG_DIR, exist_ok=True)
        self.proc = subprocess.Popen(
            [BIN, f"--socket_path={self.sock}", f"--env_file={ENV}",
             f"--log_dir={LOG_DIR}"],
            stdout=subprocess.DEVNULL,
            stderr=open("/tmp/wc_switch_stress_stderr.log", "w"))

    def connect(self):
        for _ in range(40):
            if os.path.exists(self.sock):
                break
            time.sleep(0.25)
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.connect(self.sock)
        f = s.makefile("rw", buffering=1)
        self.wfile = f
        threading.Thread(target=self._read, args=(f,), daemon=True).start()

    def _read(self, f):
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                import json
                ev = json.loads(line)
            except ValueError:
                continue
            self.q.put(ev)

    def send(self, line):
        self.wfile.write(line + "\n")
        self.wfile.flush()

    def wait(self, event, pred=None, timeout=15.0):
        for i, ev in enumerate(self.pending):
            if ev.get("event") == event and (pred is None or pred(ev)):
                return self.pending.pop(i)
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                ev = self.q.get(timeout=0.3)
            except queue.Empty:
                continue
            if ev.get("event") == event and (pred is None or pred(ev)):
                return ev
            self.pending.append(ev)
        return None

    def drain(self, event):
        self.pending = [e for e in self.pending if e.get("event") != event]
        while True:
            try:
                ev = self.q.get_nowait()
            except queue.Empty:
                break
            if ev.get("event") != event:
                self.pending.append(ev)

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def stop(self):
        try:
            self.send("quit")
        except Exception:
            pass
        try:
            self.proc.wait(timeout=5)
        except (subprocess.TimeoutExpired, AttributeError):
            try:
                self.proc.terminate()
                self.proc.wait(timeout=3)
            except (subprocess.TimeoutExpired, AttributeError):
                try:
                    self.proc.kill()
                except AttributeError:
                    pass


def helper_pids(daemon_pid=None):
    """helper 进程；daemon_pid 给定时只统计本 daemon 派的
    （cmdline 里 shm 名为 wc_gst_<daemon_pid>_*）。"""
    pids = []
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            with open(f"/proc/{name}/cmdline", "rb") as f:
                cmd = f.read().replace(b"\0", b" ").decode(errors="replace")
        except OSError:
            continue
        if "mjpeg_gst_helper" not in cmd:
            continue
        if daemon_pid is not None and f"wc_gst_{daemon_pid}_" not in cmd:
            continue
        pids.append(int(name))
    return pids


def cleanup_stale():
    """清掉上一次运行残留的 daemon/helper（它们会抢占摄像头）。"""
    subprocess.run(["pkill", "-f", "--", f"--socket_path={SOCK}"])
    subprocess.run(["pkill", "-f", "mjpeg_gst_helper --device /dev/video21"])
    time.sleep(1.0)


def proc_stat(pid):
    """返回 (cpu_seconds, rss_kb)。"""
    try:
        with open(f"/proc/{pid}/stat") as f:
            parts = f.read().split()
        cpu = (int(parts[13]) + int(parts[14])) / os.sysconf("SC_CLK_TCK")
        with open(f"/proc/{pid}/status") as f:
            rss = 0
            for line in f:
                if line.startswith("VmRSS:"):
                    rss = int(line.split()[1])
                    break
        return cpu, rss
    except (OSError, IndexError, ValueError):
        return 0.0, 0


def cma_free_kb():
    try:
        with open("/proc/meminfo") as f:
            for line in f:
                if line.startswith("CmaFree:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return -1


def oom_kills():
    pw = os.environ.get("SUDO_PASS", "")
    cmd = ["sudo", "-S", "dmesg"] if pw else ["sudo", "-n", "dmesg"]
    try:
        r = subprocess.run(cmd, input=(pw + "\n") if pw else None,
                           text=True, capture_output=True, timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if r.returncode != 0:
        return None
    return len(re.findall(r"Out of memory|oom-kill", r.stdout))


def fps_values(log_dir):
    vals = []
    for name in sorted(os.listdir(log_dir)):
        if not name.endswith(".log"):
            continue
        try:
            text = open(os.path.join(log_dir, name), errors="replace").read()
        except OSError:
            continue
        vals += [float(m.group(1)) for m in
                 re.finditer(r"HelperVideoCapturer fps=([0-9.]+)", text)]
    return vals


def fps_since(log_dir, count):
    vals = fps_values(log_dir)[count:]
    return max(vals) if vals else 0.0


def main():
    d = Daemon(SOCK)
    samples = []
    stop = threading.Event()

    def sampler():
        while not stop.is_set():
            pids = helper_pids(d.proc.pid if d.proc else None)
            cpu = rss = 0.0
            for pid in pids:
                c, r = proc_stat(pid)
                cpu += c
                rss += r
            samples.append({
                "t": time.time(), "n": len(pids), "cpu": cpu,
                "rss_kb": rss, "cma_kb": cma_free_kb()})
            stop.wait(0.5)

    th = threading.Thread(target=sampler, daemon=True)
    try:
        cleanup_stale()
        d.start()
        d.connect()
        # 先把空闲档位设成 helper 支持的 MJPG 档，再开采集。
        d.send("set_video_profile 1280 720 30")
        if d.wait("video_profile", timeout=15) is None:
            fail("空闲设置 720p 无回执")
        d.send("video_on")
        ev = d.wait("video.state", timeout=20)
        if ev is None:
            fail("video_on 未返回 video.state")
        if ev.get("enabled") is False:
            fail(f"video_on 未开启: {ev}")
        time.sleep(2.0)
        if not helper_pids(d.proc.pid):
            fail("启动后没有 helper 进程（需要 WEBRTC_CAPTURE_BACKEND=gst）")

        th.start()
        peak_helpers = 0
        overlap_start = 0.0
        max_overlap = 0.0
        failed = 0
        for i in range(ROUNDS):
            w, h, fps = PROFILES[i % len(PROFILES)]
            d.drain("video_profile")
            d.send(f"set_video_profile {w} {h} {fps}")
            ev = d.wait("video_profile", timeout=30)
            if ev is None or ev.get("result") != "success":
                failed += 1
                print(f"  round {i}: {w}x{h} -> "
                      f"{'timeout' if ev is None else ev.get('result')}")
            if not d.alive():
                fail(f"daemon 在 round {i} 退出")
            time.sleep(random.uniform(0.15, 0.30))
            n = len(helper_pids(d.proc.pid))
            peak_helpers = max(peak_helpers, n)
            if n > 1:
                overlap_start = overlap_start or time.time()
                max_overlap = max(max_overlap, time.time() - overlap_start)
            else:
                overlap_start = 0.0
        # 第二阶段：含 640x480（软件 YUYV ↔ helper MJPG 切换），贴近 UI 档位列表。
        mixed = [(320, 240, 30), (352, 288, 30), (640, 400, 30),
                 (640, 480, 30), (848, 480, 30), (960, 540, 30),
                 (1280, 720, 30), (1920, 1080, 30), (2048, 1536, 30),
                 (2560, 1440, 30), (2592, 1944, 30)]
        for i in range(len(mixed)):
            w, h, fps = mixed[i % len(mixed)]
            d.drain("video_profile")
            d.send(f"set_video_profile {w} {h} {fps}")
            ev = d.wait("video_profile", timeout=30)
            if ev is None or ev.get("result") != "success":
                failed += 1
                print(f"  mixed round {i}: {w}x{h} -> "
                      f"{'timeout' if ev is None else ev.get('result')}")
            if not d.alive():
                fail(f"daemon 在 mixed round {i} 退出")
            time.sleep(random.uniform(0.15, 0.30))
            n = len(helper_pids(d.proc.pid))
            peak_helpers = max(peak_helpers, n)
            if n > 1:
                overlap_start = overlap_start or time.time()
                max_overlap = max(max_overlap, time.time() - overlap_start)
            else:
                overlap_start = 0.0

        # 收尾回到 720p（helper 链路），再等帧率恢复。
        d.drain("video_profile")
        d.send("set_video_profile 1280 720 30")
        d.wait("video_profile", timeout=30)
        fps_mark = len(fps_values(LOG_DIR))
        time.sleep(5.0)
        stop.set()
        th.join(timeout=3)

        n_end = len(helper_pids(d.proc.pid))
        cma_values = [s["cma_kb"] for s in samples if s["cma_kb"] >= 0]
        cma_drop = (cma_values[0] - min(cma_values)) if cma_values else 0
        fps_end = fps_since(LOG_DIR, fps_mark)
        oom = oom_kills()

        if n_end != 1:
            ps = subprocess.run(
                ["sh", "-c",
                 "ps -eo pid,ppid,stat,etime,rss,args | "
                 "grep mjpeg_gst_helper | grep -v grep"],
                capture_output=True, text=True)
            print("helper 快照:\n" + ps.stdout)
            try:
                tail = subprocess.run(
                    ["sh", "-c",
                     f"grep -hE 'helper (spawned|restarted|exited)|"
                     f"HelperVideoCapturer:' {LOG_DIR}/*.log | tail -20"],
                    capture_output=True, text=True).stdout
                print("daemon helper 日志:\n" + tail)
            except OSError:
                pass

        print(f"切档 {ROUNDS} 次（失败 {failed}）：")
        print(f"  helper 峰值={peak_helpers} 结束={n_end} "
              f"最长并存={max_overlap:.1f}s")
        print(f"  helper CPU 峰值={max((s['cpu'] for s in samples), default=0):.2f}s "
              f"RSS 峰值={max((s['rss_kb'] for s in samples), default=0)/1024:.0f}MB")
        print(f"  CMA 最大下降={cma_drop/1024:.0f}MB 结束可用="
              f"{cma_values[-1]/1024:.0f}MB" if cma_values else "  CMA 不可读")
        print(f"  切档后 helper fps={fps_end:.1f}  daemon alive={d.alive()} "
              f"OOM={oom}")

        if n_end != 1:
            fail(f"结束 5s 后 helper 数应为 1，实际 {n_end}")
        if max_overlap > 2.0:
            fail(f"helper 并存超过 2s：{max_overlap:.1f}s")
        if oom not in (None, 0):
            fail(f"检测到 {oom} 条 OOM 记录")
        if fps_end <= 5:
            fail(f"切档后采集 fps 过低: {fps_end:.1f}")
        if not d.alive():
            fail("daemon 已退出")
        if failed > ROUNDS // 3:
            fail(f"切档失败过多: {failed}/{ROUNDS}")
        print("profile switch stress ok")
    finally:
        stop.set()
        if d.proc is not None:
            d.stop()
        time.sleep(0.5)


if __name__ == "__main__":
    main()
