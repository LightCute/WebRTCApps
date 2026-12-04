#!/usr/bin/env python3
"""SHM 视频渲染协议测试（remote 通道）。

两个本地 daemon + 云端信令：offerer 用合成源发视频，answerer 收到后创建
POSIX SHM；测试用 shm_probe（C++，pthread 锁）读帧，并直接 mmap 校验 ABI。

覆盖：video_render 事件、ABI/帧头、FPS、慢读者丢帧、video_off→on 同段恢复、
switch_ice 同段继续、leave/重呼同段恢复。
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

# 可选：WC_TEST_ENV 指定另一份 .env（例如本地 coturn），便于云端 coturn
# 残留 allocation 导致 relay 437 时做隔离验证。
if os.environ.get("WC_TEST_ENV"):
    harness.ENV = os.environ["WC_TEST_ENV"]

PROBE = paths.SHM_PROBE
VIEWER = paths.VIEWER


class ShmCtl(ctypes.Structure):
    _fields_ = [
        ("magic", ctypes.c_uint32),
        ("version", ctypes.c_uint32),
        ("control_size", ctypes.c_uint32),
        ("slot_data_bytes", ctypes.c_uint32),
        ("slot_count", ctypes.c_uint32),
        ("slot_header_size", ctypes.c_uint32),
        ("reserved0", ctypes.c_uint32),
        ("reserved1", ctypes.c_uint32),
        ("latest_seq", ctypes.c_uint64),
        ("latest_slot", ctypes.c_uint32),
        ("reserved2", ctypes.c_uint32),
        ("write_frames", ctypes.c_uint64),
        ("dropped_frames", ctypes.c_uint64),
    ]


class ShmFrameHeader(ctypes.Structure):
    _fields_ = [
        ("ntp_time_ms", ctypes.c_uint64),
        ("frame_len", ctypes.c_uint32),
        ("width", ctypes.c_uint16),
        ("height", ctypes.c_uint16),
        ("format", ctypes.c_uint8),
        ("rotation", ctypes.c_uint8),
        ("flags", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8),
        ("write_time_ms", ctypes.c_uint64),
        ("frame_id", ctypes.c_uint64),
        ("decode_done_ms", ctypes.c_uint64),
        ("recv_first_ms", ctypes.c_uint64),
        ("recv_last_ms", ctypes.c_uint64),
        ("decode_start_ms", ctypes.c_uint64),
        ("decode_finish_ms", ctypes.c_uint64),
    ]


class ShmSlotHeader(ctypes.Structure):
    _fields_ = [
        ("head", ShmFrameHeader),
        ("seq", ctypes.c_uint64),
    ]


def parse_probe(stdout):
    lines = [l for l in stdout.splitlines() if l.strip().startswith("{")]
    if not lines:
        fail(f"shm_probe 无输出: {stdout[-300:]}")
    return json.loads(lines[-1])


def run_probe(name, frames=30, timeout=10, slow_ms=0):
    cmd = [PROBE, "--shm-name", name, "--frames", str(frames),
           "--timeout", str(timeout)]
    if slow_ms:
        cmd += ["--slow-ms", str(slow_ms)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    return parse_probe(r.stdout), r.returncode


def check_abi(name):
    path = "/dev/shm" + name
    fd = os.open(path, os.O_RDONLY)
    try:
        size = os.fstat(fd).st_size
        mm = mmap.mmap(fd, size, prot=mmap.PROT_READ)
        try:
            ctl = ShmCtl.from_buffer_copy(mm[:ctypes.sizeof(ShmCtl)])
            if ctl.magic != 0x57455631 or ctl.version != 7:
                fail(f"ABI magic/version 错误: {ctl.magic}/{ctl.version}")
            if ctl.slot_data_bytes != 8 * 1024 * 1024:
                fail(f"slot_data_bytes 错误: {ctl.slot_data_bytes}")
            if ctl.slot_count != 4:
                fail(f"slot_count 错误: {ctl.slot_count}")
            if ctl.slot_header_size != ctypes.sizeof(ShmSlotHeader):
                fail(f"slot_header_size 错误: {ctl.slot_header_size}")
            if ctl.control_size < ctypes.sizeof(ShmCtl):
                fail(f"control_size 异常: {ctl.control_size}")
            if ctl.latest_seq == 0 or ctl.latest_slot >= ctl.slot_count:
                fail(f"latest 状态异常: seq={ctl.latest_seq} "
                     f"slot={ctl.latest_slot}")
            return ctl
        finally:
            mm.close()
    finally:
        os.close(fd)


def check_alive(*ds):
    for d in ds:
        rc = d.proc.poll()
        if rc is not None:
            fail(f"{d.role}: daemon 已退出 rc={rc}")


def wait_video_render(d, timeout=20):
    ev = d.wait("video_render",
                lambda e: e.get("channel") == "remote"
                and e.get("ready") is True, timeout=timeout)
    if ev is None:
        fail(f"{d.role}: 未收到 video_render(ready)")
    return ev


def main():
    offerer = Daemon("shm_o", "/tmp/wc_shm_o.sock")
    answerer = Daemon("shm_a", "/tmp/wc_shm_a.sock")
    try:
        offerer.start()
        answerer.start()
        offerer.connect()
        answerer.connect()
        offerer.send(f"register shm_o {SERVER} {PORT}")
        answerer.send(f"register shm_a {SERVER} {PORT}")
        if not offerer.wait("signal_client.signed_in", timeout=10):
            fail("offerer not signed in")
        if not answerer.wait("signal_client.signed_in", timeout=10):
            fail("answerer not signed in")

        # offerer 用合成源发视频；answerer 只接收。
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
                    if p["name"] == "shm_a":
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

        # 1) 首帧 -> video_render + ABI v2 + 帧头（probe 加锁读取）
        ev = wait_video_render(answerer, 20)
        name = ev["name"]
        if not name.startswith("/wc_video_remote_"):
            fail(f"SHM 名异常: {name}")
        if ev.get("format") not in ("I420", "NV12") or ev.get("slot_size") != 8 * 1024 * 1024:
            fail(f"video_render 字段异常: {ev}")
        time.sleep(0.5)
        check_abi(name)
        res_hdr, rc_hdr = run_probe(name, frames=5, timeout=10)
        if rc_hdr != 0 or res_hdr["frames"] < 1:
            fail(f"probe 首帧读取失败: {res_hdr} rc={rc_hdr}")
        expect_len = res_hdr["width"] * res_hdr["height"] * 3 // 2
        if (res_hdr["width"] != 640 or res_hdr["height"] != 480 or
                res_hdr["format"] not in (0, 2) or res_hdr["frame_len"] != expect_len):
            fail(f"帧头异常: {res_hdr}")
        print(f"T1 video_render {name} {res_hdr['width']}x{res_hdr['height']} "
              f"frame_len={res_hdr['frame_len']}")

        # 2) probe 消费：FPS/内容
        res, rc = run_probe(name, frames=30, timeout=10)
        if rc != 0 or res["frames"] < 20:
            fail(f"probe 帧数不足: {res} rc={rc}")
        if res["width"] != 640 or res["height"] != 480:
            fail(f"probe 尺寸异常: {res}")
        if res["checksum"] <= 0:
            fail(f"画面疑似全黑: {res}")
        print(f"T2 probe frames={res['frames']} fps={res['fps']:.1f} "
              f"checksum={res['checksum']}")

        # 3) 慢读者 -> 丢帧；后端不崩
        res_slow, _ = run_probe(name, frames=15, timeout=10, slow_ms=80)
        if res_slow["skipped"] <= 0:
            fail(f"慢读者未产生跳过: {res_slow}")
        print(f"T3 慢读者 skipped={res_slow['skipped']}")

        # 4) video_off -> 停止；video_on -> 同一段恢复
        offerer.send("video_off")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success"
                            and e.get("enabled") is False, 20):
            fail("video_off 失败")
        check_alive(offerer, answerer)
        if not answerer.wait("video_render_stopped",
                             lambda e: e.get("channel") == "remote",
                             timeout=15):
            fail("未收到 remote video_render_stopped")
        # v2 在 video_off 时把 latest_seq 清零，新读者直接读不到帧。
        res_off, rc_off = run_probe(name, frames=1, timeout=2)
        if rc_off == 0:
            fail(f"video_off 后仍读到帧: {res_off}")
        offerer.send("video_on")
        if not offerer.wait("video_switched",
                            lambda e: e.get("result") == "success"
                            and e.get("enabled") is True, 20):
            fail("video_on 恢复失败")
        ev2 = wait_video_render(answerer, 20)
        if ev2["name"] != name:
            fail(f"video_on 后 SHM 名变了: {name} -> {ev2['name']}")
        res_on, rc_on = run_probe(name, frames=20, timeout=10)
        if rc_on != 0 or res_on["frames"] < 10:
            fail(f"video_on 后 probe 无帧: {res_on}")
        print("T4 video_off/on 同段恢复 OK")

        # 5) switch_ice -> 同一段继续
        offerer.send("switch_ice relay")
        if not offerer.wait("ice_switched",
                            lambda e: e.get("result") == "success", 45):
            fail("switch_ice 未完成")
        time.sleep(1)
        res_ice, rc_ice = run_probe(name, frames=20, timeout=10)
        if rc_ice != 0 or res_ice["frames"] < 10:
            fail(f"switch_ice 后 probe 无帧: {res_ice}")
        print("T5 switch_ice 后同段继续 OK")

        # 6) leave -> 重呼 -> 同一段恢复
        offerer.send("leave")
        offerer.wait("signal_client.call_ended", timeout=10)
        answerer.wait("signal_client.call_ended", timeout=10)
        if not answerer.wait("video_render_stopped",
                             lambda e: e.get("channel") == "remote",
                             timeout=10):
            fail("leave 后未收到 remote video_render_stopped")
        time.sleep(1)
        # 丢弃上一轮遗留的 peer_connection.state / video_render，否则重呼的
        # wait 会命中陈旧事件，在新 PC 连通前就去跑 probe。
        for d in (offerer, answerer):
            d.drain()
        offerer.send(f"call {aid}")
        for d in (offerer, answerer):
            if not d.wait("peer_connection.state",
                          lambda e: e.get("state") == "connected", 20):
                fail(f"{d.role}: 重呼未 connected")
        ev3 = wait_video_render(answerer, 20)
        if ev3["name"] != name:
            fail(f"重呼后 SHM 名变了: {name} -> {ev3['name']}")
        res_re, rc_re = run_probe(name, frames=20, timeout=10)
        if rc_re != 0 or res_re["frames"] < 10:
            fail(f"重呼后 probe 无帧: {res_re}")
        print("T6 leave/重呼同段恢复 OK")

        # 7) get_video_render 查询
        answerer.send("get_video_render")
        ev4 = answerer.wait("video_render",
                            lambda e: e.get("channel") == "remote", timeout=5)
        if ev4 is None or ev4.get("name") != name:
            fail(f"get_video_render 回显错误: {ev4}")
        print("T7 get_video_render 回显 OK")

        # 8) 最小 Qt viewer 无头 smoke：读 30 帧、退出 0、PPM 非全黑
        viewer = VIEWER
        ppm = "/tmp/shm_viewer_test.ppm"
        env = os.environ.copy()
        env["QT_QPA_PLATFORM"] = "offscreen"
        r = subprocess.run(
            [viewer, "--shm-name", name, "--frames", "30",
             "--timeout", "12", "--dump-ppm", ppm],
            capture_output=True, text=True, env=env, timeout=25)
        if r.returncode != 0:
            fail(f"Qt viewer 失败 rc={r.returncode}: {r.stderr[-400:]}")
        with open(ppm, "rb") as f:
            head = f.readline().strip()
            dims = f.readline().strip().split()
            maxv = f.readline().strip()
            pixels = f.read()
        if head != b"P6" or dims != [b"640", b"480"] or maxv != b"255":
            fail(f"PPM 头异常: {head} {dims} {maxv}")
        if len(pixels) != 640 * 480 * 3:
            fail(f"PPM 数据长度异常: {len(pixels)}")
        if not any(b > 16 for b in pixels[::97]):
            fail("Qt viewer 画面疑似全黑")
        print("T8 Qt viewer 无头渲染 30 帧 OK")

        # 9) 版本/魔数不匹配 -> probe 拒绝
        bad_name = "/wc_video_remote_badtest"
        bad_path = "/dev/shm" + bad_name
        try:
            fd = os.open(bad_path, os.O_CREAT | os.O_RDWR, 0o600)
            os.ftruncate(fd, 4096)
            mm = mmap.mmap(fd, 4096)
            mm[0:4] = b"\x00\x00\x00\x00"
            mm.close()
            os.close(fd)
            r = subprocess.run(
                [PROBE, "--shm-name", bad_name, "--frames", "1",
                 "--timeout", "1"], capture_output=True, text=True)
            if r.returncode != 4:
                fail(f"坏版本段未被拒绝: rc={r.returncode}")
        finally:
            try:
                os.unlink(bad_path)
            except OSError:
                pass
        print("T9 版本/魔数不匹配被拒绝 OK")

        # 10) 通话中切 720p 设备 -> 帧头与 get_video_render 尺寸更新
        offerer.send("set_video_device synthetic_hd")
        ev = offerer.wait("video_device",
                          lambda e: e.get("result") == "success", 10)
        if ev is None:
            fail("切 synthetic_hd 失败")
        # QualityScaler 可能先降分辨率再回升（与 video_profile_test 一致），
        # 轮询等待实际帧头到 1280x720，最长 40s。
        deadline = time.time() + 40.0
        res_hd = None
        rc_hd = 1
        while time.time() < deadline:
            res_hd, rc_hd = run_probe(name, frames=10, timeout=5)
            if (rc_hd == 0 and res_hd.get("width") == 1280 and
                    res_hd.get("height") == 720):
                break
            time.sleep(0.5)
        if (rc_hd != 0 or res_hd.get("width") != 1280 or
                res_hd.get("height") != 720):
            fail(f"720p 帧头异常: {res_hd}")
        # 丢弃之前的 video_render 回显，避免读到旧尺寸。
        while answerer.wait("video_render", timeout=0.05) is not None:
            pass
        answerer.send("get_video_render")
        ev = answerer.wait("video_render",
                           lambda e: e.get("channel") == "remote", timeout=5)
        if ev is None or ev.get("width") != 1280 or ev.get("height") != 720:
            fail(f"get_video_render 尺寸未更新: {ev}")
        offerer.send("set_video_device synthetic")
        offerer.wait("video_device",
                     lambda e: e.get("result") == "success", 10)
        print("T10 通话中切 720p：帧头/get_video_render 更新 OK")

        # 11) 反复 video_off/on（慢读者活跃）：回归 sink 生命周期（曾 UAF 崩溃）。
        slow = subprocess.Popen(
            [PROBE, "--shm-name", name, "--frames", "1000",
             "--timeout", "60", "--slow-ms", "40"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            for i in range(8):
                offerer.send("video_off")
                if not offerer.wait("video_switched",
                                    lambda e: e.get("result") == "success"
                                    and e.get("enabled") is False, 20):
                    fail(f"T11 第 {i+1} 轮 video_off 失败")
                if not answerer.wait("video_render_stopped",
                                     lambda e: e.get("channel") == "remote",
                                     timeout=15):
                    fail(f"T11 第 {i+1} 轮未收到 remote video_render_stopped")
                offerer.send("video_on")
                if not offerer.wait("video_switched",
                                    lambda e: e.get("result") == "success"
                                    and e.get("enabled") is True, 20):
                    fail(f"T11 第 {i+1} 轮 video_on 失败")
                if not answerer.wait("video_render",
                                     lambda e: e.get("channel") == "remote"
                                     and e.get("ready") is True, 20):
                    fail(f"T11 第 {i+1} 轮未收到 remote video_render")
                check_alive(offerer, answerer)
        finally:
            try:
                slow.kill()
            except Exception:
                pass
            slow.wait(timeout=5)
        res_loop, rc_loop = run_probe(name, frames=20, timeout=10)
        if rc_loop != 0 or res_loop["frames"] < 10:
            fail(f"T11 抖动后 probe 无帧: {res_loop}")
        print("T11 video_off/on×8（慢读者活跃）稳定 OK")

        # 12) Qt viewer 与 probe 同时读同一段（双读者）
        env = os.environ.copy()
        env["QT_QPA_PLATFORM"] = "offscreen"
        v = subprocess.Popen(
            [VIEWER, "--shm-name", name, "--frames", "30",
             "--timeout", "12"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        p = subprocess.Popen(
            [PROBE, "--shm-name", name, "--frames", "20", "--timeout", "10"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            vrc = v.wait(timeout=20)
            pout, perr = p.communicate(timeout=20)
        finally:
            for proc in (v, p):
                if proc.poll() is None:
                    proc.kill()
        if vrc != 0:
            fail(f"T12 Qt viewer 失败 rc={vrc}")
        if p.returncode != 0:
            fail(f"T12 probe 失败 rc={p.returncode}: {perr[-300:]}")
        res_t12 = parse_probe(pout)
        if res_t12["frames"] < 10:
            fail(f"T12 probe 帧数不足: {res_t12}")
        print(f"T12 Qt viewer + probe 同时读 OK "
              f"probe={res_t12['frames']}")

        print("shm render test ok")
    finally:
        for d in (offerer, answerer):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        for d in (offerer, answerer):
            try:
                d.proc.terminate()
            except Exception:
                pass


if __name__ == "__main__":
    main()
