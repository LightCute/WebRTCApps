#!/usr/bin/env python3
"""安卓控制台最小版 E2E：用 adb 广播驱动 App，读 state.json 断言。

模式：
  smoke    App 已安装启动，dump 出合法 state.json（version=1）
  connect  连接云信令并注册，名单里出现对端
  local    App 呼叫本机 PC daemon（synthetic 摄像头），断言收到 H265 并出帧
  board    App 呼叫板卡，经 rc 开启板卡视频，断言出帧

前置：设备已连接（adb devices）、APK 已安装（scripts/install_debug.sh）。
"""

import argparse
import json
import os
import subprocess
import sys
import time

PKG = "com.webrtc.console"
SERVER = "120.79.210.6:8888"
SERIAL = os.environ.get("ADB_SERIAL", "")
EXPECT_CODEC = "h265"
APP_NAME = "android_min"

CLIENT_TEST = os.path.join(
    os.path.dirname(os.path.abspath(__file__)),
    "..", "..", "..", "webrtc_client-26-11-4", "test")
CLIENT_TEST = os.path.abspath(CLIENT_TEST)


def adb(*args, timeout=40):
    prefix = ["-s", SERIAL] if SERIAL else []
    return subprocess.run(["adb", *prefix, *args], capture_output=True,
                          text=True, timeout=timeout)


def send_command(**kw):
    """HarmonyOS 拦截自定义广播，改走 singleTop Activity intent。"""
    cmd = ["shell", "am", "start", "-W", "-n", PKG + "/.MainActivity"]
    for k, v in kw.items():
        if isinstance(v, bool):
            cmd += ["--ez", k, "true" if v else "false"]
        elif isinstance(v, int):
            cmd += ["--ei", k, str(v)]
        else:
            cmd += ["--es", k, str(v)]
    r = adb(*cmd)
    if r.returncode != 0:
        print("broadcast failed:", r.stdout, r.stderr)
    return r.returncode == 0


def dump_state():
    r = adb("shell", "run-as", PKG, "cat", "files/state.json")
    if r.returncode != 0:
        return None
    try:
        return json.loads(r.stdout.strip())
    except json.JSONDecodeError:
        return None


def wait_state(pred, timeout=20.0, interval=0.5, label=""):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        st = dump_state()
        if st is not None:
            last = st
            if pred(st):
                return st
        time.sleep(interval)
    print("TIMEOUT %s, last=%s" % (label, json.dumps(last, ensure_ascii=False)))
    return last


def screen_luma(path="/tmp/android_screen.png"):
    """截屏并算左半区亮度（YAVG），用于发现“有解码帧但画面全黑”。"""
    prefix = ["-s", SERIAL] if SERIAL else []
    with open(path, "wb") as f:
        r = subprocess.run(["adb", *prefix, "exec-out", "screencap", "-p"],
                           stdout=f, timeout=40)
    if r.returncode != 0:
        return None
    try:
        out = subprocess.run(
            ["ffmpeg", "-hide_banner", "-loglevel", "info", "-i", path,
             "-vf", "crop=iw/2:ih:0:0,signalstats,metadata=print:file=-",
             "-frames:v", "1", "-f", "null", "-"],
            capture_output=True, text=True, timeout=30).stdout
    except Exception:
        return None
    for line in out.splitlines():
        if "YAVG=" in line:
            try:
                return float(line.split("YAVG=")[1].split()[0])
            except ValueError:
                return None
    return None


def require_device():
    r = adb("devices")
    lines = [l for l in r.stdout.splitlines()[1:] if "\tdevice" in l]
    if not lines:
        print("FAIL: no adb device")
        sys.exit(1)
    print("device:", SERIAL or lines[0].split("\t")[0], flush=True)


def reset_app():
    """每个用例前强制重启 App，清掉上一轮的相机/会话/挂起状态。"""
    adb("shell", "am", "force-stop", PKG)
    time.sleep(1)
    adb("shell", "am", "start", "-W", "-n", PKG + "/.MainActivity")
    time.sleep(1.5)


def connect_app(name, attempts=2):
    """连接并注册；用 myId 变化判定新会话，避免读到上一轮的 state.json。"""
    reset_app()
    st = None
    for i in range(attempts):
        base = dump_state() or {}
        base_id = base.get("myId", -1)
        send_command(cmd="connect", server=SERVER, name=name)
        st = wait_state(
            lambda s: s.get("signaling") == "signed_in"
            and s.get("myId", -1) != base_id,
            timeout=15, label="connect")
        if st and st.get("signaling") == "signed_in":
            break
        time.sleep(2)
    if st:
        send_command(cmd="hangup")
        time.sleep(1)
    return st


def mode_smoke():
    send_command(cmd="dump")
    st = wait_state(lambda s: s.get("version") == 1, timeout=10,
                    label="smoke dump")
    if not st:
        print("FAIL: 没有 state.json（App 未启动或 DebugReceiver 未生效）")
        sys.exit(1)
    print("PASS smoke state:", json.dumps(st, ensure_ascii=False))


def mode_connect(name):
    st = connect_app(name)
    if not st or st.get("signaling") != "signed_in":
        print("FAIL: 未注册成功")
        sys.exit(1)
    print("PASS connect id=%s roster=%s" %
          (st.get("myId"), [p.get("name") for p in st.get("roster", [])]))


def mode_local():
    """本机 PC daemon（云信令 + relay）作为对端，App 收 H265。"""
    sys.path.insert(0, CLIENT_TEST)
    from common import harness, paths  # noqa: E402
    from ui.common.cross_fixture import env_text  # noqa: E402

    env = "/tmp/wc_android_local.env"
    with open(env, "w") as f:
        f.write(env_text("relay"))
    harness.BIN = paths.ENGINE
    harness.ENV = env
    harness.LOG_DIR = "/tmp/wc_android_local_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)
    sock = "/tmp/wc_android_local.sock"
    d = harness.Daemon("a", sock)
    d.start()
    try:
        d.connect()
        d.send("register android_peer 120.79.210.6 8888")
        ev = d.wait("signal_client.signed_in", timeout=15)
        if ev is None:
            print("FAIL: 对端 daemon 注册失败")
            sys.exit(1)
        d.send("set_video_device synthetic_hd")
        d.wait("video_device", timeout=10)
        d.send("set_video_profile 1280 720 15")
        d.wait("video_profile", timeout=10)
        d.send("video_on")
        if d.wait("video.state", lambda e: e.get("enabled") is True,
                 timeout=15) is None:
            print("FAIL: 对端 video_on 超时")
            sys.exit(1)
        print("peer ready id=%s" % ev.get("id"), flush=True)

        st = connect_app(APP_NAME)
        if not st:
            print("FAIL: 未注册")
            sys.exit(1)
        peer = next((p["id"] for p in st.get("roster", [])
                     if p["name"] == "android_peer"), -1)
        if peer < 0:
            print("FAIL: 名单里没有 android_peer: %s" % st.get("roster"))
            sys.exit(1)
        send_command(cmd="call", peer=peer)
        st = wait_state(
            lambda s: (s.get("inbound", {}).get("framesDecoded") or 0) > 0,
            timeout=30, label="first frame")
        inbound = (st or {}).get("inbound", {})
        if (inbound.get("framesDecoded") or 0) <= 0:
            print("FAIL: 没有收到可解码帧: %s" % json.dumps(st))
            sys.exit(1)
        if inbound.get("width") != 1280 or inbound.get("height") != 720:
            print("FAIL: 分辨率不符: %s" % inbound)
            sys.exit(1)
        if EXPECT_CODEC == "h265" and "H265" not in (
                inbound.get("codec") or ""):
            print("FAIL: codec=%s（期望 H265）" % inbound.get("codec"))
            sys.exit(1)
        luma = screen_luma()
        print("PASS local inbound=%s luma=%s" % (
            json.dumps(inbound), luma))
        if luma is not None and luma < 16:
            print("FAIL: 有解码帧但画面全黑（YAVG=%s）" % luma)
            sys.exit(1)
    finally:
        run = d.proc
        try:
            d.send("quit")
        except Exception:
            pass
        if run is not None and run.poll() is None:
            run.terminate()
        try:
            os.unlink(sock)
        except OSError:
            pass


def mode_board(peer_name):
    """App 呼叫板卡（默认已运行的 s4_board），rc 关→开视频，断言出帧。"""
    st = connect_app(APP_NAME)
    if not st:
        print("FAIL: 未注册")
        sys.exit(1)
    peer = next((p["id"] for p in st.get("roster", [])
                 if p["name"] == peer_name), -1)
    if peer < 0:
        print("FAIL: 名单里没有 %s: %s" % (peer_name, st.get("roster")))
        sys.exit(1)
    send_command(cmd="call", peer=peer)
    st = wait_state(lambda s: s.get("dc", {}).get("state") == "open",
                    timeout=25, label="dc open")
    if not st or st.get("dc", {}).get("state") != "open":
        print("FAIL: DataChannel 未打开: %s" % json.dumps(st))
        sys.exit(1)

    def rc(op, timeout=12):
        send_command(cmd="rc", op=op)
        return wait_state(
            lambda s: s.get("rc", {}).get("lastOp") == op
            and s.get("rc", {}).get("done") is True,
            timeout=timeout, label="rc " + op)

    # 先关，确保从“关→开”的 reoffer 路径被测到。
    rc("video.off")
    st = rc("video.on")
    if not st or not st.get("rc", {}).get("ok"):
        print("FAIL: rc video.on 失败: %s" % json.dumps(st))
        sys.exit(1)
    st = wait_state(
        lambda s: (s.get("inbound", {}).get("framesDecoded") or 0) > 0,
        timeout=30, label="board first frame")
    inbound = (st or {}).get("inbound", {})
    if (inbound.get("framesDecoded") or 0) <= 0:
        print("FAIL: 板卡视频开启后没有解码帧: %s" % json.dumps(st))
        sys.exit(1)
    luma = screen_luma()
    print("PASS board inbound=%s luma=%s" % (json.dumps(inbound), luma))
    if luma is not None and luma < 16:
        print("FAIL: 有解码帧但画面全黑（YAVG=%s）" % luma)
        sys.exit(1)
    rc("video.off")


def start_pc_peer(video=True, width=1280, height=720, fps=15):
    """起一个云信令 PC daemon（relay），可选先开 synthetic 视频。"""
    sys.path.insert(0, CLIENT_TEST)
    from common import harness, paths  # noqa: E402
    from ui.common.cross_fixture import env_text  # noqa: E402

    env = "/tmp/wc_android_local.env"
    with open(env, "w") as f:
        f.write(env_text("relay"))
    harness.BIN = paths.ENGINE
    harness.ENV = env
    harness.LOG_DIR = "/tmp/wc_android_local_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)
    sock = "/tmp/wc_android_local.sock"
    d = harness.Daemon("a", sock)
    d.start()
    d.connect()
    d.send("register android_peer 120.79.210.6 8888")
    ev = d.wait("signal_client.signed_in", timeout=15)
    if ev is None:
        print("FAIL: 对端 daemon 注册失败")
        sys.exit(1)
    if video:
        d.send("set_video_device synthetic_hd")
        d.wait("video_device", timeout=10)
        d.send("set_video_profile %d %d %d" % (width, height, fps))
        d.wait("video_profile", timeout=10)
        d.send("video_on")
        if d.wait("video.state", lambda e: e.get("enabled") is True,
                 timeout=15) is None:
            print("FAIL: 对端 video_on 超时")
            sys.exit(1)
    return d


def stop_pc_peer(d):
    try:
        d.send("quit")
    except Exception:
        pass
    if d.proc is not None and d.proc.poll() is None:
        d.proc.terminate()
    try:
        os.unlink(d.sock)
    except OSError:
        pass


def pc_stats(d):
    d.drain()
    d.send("get_stats")
    return d.wait("stats", timeout=10) or {}


def get_peer_id(state, name="android_peer"):
    return next((p["id"] for p in state.get("roster", []) if p["name"] == name), -1)


def mode_uplink():
    """App 摄像头/麦克风 → PC daemon（双向 H265 + Opus）。"""
    d = start_pc_peer(video=False)
    try:
        st = connect_app("android_up")
        peer = get_peer_id(st)
        if peer < 0:
            print("FAIL: 名单里没有 android_peer")
            sys.exit(1)
        send_command(cmd="call", peer=peer)
        wait_state(lambda s: s.get("dc", {}).get("state") == "open",
                   timeout=25, label="dc")
        send_command(cmd="video_profile", width=1280, height=720, fps=30)
        send_command(cmd="video_on")
        send_command(cmd="audio_on")
        st = wait_state(
            lambda s: (s.get("outbound", {}).get("framesEncoded") or 0) > 5,
            timeout=30, label="outbound")
        if (st or {}).get("outbound", {}).get("framesEncoded", 0) <= 0:
            print("FAIL: 本端没有编码帧: %s" % json.dumps(st))
            sys.exit(1)
        time.sleep(4)
        stats = pc_stats(d)
        ins = [x for x in stats.get("inbound_rtp", []) if x.get("kind") == "video"]
        ains = [x for x in stats.get("inbound_rtp", []) if x.get("kind") == "audio"]
        decoded = sum(x.get("frames_decoded") or 0 for x in ins)
        audio_packets = sum(x.get("packets_received") or 0 for x in ains)
        if decoded <= 0:
            print("FAIL: PC 未解到 App 视频: %s" % ins)
            sys.exit(1)
        if not any(x.get("frame_width") == 1280 for x in ins):
            print("FAIL: PC 入分辨率不是 1280: %s" % ins)
            sys.exit(1)
        if audio_packets <= 0:
            print("FAIL: PC 未收到 App 音频: %s" % ains)
            sys.exit(1)
        print("PASS uplink decoded=%d audio_packets=%d outbound=%s" %
              (decoded, audio_packets, st.get("outbound")))
    finally:
        stop_pc_peer(d)


def mode_incoming():
    """PC daemon 呼叫 App，App 接听并出画面。"""
    d = start_pc_peer(video=True)
    try:
        st = connect_app("android_in")
        d.drain()
        d.send("get_roster")
        roster = d.wait("signal_client.roster", timeout=10) or {}
        app = next((p for p in roster.get("peers", [])
                    if p["name"] == "android_in"), None)
        if app is None:
            print("FAIL: 对端名单里没有 App: %s" % roster)
            sys.exit(1)
        d.send("call %d" % app["id"])
        st = wait_state(lambda s: s.get("call", {}).get("state") == "incoming",
                        timeout=20, label="incoming")
        if not st or st.get("call", {}).get("state") != "incoming":
            print("FAIL: 未收到来电: %s" % json.dumps(st))
            sys.exit(1)
        send_command(cmd="answer")
        st = wait_state(
            lambda s: (s.get("inbound", {}).get("framesDecoded") or 0) > 5,
            timeout=30, label="frames")
        inbound = (st or {}).get("inbound", {})
        if (inbound.get("framesDecoded") or 0) <= 0:
            print("FAIL: 接听后没有解码帧: %s" % json.dumps(st))
            sys.exit(1)
        print("PASS incoming inbound=%s luma=%s" %
              (json.dumps(inbound), screen_luma()))
    finally:
        stop_pc_peer(d)


def mode_remote(peer_name, expect_codec):
    """板卡远端全量 + 机器人。"""
    st = connect_app("android_remote")
    peer = next((p["id"] for p in st.get("roster", [])
                 if p["name"] == peer_name), -1)
    if peer < 0:
        print("FAIL: 名单里没有 %s: %s" % (peer_name, st.get("roster")))
        sys.exit(1)
    send_command(cmd="call", peer=peer)
    if wait_state(lambda s: s.get("dc", {}).get("state") == "open",
                  timeout=25, label="dc") is None:
        print("FAIL: DataChannel 未打开")
        sys.exit(1)
    time.sleep(2)

    def rc(op, timeout=12, **kw):
        send_command(cmd="rc", op=op, **kw)
        return wait_state(
            lambda s: s.get("rc", {}).get("done") is True
            and s["rc"]["lastOp"] == op, timeout=timeout, label=op)

    cases = [
        ("video.bitrate", {"kbps": 1500}),
        ("video.framerate", {"fps": 25}),
        ("video.degradation", {"mode": "balanced"}),
        ("audio.volume", {"percent": 40}),
        ("audio.processing", {"flag": "ns", "on": True}),
        ("status", {}),
    ]
    for op, kw in cases:
        s = rc(op, **kw)
        if not s or not s.get("rc", {}).get("ok"):
            print("FAIL: rc %s 失败: %s" % (op, json.dumps(s)))
            sys.exit(1)
        print("PASS rc", op, flush=True)
    s = rc("video.on")
    if not s or not s.get("rc", {}).get("ok"):
        print("FAIL: rc video.on 失败")
        sys.exit(1)
    st = wait_state(
        lambda s: (s.get("inbound", {}).get("framesDecoded") or 0) > 5,
        timeout=30, label="frames")
    inbound = (st or {}).get("inbound", {})
    if expect_codec == "h265" and "H265" not in (inbound.get("codec") or ""):
        print("FAIL: 入流 codec=%s" % inbound.get("codec"))
        sys.exit(1)

    send_command(cmd="robot_enable", on=True)
    time.sleep(1)
    send_command(cmd="robot_move", x=500, z=0)
    st = wait_state(lambda s: s.get("robot", {}).get("ack", -1) > 0,
                    timeout=15, label="robot ack")
    robot = (st or {}).get("robot", {})
    if robot.get("ack", -1) <= 0:
        print("FAIL: 机器人没有 ack: %s" % json.dumps(robot))
        sys.exit(1)
    send_command(cmd="robot_stop")
    send_command(cmd="robot_enable", on=False)
    luma = screen_luma()
    print("PASS remote inbound=%s robot=%s luma=%s" %
          (json.dumps(inbound), json.dumps(robot), luma))
    if luma is not None and luma < 16:
        print("FAIL: 有解码帧但画面全黑（YAVG=%s）" % luma)
        sys.exit(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mode", default="smoke",
                    choices=["smoke", "connect", "local", "board",
                             "uplink", "incoming", "remote"])
    ap.add_argument("--name", default=None)
    ap.add_argument("--peer-name", default="s4_board")
    ap.add_argument("--expect-codec", default="h265",
                    choices=["h265", "any"])
    args = ap.parse_args()
    global EXPECT_CODEC, APP_NAME
    EXPECT_CODEC = args.expect_codec
    APP_NAME = args.name or ("android_%s" % (
        SERIAL.replace("-", "")[-4:] if SERIAL else "min"))
    require_device()
    if args.mode == "smoke":
        mode_smoke()
    elif args.mode == "connect":
        mode_connect(APP_NAME)
    elif args.mode == "local":
        mode_local()
    elif args.mode == "uplink":
        mode_uplink()
    elif args.mode == "incoming":
        mode_incoming()
    elif args.mode == "remote":
        mode_remote(args.peer_name, EXPECT_CODEC)
    else:
        mode_board(args.peer_name)


if __name__ == "__main__":
    main()
