#!/usr/bin/env python3
"""SHM 多读者广播环（ABI v2）测试。

两个本地 daemon + 云端信令：offerer 用合成源发视频，answerer 写 POSIX SHM。
本套件只依赖 shm_probe（不依赖 Qt），覆盖：

  T1 单读者：ABI v2、640x480、frame_len、skipped==0
  T2 多读者并发（默认 4，SHM_TEST_READERS 可调）：各自都能收帧
  T3 慢读者 skipped / T4 卡住读者隔离 / T5 SIGKILL 恢复
  T6 中途 attach / T7 无读者写端推进
  T8 4/8 读者 ×3 轮压力
"""

import ctypes
import json
import mmap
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
from common.harness import Daemon, SERVER, PORT, fail  # noqa: E402

if os.environ.get("WC_TEST_ENV"):
    harness.ENV = os.environ["WC_TEST_ENV"]
harness.LOG_DIR = "/tmp/wc_shm_multi_logs"

PROBE = paths.SHM_PROBE
SOCK_O = "/tmp/wc_shm_multi_o.sock"
SOCK_A = "/tmp/wc_shm_multi_a.sock"
# 测试规模参数（不是协议限制：v2 广播环对读者数量无上限、无注册）。
READERS = max(1, int(os.environ.get("SHM_TEST_READERS", "4")))


class ShmCtl(ctypes.Structure):
    _fields_ = [
        ("magic", ctypes.c_uint32), ("version", ctypes.c_uint32),
        ("control_size", ctypes.c_uint32), ("slot_data_bytes", ctypes.c_uint32),
        ("slot_count", ctypes.c_uint32), ("slot_header_size", ctypes.c_uint32),
        ("reserved0", ctypes.c_uint32), ("reserved1", ctypes.c_uint32),
        ("latest_seq", ctypes.c_uint64), ("latest_slot", ctypes.c_uint32),
        ("reserved2", ctypes.c_uint32), ("write_frames", ctypes.c_uint64),
        ("dropped_frames", ctypes.c_uint64),
    ]


def read_ctl(name):
    path = "/dev/shm" + name
    fd = os.open(path, os.O_RDONLY)
    try:
        size = os.fstat(fd).st_size
        mm = mmap.mmap(fd, size, prot=mmap.PROT_READ)
        try:
            return ShmCtl.from_buffer_copy(mm[:ctypes.sizeof(ShmCtl)])
        finally:
            mm.close()
    finally:
        os.close(fd)


def check_abi_v2(name):
    ctl = read_ctl(name)
    if ctl.magic != 0x57455631 or ctl.version != 4:
        fail(f"ABI magic/version 错误: {ctl.magic:#x}/{ctl.version}")
    if ctl.slot_count != 4 or ctl.slot_data_bytes != 8 * 1024 * 1024:
        fail(f"槽参数错误: {ctl.slot_count} x {ctl.slot_data_bytes}")
    if ctl.slot_header_size != 32:
        fail(f"slot_header_size 错误: {ctl.slot_header_size}")
    if ctl.control_size < ctypes.sizeof(ShmCtl):
        fail(f"control_size 异常: {ctl.control_size}")
    if ctl.latest_seq == 0 or ctl.latest_slot >= ctl.slot_count:
        fail(f"latest 状态异常: seq={ctl.latest_seq} slot={ctl.latest_slot}")
    return ctl


def probe_cmd(name, frames, timeout, slow_ms=0, hold_ms=0, kill_hold_ms=0):
    cmd = [PROBE, "--shm-name", name, "--frames", str(frames),
           "--timeout", str(timeout)]
    if slow_ms:
        cmd += ["--slow-ms", str(slow_ms)]
    if hold_ms:
        cmd += ["--hold-ms", str(hold_ms)]
    if kill_hold_ms:
        cmd += ["--kill-hold-ms", str(kill_hold_ms)]
    return cmd


def parse_probe_json(stdout):
    lines = [l for l in stdout.splitlines() if l.strip().startswith("{")]
    if not lines:
        fail(f"shm_probe 无 JSON 输出: {stdout[-300:]}")
    return json.loads(lines[-1])


def run_probe(name, frames=30, timeout=10, slow_ms=0, hold_ms=0,
              kill_hold_ms=0):
    r = subprocess.run(
        probe_cmd(name, frames, timeout, slow_ms, hold_ms, kill_hold_ms),
        capture_output=True, text=True)
    return parse_probe_json(r.stdout), r.returncode


def start_probe(name, frames=30, timeout=10, slow_ms=0, hold_ms=0,
                kill_hold_ms=0):
    return subprocess.Popen(
        probe_cmd(name, frames, timeout, slow_ms, hold_ms, kill_hold_ms),
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def check_alive(*ds):
    for d in ds:
        rc = d.proc.poll()
        if rc is not None:
            fail(f"{d.role}: daemon 已退出 rc={rc}")


def wait_probe(p):
    try:
        out, err = p.communicate(timeout=25)
    except subprocess.TimeoutExpired:
        p.kill()
        out, err = p.communicate()
        fail(f"probe 超时: stderr={err[-300:]}")
    if not out.strip():
        fail(f"probe 无输出 rc={p.returncode}: stderr={err[-300:]}")
    return parse_probe_json(out), p.returncode


def setup_call(offerer, answerer):
    for d in (offerer, answerer):
        d.start()
    for d in (offerer, answerer):
        d.connect()
    offerer.send(f"register shm_multi_o {SERVER} {PORT}")
    answerer.send(f"register shm_multi_a {SERVER} {PORT}")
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
                if p["name"] == "shm_multi_a":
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
    offerer = Daemon("shm_multi_o", SOCK_O)
    answerer = Daemon("shm_multi_a", SOCK_A)
    try:
        name = setup_call(offerer, answerer)

        # T1 单读者：ABI v2 + 帧内容
        check_abi_v2(name)
        res, rc = run_probe(name, frames=30, timeout=10)
        if rc != 0 or res["frames"] < 20:
            fail(f"probe 帧数不足: {res} rc={rc}")
        if res["width"] != 640 or res["height"] != 480:
            fail(f"probe 尺寸异常: {res}")
        if res["skipped"] != 0:
            fail(f"首读者 skipped 应为 0: {res}")
        expect_len = 640 * 480 * 3 // 2
        if res["format"] not in (0, 2) or res["frame_len"] != expect_len:
            fail(f"帧格式/长度异常: {res}")
        print(f"T1 single reader ABI v2 OK frames={res['frames']} "
              f"frame_len={res['frame_len']}")

        # T2 多读者并发（默认 4）：同一段、各自独立收帧
        procs = [start_probe(name, frames=30, timeout=15)
                 for _ in range(READERS)]
        results = [wait_probe(p) for p in procs]
        bad = [(i, rc, r) for i, (r, rc) in enumerate(results)
               if rc != 0 or r["frames"] < 20]
        if bad:
            fail(f"T2 {READERS} 读者收帧不足: {bad}")
        print(f"T2 {READERS} readers OK "
              f"min_frames={min(r['frames'] for r, _ in results)}")

        # T3 慢读者 + 快读者：慢读者只丢自己的帧
        slow = start_probe(name, frames=15, timeout=10, slow_ms=80)
        fast = start_probe(name, frames=30, timeout=10)
        r_slow, rc_slow = wait_probe(slow)
        r_fast, rc_fast = wait_probe(fast)
        if rc_fast != 0 or r_fast["frames"] < 20:
            fail(f"T3 快读者收帧不足: {r_fast} rc={rc_fast}")
        if rc_slow != 0 or r_slow["skipped"] <= 0:
            fail(f"T3 慢读者未产生跳过: {r_slow} rc={rc_slow}")
        check_alive(offerer, answerer)
        print(f"T3 slow reader skipped={r_slow['skipped']} "
              f"fast frames={r_fast['frames']}")

        # T4 卡住读者（持槽锁 300ms）不影响写端和其他读者
        ctl_before = read_ctl(name)
        stuck = start_probe(name, frames=1000, timeout=60, hold_ms=300)
        fast, rc_fast = wait_probe(start_probe(name, frames=60, timeout=10))
        ctl_after = read_ctl(name)
        if rc_fast != 0 or fast["frames"] < 20:
            fail(f"T4 卡住读者拖累快读者: {fast} rc={rc_fast}")
        if ctl_after.write_frames <= ctl_before.write_frames:
            fail(f"T4 写端未继续: {ctl_before.write_frames}->"
                 f"{ctl_after.write_frames}")
        # 可证伪的非阻塞断言：若写端阻塞在卡住读者的槽锁上，快读者会
        # 出现约 hold_ms(300ms) 的交付间隔；正常应接近 33ms。
        max_gap = fast.get("max_gap_ms", 1e9)
        if max_gap >= 150:
            fail(f"T4 快读者出现 {max_gap:.1f}ms 间隔（写端疑似阻塞）: "
                 f"{fast}")
        check_alive(offerer, answerer)
        stuck.terminate()
        try:
            stuck.wait(timeout=5)
        except subprocess.TimeoutExpired:
            stuck.kill()
            stuck.wait(timeout=5)
        print(f"T4 stuck reader isolated: write_frames "
              f"{ctl_before.write_frames}->{ctl_after.write_frames}, "
              f"fast={fast['frames']} max_gap={max_gap:.1f}ms")

        # T5 读者持锁时被 SIGKILL，写端/其他读者通过 robust mutex 恢复
        for i in range(3):
            p = start_probe(name, frames=100, timeout=15, kill_hold_ms=300)
            out, err = p.communicate(timeout=20)
            if p.returncode != -9:
                fail(f"T5 第 {i+1} 轮未被 SIGKILL: rc={p.returncode} "
                     f"out={out[-200:]} err={err[-200:]}")
            if '"holding":true' not in out:
                fail(f"T5 第 {i+1} 轮未见 holding: {out[-200:]}")
            r, rc = run_probe(name, frames=10, timeout=10)
            if rc != 0 or r["frames"] < 10:
                fail(f"T5 第 {i+1} 轮恢复后无帧: {r} rc={rc}")
            check_alive(offerer, answerer)
        print("T5 crash reader recovery OK x3")

        # T6 中途 attach：首帧交付，skipped 从 0 开始
        time.sleep(2)
        r, rc = run_probe(name, frames=20, timeout=10)
        if rc != 0 or r["frames"] <= 0 or r["skipped"] != 0:
            fail(f"T6 中途 attach 异常: {r} rc={rc}")
        print(f"T6 late attach OK frames={r['frames']} "
              f"skipped={r['skipped']}")

        # T7 无读者时写端持续推进
        before = read_ctl(name)
        time.sleep(2)
        after = read_ctl(name)
        if after.write_frames <= before.write_frames or after.latest_seq == 0:
            fail(f"T7 无读者时写端未前进: {before.write_frames}->"
                 f"{after.write_frames} seq={after.latest_seq}")
        if after.dropped_frames != before.dropped_frames:
            fail(f"T7 无读者时出现丢帧: {before.dropped_frames}->"
                 f"{after.dropped_frames}")
        r, rc = run_probe(name, frames=10, timeout=10)
        if rc != 0 or r["frames"] <= 0:
            fail(f"T7 无读者后 attach 失败: {r} rc={rc}")
        print(f"T7 no-reader writer progress OK write_frames "
              f"{before.write_frames}->{after.write_frames}")

        # T8 4/8 读者压测：每档 3 轮，所有读者都能独立收帧
        for nreaders in (4, 8):
            for rnd in range(3):
                procs = [start_probe(name, frames=20, timeout=15)
                         for _ in range(nreaders)]
                res = [wait_probe(p) for p in procs]
                bad = [(i, rc, r) for i, (r, rc) in enumerate(res)
                       if rc != 0 or r["frames"] < 10]
                if bad:
                    fail(f"T8 {nreaders} 读者第 {rnd+1} 轮失败: {bad}")
                check_alive(offerer, answerer)
            print(f"T8 {nreaders} readers x3 OK")

        print("shm multi reader test ok")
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
