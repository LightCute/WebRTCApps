#!/usr/bin/env python3
"""机器人控制：板卡(wc_app RobotAgent) ↔ 平板(controller)。

拓扑：
  平板 --云信令--> 板卡 webrtc 引擎 --RobotAgent--> /dev/ttyS9 (MCU 可关机)
  测试机：adb 控制平板；ssh elf@board 控制引擎 socket / 读板卡 UI 日志。

用例：
  T1 无通话时拒绝“允许机器人控制”
  T2 通话中允许，空闲 3s / 切页后仍保持
  T3 视频页摇杆移动：板卡日志收到 move、安卓收到 ack、松手停止且不自动禁用
  T4 运动中挂断：自动禁用并停止，板卡日志出现停流/停止

板卡默认用独立测试实例（/tmp/wc_robot_test.sock + 独立日志 + 测试注册名
elf_robot_test），不干扰板卡上可能存在的正式 UI；若已有 /tmp/wc_app.sock
则直接复用现有实例。
"""

import json
import math
import os
import re
import shlex
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device, PKG  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
BOARD_HOST = os.environ.get("BOARD_HOST", "192.168.1.203")
BOARD_USER = os.environ.get("BOARD_USER", "elf")
NAME = "android_robot"
ROBOT_TAB_INDEX = 4
# 1 = 复用板卡正式实例 /tmp/wc_app.sock（用于验证生产 UI + 视频下的 ack 延迟）
PRODUCTION = os.environ.get("ROBOT_TEST_USE_PRODUCTION") == "1"

results = []


def log(msg):
    print("[%s] %s" % (time.strftime("%H:%M:%S"), msg), flush=True)


def check(name, ok, detail=""):
    results.append((name, bool(ok)))
    print(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""),
          flush=True)


def finish():
    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    for name, ok in results:
        if not ok:
            print("FAILED:", name)
    sys.exit(0 if passed == len(results) else 1)


def ssh(cmd, timeout=25, input_text=None):
    return subprocess.run(
        ["ssh", "-o", "BatchMode=yes", "-o", "StrictHostKeyChecking=no",
         "-o", "ConnectTimeout=5", "%s@%s" % (BOARD_USER, BOARD_HOST), cmd],
        input=input_text, capture_output=True, text=True, timeout=timeout)


def jlines(text):
    out = []
    for line in (text or "").splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            out.append(json.loads(line))
        except json.JSONDecodeError:
            pass
    return out


class Board:
    def __init__(self):
        self.sock = "/tmp/wc_app.sock"
        self.ui_log = "/home/elf/wc_app/logs/ui.log"
        self.started = False
        self.test_instance = False
        self.helper_written = False

    def prepare(self):
        assert ssh("true").returncode == 0, "ssh 到板卡失败"
        if PRODUCTION:
            exists = ssh("test -S /tmp/wc_app.sock && echo yes || echo no").stdout
            if "yes" not in exists:
                log("生产实例 /tmp/wc_app.sock 不存在")
                return False
            self.sock = "/tmp/wc_app.sock"
            self.test_instance = False
            self.started = False
            self._write_ipc_helper()
            self.helper_written = True
            st = self.status()
            if not st.get("signed_in"):
                log("板卡生产实例未登录: " + str(st))
                return False
            log("复用板卡生产实例 /tmp/wc_app.sock")
            return True

        exists = ssh("test -S /tmp/wc_app.sock && echo yes || echo no").stdout
        if "yes" in exists:
            log("检测到板卡现有实例，仍启动隔离测试实例（避免干扰正式 UI/日志）")

        log("启动板卡独立测试实例（offscreen UI + RobotAgent）")
        self.test_instance = True
        ssh("rm -f /tmp/wc_robot_test.sock; mkdir -p /tmp/wc_robot_test_logs; "
            "pkill -f -- 'qt_console --socket /tmp/wc_robot_test[.]sock' || true; "
            "pkill -f -- '^/home/elf/wc_app/webrtc_engine_main .*wc_robot_test[.]sock' "
            "|| true")
        # setsid --fork 立即返回并把子进程完全 detach；不能用 `... &`，
        # 否则外层后台子 shell 会继承并一直持有 ssh 通道的 stdout/stderr。
        ssh("cd /home/elf/wc_app && "
            "WC_SOCK=/tmp/wc_robot_test.sock WC_LOG_DIR=/tmp/wc_robot_test_logs "
            "setsid --fork ./run_daemon.sh >/tmp/wc_robot_test_daemon.log 2>&1 "
            "< /dev/null; echo launched")
        deadline = time.time() + 25
        while time.time() < deadline:
            if "yes" in ssh("test -S /tmp/wc_robot_test.sock && echo yes || echo no").stdout:
                break
            time.sleep(0.5)
        else:
            return False

        self.sock = "/tmp/wc_robot_test.sock"
        self.ui_log = "/tmp/wc_robot_test_ui.log"
        self.started = True
        # UI 的 --auto-connect 只连 IPC，不注册信令；直接通过引擎 socket 注册。
        self._write_ipc_helper()
        signed = self.cmd("register elf_robot_test", 3.0)
        if "signal_client.signed_in" not in signed:
            log("板卡测试实例注册失败: " + signed[-300:])
            return False

        ssh("cd /home/elf/wc_app && WC_SOCK=/tmp/wc_robot_test.sock "
            "WEBRTC_UI_REMOTE_AGENT=1 WEBRTC_UI_REMOTE_PAGE=0 "
            "WEBRTC_UI_ROBOT_AGENT=1 QT_QPA_PLATFORM=offscreen "
            "setsid --fork ./run_ui.sh --auto-connect "
            "--command-log /tmp/wc_robot_test_cmd.jsonl "
            "--state-json /tmp/wc_robot_test_ui_state.json "
            ">/tmp/wc_robot_test_ui.log 2>&1 < /dev/null; echo launched")
        time.sleep(2.0)
        return True

    def _write_ipc_helper(self):
        script = (
            "import socket,sys,time\n"
            "cmd=sys.argv[1]; wait=float(sys.argv[2]); sock=sys.argv[3]\n"
            "s=socket.socket(socket.AF_UNIX); s.connect(sock); s.settimeout(0.3)\n"
            "s.sendall((cmd+'\\n').encode())\n"
            "end=time.time()+wait; buf=b''\n"
            "while time.time()<end:\n"
            "    try:\n"
            "        d=s.recv(1<<20)\n"
            "        if not d: break\n"
            "        buf+=d\n"
            "    except socket.timeout:\n"
            "        pass\n"
            "print(buf.decode('utf-8','replace'))\n")
        r = ssh("cat > /tmp/wc_ipc.py", input_text=script)
        if r.returncode != 0:
            log("写板卡 IPC helper 失败: " + r.stderr)

    def cmd(self, command, wait=1.5):
        if not self.helper_written:
            self._write_ipc_helper()
            self.helper_written = True
        line = "python3 /tmp/wc_ipc.py %s %s %s" % (
            shlex.quote(command), wait, shlex.quote(self.sock))
        return ssh(line).stdout

    def roster(self, wait=1.2):
        for ev in jlines(self.cmd("get_roster", wait)):
            if ev.get("event") == "signal_client.roster":
                return ev.get("peers", [])
        return []

    def status(self, wait=1.0):
        for ev in jlines(self.cmd("peer_connection_status", wait)):
            if ev.get("event") == "peer_connection_status":
                return ev
        return {}

    def call(self, peer):
        self.cmd("call %d" % peer, 1.0)

    def leave(self):
        self.cmd("leave", 0.8)

    def engine_log(self):
        if PRODUCTION:
            d = "/tmp/wc_app_logs"
            r = ssh("ls -t %s/webrtc_engine_*.log 2>/dev/null | head -1" % d)
            if r.stdout.strip():
                return r.stdout.strip()
            d = "/home/elf/wc_app/logs"
        else:
            d = "/tmp/wc_robot_test_logs"
        r = ssh("ls -t %s/webrtc_engine_*.log 2>/dev/null | head -1" % d)
        return r.stdout.strip()

    def log_tail(self, pattern="DataChannel onMessage|data_channel.state"):
        f = self.engine_log()
        if not f:
            return ""
        r = ssh("grep -a -E %s %s 2>/dev/null | tail -n 80" % (
            shlex.quote(pattern), shlex.quote(f)))
        return r.stdout

    def stop_count(self):
        f = self.engine_log()
        if not f:
            return 0
        r = ssh("grep -a -c '\"type\":\"stop\"' %s 2>/dev/null" %
                shlex.quote(f))
        try:
            return int((r.stdout or "0").strip() or 0)
        except ValueError:
            return 0

    def ui_state(self):
        r = ssh("cat /tmp/wc_robot_test_ui_state.json 2>/dev/null")
        try:
            return json.loads(r.stdout)
        except Exception:
            return {}

    def cmd_log_tail(self, n=10):
        return ssh("grep -a data_channel_msg /tmp/wc_robot_test_cmd.jsonl "
                   "2>/dev/null | tail -n %d" % n).stdout

    def cleanup(self):
        if not self.test_instance:
            return
        # socket 可能已不存在；quit 失败不影响后面的强制清理。
        try:
            self.cmd("quit", 0.3)
        except Exception:
            pass
        ssh("pkill -f -- 'qt_console --socket /tmp/wc_robot_test[.]sock' || true; "
            "pkill -f -- '^/home/elf/wc_app/webrtc_engine_main .*wc_robot_test[.]sock' "
            "|| true; rm -f /tmp/wc_robot_test.sock")


def state(d):
    return d.state() or {}


def robot(d):
    return state(d).get("robot", {})


def wait_robot(d, pred, timeout=8, label=""):
    return d.wait(lambda s: pred(s.get("robot", {})), timeout=timeout, label=label)


def open_robot_tab(d):
    d.cmd(cmd="screen", value="config")
    time.sleep(0.5)
    d.cmd(cmd="tab", index=ROBOT_TAB_INDEX)
    time.sleep(0.8)


def peer_id(peers, name):
    return next((p["id"] for p in peers if p.get("name") == name), -1)


def rect_of(st):
    try:
        return [int(v) for v in st["ui"]["videoStickRect"].split(",")]
    except Exception:
        return [0, 0, 0, 0]


def hold_joystick(d, rect, ms=2500, dx=0.44, dy=0.44):
    """后台按住摇杆向右上拖，主线程采样轴值和 seq。"""
    x0 = rect[0] + rect[2] // 2
    y0 = rect[1] + rect[3] // 2
    x1 = x0 + int(rect[2] * dx)
    y1 = y0 - int(rect[3] * dy)
    seq0 = robot(d).get("seq", 0)
    swipe = threading.Thread(
        target=lambda: d.shell("input", "swipe", str(x0), str(y0),
                               str(x1), str(y1), str(ms)))
    swipe.start()
    peak_x, low_z, seq_max = 0, 0, seq0
    deadline = time.time() + ms / 1000.0 + 1.5
    while time.time() < deadline:
        r = robot(d)
        peak_x = max(peak_x, r.get("x", 0))
        low_z = min(low_z, r.get("z", 0))
        seq_max = max(seq_max, r.get("seq", 0))
        time.sleep(0.2)
    swipe.join()
    return peak_x, low_z, seq0, seq_max


def sweep_360(d, board, rect, step=15, ms=700):
    """方门 360° 扫描：每个方向拖到方门边界，核对板卡收到的 x/z 符号与量级。"""
    cx = rect[0] + rect[2] // 2
    cy = rect[1] + rect[3] // 2
    r = 0.9 * min(rect[2], rect[3]) / 2.0
    if r <= 0:
        return False, "摇杆 rect 无效"
    pat = r'"type":"move","x":(-?\d+),"z":(-?\d+)'
    bad = []
    tested = 0
    for deg in range(0, 360, step):
        th = math.radians(deg)
        s = math.sin(th)
        c = math.cos(th)
        m = max(abs(s), abs(c))
        dx = r * s / m
        dy = -r * c / m
        tx = int(cx + dx)
        ty = int(cy + dy)
        swipe = threading.Thread(
            target=lambda: d.shell("input", "swipe", str(cx), str(cy),
                                   str(tx), str(ty), str(ms)))
        swipe.start()
        enabled_ok = True
        deadline = time.time() + ms / 1000.0 + 1.0
        while time.time() < deadline:
            if robot(d).get("enabled") is not True:
                enabled_ok = False
                break
            time.sleep(0.2)
        swipe.join()
        d.wait(lambda st: st.get("robot", {}).get("x") == 0
               and st.get("robot", {}).get("z") == 0,
               timeout=3, label="sweep release %d" % deg)
        # 取最后 5 条 move 里量级最大的一条：input swipe 的最后一条可能
        # 还没走到目标点，直接取最后一条会偏低（60° 曾 239/300）。
        after = board.log_tail()
        moves = re.findall(pat, after)[-5:]
        tested += 1
        if not enabled_ok:
            bad.append("%d° 控制被禁用" % deg)
            continue
        if not moves:
            bad.append("%d° 板卡无 move" % deg)
            continue
        best = max(moves, key=lambda m: abs(int(m[0])) + abs(int(m[1])))
        x = int(best[0])
        z = int(best[1])
        ex = int(round(300 * c / m))
        ez = int(round(-300 * s / m))
        if abs(x - ex) > max(40, abs(ex) // 5) or \
                abs(z - ez) > max(40, abs(ez) // 5):
            bad.append("%d° exp(%d,%d) got(%d,%d)" % (deg, ex, ez, x, z))
    return (len(bad) == 0, "%d 方向, 失败=%s" % (tested, bad[:8]))


def main():
    A = Device(TABLET, "tablet")
    board = Board()
    try:
        log("=== T0 环境自检 ===")
        check("板卡 ssh 可用", ssh("true").returncode == 0)
        check("板卡串口 /dev/ttyS9 存在",
              "yes" in ssh("test -e /dev/ttyS9 && echo yes").stdout)
        check("板卡测试实例启动", board.prepare())

        sa = A.connect(NAME)
        st = state(A)
        check("平板注册", bool(sa and st.get("signaling") == "signed_in"),
              str(st.get("signaling")))
        check("平板角色 controller", st.get("ui", {}).get("role") == "controller")

        pid = -1
        deadline = time.time() + 15
        while time.time() < deadline:
            pid = peer_id(board.roster(), NAME)
            if pid > 0:
                break
            time.sleep(0.8)
        check("板卡名单看到平板", pid > 0, "pid=%d" % pid)

        board_name = board.status().get("name", "elf_robot_test")
        board_pid = -1
        deadline = time.time() + 15
        while time.time() < deadline:
            board_pid = peer_id(state(A).get("roster", []), board_name)
            if board_pid > 0:
                break
            time.sleep(0.8)
        check("平板名单看到板卡", board_pid > 0,
              "%s=%d" % (board_name, board_pid))

        log("=== T1 无通话时拒绝允许控制 ===")
        open_robot_tab(A)
        err0 = state(A).get("logs", {}).get("error", 0)
        A.tap_text("允许机器人控制", contains=False)
        time.sleep(1.2)
        st = state(A)
        check("无通话 enabled=false",
              st.get("robot", {}).get("enabled") is False,
              str(st.get("robot", {}).get("enabled")))
        check("拒绝有错误日志",
              st.get("logs", {}).get("error", 0) > err0,
              "%s->%s" % (err0, st.get("logs", {}).get("error")))
        events = A.shell("run-as", PKG, "cat", "files/events.log").stdout
        check("事件日志含 DC 未打开提示", "DC 未打开" in events,
              events[-160:])

        log("=== T2 通话中允许 + 空闲/切页保持 ===")
        # 安卓主叫板卡（与 PC 控制方向一致）；板卡引擎 OnSignalCall 自动接听。
        A.cmd(cmd="call", peer=board_pid)
        A.wait(lambda s: s.get("call", {}).get("state") == "connected",
               timeout=15, label="connected")
        st = A.wait(lambda s: s.get("dc", {}).get("state") == "open",
                    timeout=15, label="dc open")
        check("通话建立且 DC open", bool(st and st.get("dc", {}).get("state") == "open"))
        check("板卡 DC open",
              bool(board.status().get("data_channel_open")), str(board.status()))

        open_robot_tab(A)
        A.tap_text("允许机器人控制", contains=False)
        st = wait_robot(A, lambda r: r.get("enabled") is True, timeout=6,
                        label="robot enabled")
        check("通话中允许控制",
              bool(st and st.get("robot", {}).get("enabled") is True),
              str((st or {}).get("robot")))
        time.sleep(3.0)
        check("空闲 3s 仍保持允许", robot(A).get("enabled") is True,
              str(robot(A).get("enabled")))
        A.cmd(cmd="screen", value="video")
        time.sleep(0.6)
        A.cmd(cmd="screen", value="config")
        time.sleep(0.4)
        A.cmd(cmd="tab", index=ROBOT_TAB_INDEX)
        time.sleep(1.0)
        check("切页后仍保持允许", robot(A).get("enabled") is True,
              str(robot(A).get("enabled")))

        log("=== T3 摇杆控制 / 板卡日志 / ack ===")
        A.cmd(cmd="video_stick", on=True)
        A.cmd(cmd="screen", value="video")
        st = A.wait(lambda s: s.get("ui", {}).get("videoStickVisible") is True
                    and rect_of(s)[2] > 0, timeout=6, label="stick visible")
        rect = rect_of(st or {})
        check("视频页摇杆可见", rect[2] > 0, "rect=%s" % rect)

        log_before = board.log_tail()
        peak_x, low_z, seq0, seq_max = hold_joystick(A, rect)
        check("推杆产生正向/右转轴值", peak_x > 0 and low_z < 0,
              "peak_x=%d low_z=%d" % (peak_x, low_z))
        check("seq 递增", seq_max > seq0, "%s->%s" % (seq0, seq_max))
        st = A.wait(lambda s: s.get("robot", {}).get("x") == 0
                    and s.get("robot", {}).get("z") == 0,
                    timeout=6, label="release zero")
        check("松手轴值归零",
              bool(st and st["robot"]["x"] == 0 and st["robot"]["z"] == 0),
              str((st or {}).get("robot")))
        time.sleep(2.0)
        check("松手 2s 后仍保持允许", robot(A).get("enabled") is True,
              str(robot(A).get("enabled")))

        log_after = board.log_tail()
        moves_before = re.findall(r'"type":"move","x":(-?\d+),"z":(-?\d+)',
                                  log_before)
        moves_after = re.findall(r'"type":"move","x":(-?\d+),"z":(-?\d+)',
                                 log_after)
        new_moves = (moves_after[len(moves_before):]
                     if len(moves_after) >= len(moves_before) else moves_after)
        check("板卡引擎日志收到 move", bool(new_moves), str(moves_after[-2:]))
        if new_moves:
            x = int(new_moves[-1][0])
            z = int(new_moves[-1][1])
            check("板卡收到的轴值在 30% 范围内",
                  abs(x) <= 300 and abs(z) <= 300 and (x != 0 or z != 0),
                  "x=%d z=%d" % (x, z))
            check("斜向满偏与 PC 对齐（≈300）",
                  abs(x) >= 250 and abs(z) >= 250, "x=%d z=%d" % (x, z))
        events = A.shell("run-as", PKG, "cat", "files/events.log").stdout
        check("安卓收到 robot ack", "robot ack" in events, events[-160:])
        check("机器人状态 ack 已更新", robot(A).get("ack", -1) >= 0,
              str(robot(A).get("ack")))
        if not PRODUCTION:
            ui_st = board.ui_state()
            ui_ack = ((ui_st.get("robot") or {}).get("ack", -1)
                      if isinstance(ui_st, dict) else -1)
            check("板卡 UI RobotAgent 已回执", ui_ack >= 0, "ui_ack=%s" % ui_ack)
            cmdlog = board.cmd_log_tail()
            check("板卡 UI 发出 ack 命令",
                  "ack" in cmdlog and "robot" in cmdlog, cmdlog[-240:])

        log("=== T5 360° 方向扫描 ===")
        if PRODUCTION:
            # 生产 UI 渲染视频，制造真实 ack 延迟（实测过 933ms）。
            A.cmd(cmd="video_on")
            time.sleep(2.0)
        sweep_ok, sweep_detail = sweep_360(A, board, rect)
        check("T5 360° 方向扫描", sweep_ok, sweep_detail)
        events = A.shell("run-as", PKG, "cat", "files/events.log").stdout
        check("T5 无 ack 超时", "ack 超时" not in events[-4000:], "")

        log("=== T4 运动中挂断 → 自动禁用 ===")
        stops_before = board.stop_count()
        swipe = threading.Thread(
            target=lambda: A.shell("input", "swipe",
                                   str(rect[0] + rect[2] // 2),
                                   str(rect[1] + rect[3] // 2),
                                   str(rect[0] + rect[2] // 2 + rect[2] // 3),
                                   str(rect[1] + rect[3] // 2 - rect[3] // 3),
                                   "3000"))
        swipe.start()
        time.sleep(0.8)
        A.cmd(cmd="hangup")
        swipe.join()
        A.wait(lambda s: s.get("call", {}).get("state") in ("ended", "idle"),
               timeout=8, label="hangup")
        st = A.wait(lambda s: s.get("robot", {}).get("x") == 0
                    and s.get("robot", {}).get("z") == 0,
                    timeout=3, label="hangup zero")
        st = st or state(A)
        check("挂断后 enabled=false",
              st.get("robot", {}).get("enabled") is False,
              str(st.get("robot", {}).get("enabled")))
        check("挂断后轴归零",
              st.get("robot", {}).get("x") == 0
              and st.get("robot", {}).get("z") == 0,
              str(st.get("robot")))
        time.sleep(1.0)
        stops_after = board.stop_count()
        check("板卡引擎日志出现 stop", stops_after > stops_before,
              "%s->%s" % (stops_before, stops_after))

        crash = A.shell("run-as", PKG, "cat", "files/crash.log").stdout
        check("无崩溃日志", not crash.strip(), crash[-160:])
    except Exception as e:
        check("测试异常", False, "%s: %s" % (type(e).__name__, e))
    finally:
        try:
            board.leave()
            A.cmd(cmd="logout")
        except Exception:
            pass
        try:
            board.cleanup()
        except Exception:
            pass
    finish()


if __name__ == "__main__":
    main()
