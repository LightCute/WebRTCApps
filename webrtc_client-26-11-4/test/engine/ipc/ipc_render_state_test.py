#!/usr/bin/env python3
"""渲染段状态机测试：停止后 get_video_render 不能再返回旧段。

覆盖：
1. 通话中 video_on → get_video_render remote 成功（ready=true，有段名）；
2. 对端 video_off → 再查 remote 必须失败（not_in_call），不能返回旧段；
3. 对端再 video_on → 查询成功且段名复用；
4. 本端 video_off → 再查 local 必须失败。

这是 UI“对端关视频后远端窗口残留”的引擎侧回归。

用法：python3 test/engine/ipc/ipc_render_state_test.py
"""

import json
import os
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

from common import harness  # noqa: E402
from common.harness import Daemon, fail  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888
LOGDIR = "/tmp/wc_render_state_logs"


def query_render(d, channel, timeout=5.0):
    """返回 (command.result, video_render)。失败时 render 为 None。"""
    d.drain()
    d.send(json.dumps({"cmd": "get_video_render",
                       "params": {"channel": channel}}))
    result = d.wait("command.result",
                    lambda e: e.get("cmd") == "get_video_render",
                    timeout=timeout)
    render = d.wait("video_render",
                    lambda e: e.get("channel") == channel, timeout=1.0)
    return result, render


def main():
    os.makedirs(LOGDIR, exist_ok=True)
    harness.LOG_DIR = LOGDIR
    a = Daemon("offerer", "/tmp/wc_render_state_a.sock")
    b = Daemon("answerer", "/tmp/wc_render_state_b.sock")
    try:
        a.start()
        a.connect()
        b.start()
        b.connect()
        a.send("register render_a")
        b.send("register render_b")
        if a.wait("signal_client.signed_in", timeout=15) is None:
            fail("a register")
        if b.wait("signal_client.signed_in", timeout=15) is None:
            fail("b register")
        # roster 是异步推送的，轮询直到对端出现。
        bid = 0
        roster = {}
        for _ in range(10):
            a.send("get_roster")
            roster = a.wait("signal_client.roster", timeout=5) or {}
            bid = next((p.get("id", 0) for p in roster.get("peers", [])
                        if p.get("name") == "render_b"), 0)
            if bid:
                break
            time.sleep(0.5)
        if not bid:
            fail(f"render_b not in roster: {roster}")

        a.send("set_video_device synthetic")
        b.send("set_video_device synthetic")
        a.send(f"call {bid}")
        if a.wait("peer_connection.state",
                  lambda e: e.get("state") == "connected", 20) is None:
            fail(f"call not connected; events={a.events()[-6:]}")
        a.send("video_on")
        if b.wait("remote_video.started", timeout=15) is None:
            fail("b remote video not started")
        b.send("video_on")
        if a.wait("remote_video.started", timeout=15) is None:
            fail("a remote video not started")
        time.sleep(1.0)

        # 1) 正常状态：remote 段可用
        result, render = query_render(b, "remote")
        if result is None or result.get("ok") is False:
            fail(f"remote render query failed: {result} {render}")
        if render is None or not render.get("name") or not render.get("ready"):
            fail(f"remote render info invalid: {render}")
        first_name = render["name"]
        print(f"T1 remote render ok name={first_name}")

        # 2) 对端 video_off：查询必须失败，且不能回旧段
        a.send("video_off")
        if b.wait("remote_video.stopped", timeout=15) is None:
            fail("b did not get remote_video.stopped")
        time.sleep(0.3)
        result, render = query_render(b, "remote")
        if result is None or result.get("ok", True) is not False:
            fail(f"T2 remote query should fail after stop: {result} {render}")
        if result.get("code") != "not_in_call":
            fail(f"T2 unexpected code: {result}")
        print(f"T2 stopped remote query rejected: {result.get('code')}")

        # 3) 对端重新 video_on：段名复用
        a.send("video_on")
        if b.wait("remote_video.started", timeout=15) is None:
            fail("b remote video not restarted")
        time.sleep(0.5)
        result, render = query_render(b, "remote")
        if result is None or result.get("ok") is False or render is None:
            fail(f"T3 remote restart query failed: {result} {render}")
        if render.get("name") != first_name:
            fail(f"T3 segment name not reused: {render.get('name')} vs "
                 f"{first_name}")
        print(f"T3 remote restart ok, name reused")

        # 4) 本端 video_off：local 查询必须失败
        b.send("video_off")
        if b.wait("video.state", lambda e: e.get("enabled") is False,
                  timeout=10) is None:
            fail("b local video_off 未生效")
        time.sleep(0.3)
        result, render = query_render(b, "local")
        if result is None or result.get("ok", True) is not False:
            fail(f"T4 local query should fail after off: {result} {render}")
        print("T4 stopped local query rejected")

        print("ipc render state ok")
    finally:
        for d in (a, b):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        for d in (a, b):
            try:
                d.proc.kill()
            except Exception:
                pass


if __name__ == "__main__":
    main()
