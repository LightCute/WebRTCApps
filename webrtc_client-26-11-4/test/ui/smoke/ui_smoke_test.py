#!/usr/bin/env python3
"""Phase 0 冒烟：UiProcess + 状态快照 + 命令日志 + 新脚本动词。

用例 1：UI 连接/注册/roster；用 set/click/slider/check/select 操作真实控件；
        导出 state1/state2、截图；断言命令日志与最终状态。
用例 2：UI 运行中注册新客户端，状态文件“变化即写”能观察到 roster 更新。
"""
import json
import os
import socket
import subprocess
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)
from common import harness, paths  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402

PORT = 9897
SOCK_A = "/tmp/wc_ui_smoke_a.sock"
SOCK_B = "/tmp/wc_ui_smoke_b.sock"
SOCK_C = "/tmp/wc_ui_smoke_c.sock"
ENV_FILE = "/tmp/wc_ui_smoke.env"
LOG_DIR = "/tmp/wc_ui_smoke_logs"

FAILED = []
PASSED = 0


def check(name, cond, detail=""):
    global PASSED
    if cond:
        PASSED += 1
        print("PASS:", name, flush=True)
    else:
        FAILED.append(name)
        print("FAIL:", name, detail, flush=True)


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def wait_for_port(port, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(0.5)
        ok = s.connect_ex(("127.0.0.1", port)) == 0
        s.close()
        if ok:
            return
        time.sleep(0.2)
    raise RuntimeError("port not listening: " + str(port))


def main():
    global FAILED
    for path in (SOCK_A, SOCK_B, SOCK_C):
        try:
            os.unlink(path)
        except OSError:
            pass
    with open(ENV_FILE, "w") as f:
        f.write("ICE_TRANSPORTS=host\n")

    harness.BIN = paths.ENGINE
    harness.ENV = ENV_FILE
    harness.SERVER = "127.0.0.1"
    harness.PORT = PORT
    harness.LOG_DIR = LOG_DIR

    srv = subprocess.Popen(
        [paths.SIGNAL_BIN, "--port", str(PORT), "--ping_interval", "2"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for_port(PORT)
    beta = harness.Daemon("beta", SOCK_B)
    alpha = harness.Daemon("alpha", SOCK_A)
    gamma = harness.Daemon("gamma", SOCK_C)
    ui = None
    ui2 = None
    try:
        beta.start()
        beta.connect()
        beta.send("register beta 127.0.0.1 %d" % PORT)
        signed_in = beta.wait("signal_client.signed_in", timeout=10)
        if signed_in is None:
            fail("beta 注册失败")
        beta_id = int(signed_in.get("id", 0))

        alpha.start()

        ui = UiProcess("smoke", SOCK_A,
                       server="127.0.0.1:%d" % PORT,
                       client_name="robot01",
                       tab=3, diag_page=2,
                       auto_connect=True, auto_register=True)
        state1 = os.path.join(ui.dir, "state1.json")
        state2 = os.path.join(ui.dir, "state2.json")
        shot = ui.screenshot("smoke.png")
        script = [
            "wait 1200",
            "dumpstate %s" % state1,
            "set rawConsoleEdit get_video_status",
            "click rawSendButton",
            "wait 300",
            "slider volumeSlider 60",
            "wait 400",
            "check aecCheck on",
            "wait 200",
            "check aecCheck off",
            "wait 300",
            "select rosterCombo beta",
            "wait 200",
            "click callButton",
            "wait 1800",
            "dumpstate %s" % state2,
            "screenshot %s" % shot,
            "exit 0",
        ]
        rc = ui.run(script, timeout=30)
        check("UI 退出码 0", rc == 0, "rc=%s" % rc)

        s1 = ui.read_json(state1)
        check("state1 schema", s1.get("schema") == 1, str(s1)[:160])
        check("state1 signedIn",
              s1.get("connection", {}).get("signedIn") is True)
        check("state1 roster 含 beta",
              any(p.get("name") == "beta"
                  for p in s1.get("roster", [])),
              str(s1.get("roster")))
        check("state1 ui.tab/diagPage",
              s1.get("ui", {}).get("tab") == 3 and
              s1.get("ui", {}).get("diagPage") == 2,
              str(s1.get("ui")))

        commands = ui.commands()
        check("command-log 非空", len(commands) > 0, "n=%d" % len(commands))
        check("command-log register",
              ui.has_command("register",
                             {"name": "robot01"}), str(commands[:2]))
        check("command-log get_video_status",
              ui.has_command("get_video_status"))
        check("command-log set_audio_config(speaker_volume)",
              any(e.get("cmd") == "set_audio_config" and
                  (e.get("params") or {}).get("key") == "speaker_volume"
                  for e in commands), str(commands))
        check("command-log set_audio_processing(aec)",
              any(e.get("cmd") == "set_audio_processing" and
                  (e.get("params") or {}).get("flag") == "aec"
                  for e in commands), str(commands))
        check("command-log call",
              any(e.get("cmd") == "call" and
                  (e.get("params") or {}).get("peer_id") == beta_id
                  for e in commands), "beta_id=%s" % beta_id)

        s2 = ui.read_json(state2)
        check("state2 inCall",
              s2.get("call", {}).get("inCall") is True,
              str(s2.get("call")))
        check("state2 peer_id",
              s2.get("call", {}).get("peerId") == beta_id,
              str(s2.get("call")))
        check("截图存在且非空",
              os.path.exists(shot) and os.path.getsize(shot) > 0)

        # ---- 用例 2：运行中注册新客户端，状态“变化即写” ----
        ui2 = UiProcess("live", SOCK_A,
                        server="127.0.0.1:%d" % PORT,
                        client_name="probe",
                        auto_connect=True, auto_register=False)
        ui2.start(["wait 6000", "exit 0"])
        check("UI2 水合 signedIn",
              ui2.wait_state("connection.signedIn", True, timeout=10))
        gamma.start()
        gamma.connect()
        gamma.send("register gamma 127.0.0.1 %d" % PORT)
        check("UI2 观察到 gamma 入 roster",
              ui2.wait_until(
                  lambda s: any(p.get("name") == "gamma"
                                for p in s.get("roster", [])),
                  timeout=10))
        check("UI2 退出 0", ui2.wait(20) == 0)
    finally:
        for proc in (ui, ui2):
            if proc is not None:
                proc.cleanup()
        for daemon in (beta, alpha, gamma):
            if daemon.proc is not None and daemon.proc.poll() is None:
                daemon.proc.terminate()
        srv.terminate()
        for daemon in (beta, alpha, gamma):
            if daemon.proc is not None:
                try:
                    daemon.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    daemon.proc.kill()
        try:
            srv.wait(timeout=5)
        except subprocess.TimeoutExpired:
            srv.kill()
        for path in (SOCK_A, SOCK_B, SOCK_C):
            try:
                os.unlink(path)
            except OSError:
                pass

    if FAILED:
        fail("ui smoke 失败 %d 项: %s" % (len(FAILED), ", ".join(FAILED)))
    print("PASS: ui_smoke_test (%d checks)" % PASSED)


if __name__ == "__main__":
    main()
