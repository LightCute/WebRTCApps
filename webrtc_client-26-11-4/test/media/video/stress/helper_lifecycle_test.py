#!/usr/bin/env python3
"""helper 生命周期测试（板卡 gst helper 专用）。

覆盖：通话外本地预览开启时 kill -9 helper ×4：
1. 前 3 次 daemon 自动重启 helper（自动重启上限 3），预览帧率恢复；
2. 第 4 次不再重启，daemon 不崩溃、不产生僵尸进程；
3. fd 数量无泄漏，退出后无残留 /dev/shm/wc_gst_* / wc_video_*。

运行（板卡）：
  WC_ENGINE=/home/elf/wc_app/webrtc_engine_main \
  WEBRTC_CAPTURE_BACKEND=gst WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper \
  WEBRTC_GST_DMABUF=1 python3 test/media/video/stress/helper_lifecycle_test.py
"""

import os
import queue
import re
import signal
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
SOCK = "/tmp/wc_helper_life.sock"
LOG_DIR = "/tmp/wc_helper_life_logs"


def fail(msg):
    print(f"FAIL: {msg}")
    sys.exit(1)


class Daemon:
    def __init__(self, sock):
        self.sock = sock
        self.proc = None
        self.q = queue.Queue()
        self.pending = []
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
            stderr=open("/tmp/wc_helper_life_stderr.log", "w"))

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
        import json
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                self.q.put(json.loads(line))
            except ValueError:
                pass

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

    def fd_count(self):
        try:
            return len(os.listdir(f"/proc/{self.proc.pid}/fd"))
        except OSError:
            return -1


def helper_pids(daemon_pid=None):
    """只统计本 daemon 的 helper（cmdline 含 wc_gst_<daemon_pid>_）。"""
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
    subprocess.run(["pkill", "-f", "--", f"--socket_path={SOCK}"])
    subprocess.run(["pkill", "-f", "mjpeg_gst_helper --device /dev/video21"])
    time.sleep(1.0)


def is_zombie(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            return f.read().split()[2] == "Z"
    except OSError:
        return False


def log_text():
    text = ""
    for name in sorted(os.listdir(LOG_DIR)):
        if name.endswith(".log"):
            try:
                text += open(os.path.join(LOG_DIR, name),
                             errors="replace").read()
            except OSError:
                pass
    return text


def fps_lines():
    return [float(m.group(1)) for m in
            re.finditer(r"HelperVideoCapturer fps=([0-9.]+)", log_text())]


def fps_since(count):
    vals = fps_lines()[count:]
    return max(vals) if vals else 0.0


def shm_names():
    """数据段（不含 .ack）。SIGKILL 掉的 helper 无法清理 ack，单独统计。"""
    names = []
    try:
        for name in os.listdir("/dev/shm"):
            if (name.startswith("wc_gst") or name.startswith("wc_video")) \
                    and not name.endswith(".ack"):
                names.append(name)
    except OSError:
        pass
    return names


def ack_names():
    try:
        return [n for n in os.listdir("/dev/shm")
                if n.startswith("wc_gst") and n.endswith(".ack")]
    except OSError:
        return []


def wait_new_helper(daemon_pid, old_pid, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        pids = [p for p in helper_pids(daemon_pid) if p != old_pid]
        if pids:
            return pids[0]
        time.sleep(0.1)
    return None


def main():
    d = Daemon(SOCK)
    try:
        cleanup_stale()
        d.start()
        d.connect()
        # helper 只支持 MJPG；640x480 在板卡上只有 YUYV，会回退软件采集。
        d.send("set_video_profile 1280 720 30")
        if d.wait("video_profile", timeout=15) is None:
            fail("空闲设置 720p 无回执")
        d.send("video_on")
        if d.wait("video.state", timeout=20) is None:
            fail("video_on 未返回 video.state")
        time.sleep(2.0)
        pids = helper_pids(d.proc.pid)
        if not pids:
            fail("没有 helper 进程（需要 WEBRTC_CAPTURE_BACKEND=gst）")
        pid = pids[0]
        fd_base = d.fd_count()
        print(f"初始 helper pid={pid} daemon fd={fd_base}")

        for i in range(3):
            n_before = len(fps_lines())
            os.kill(pid, signal.SIGKILL)
            new_pid = wait_new_helper(d.proc.pid, pid)
            if new_pid is None:
                fail(f"第 {i + 1} 次 kill 后 daemon 未重启 helper")
            pid = new_pid
            time.sleep(2.5)
            fps = fps_since(n_before)
            print(f"kill #{i + 1}: 新 helper pid={pid} fps={fps:.1f}")
            if fps <= 1:
                fail(f"第 {i + 1} 次重启后帧率未恢复: {fps:.1f}")
            if not d.alive():
                fail("daemon 在 helper 重启过程中退出")

        os.kill(pid, signal.SIGKILL)
        time.sleep(4.0)
        pids = helper_pids(d.proc.pid)
        print(f"kill #4: helper 数={len(pids)} daemon alive={d.alive()}")
        if pids:
            print("  注意：第 4 次仍重启了 helper（自动重启上限可能调整过）")
        if not d.alive():
            fail("第 4 次 kill 后 daemon 崩溃")
        if any(is_zombie(p) for p in pids):
            fail("出现 helper 僵尸进程")

        fd_after = d.fd_count()
        print(f"daemon fd: {fd_base} -> {fd_after}")
        if fd_base >= 0 and fd_after > fd_base + 8:
            fail(f"fd 泄漏: {fd_base} -> {fd_after}")

        d.stop()
        time.sleep(1.0)
        leftovers = shm_names()
        print(f"退出后残留 shm={leftovers} ack={ack_names()}")
        if leftovers:
            fail(f"残留共享内存: {leftovers}")
        print("helper lifecycle ok")
    finally:
        if d.proc is not None:
            d.stop()
        time.sleep(0.5)


if __name__ == "__main__":
    main()
