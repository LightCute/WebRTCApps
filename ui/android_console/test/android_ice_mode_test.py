#!/usr/bin/env python3
"""ICE 模式：真实 UI 选择不回弹 + 通话中立即 ICE 重建 + 重启回 relay。

只用 UI 操作下拉框，不依赖 `cmd ice` intent，专门覆盖此前
「选完自动弹回 relay」的问题。

用法：python3 android_ice_mode_test.py [switch]
  switch  只跑通话中 relay→host→relay 重建这一段。
"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
PHONE = os.environ.get("PHONE_SERIAL", "DNSYD23510501081")
NAME_A = "pad_ice"
NAME_B = "phone_ice"

MODES = ["relay", "auto", "srflx", "host"]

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


def ui_has(d, text, contains=True):
    return any((text in t) if contains else (t == text) for t, _ in d.ui_dump())


def open_connection_tab(d):
    d.cmd(cmd="screen", value="config")
    time.sleep(0.6)
    d.cmd(cmd="tab", index=0)
    time.sleep(0.9)


def frames(st, key, field):
    return (st or {}).get(key, {}).get(field, 0) or 0


def peer_id(state, name):
    return next((p["id"] for p in (state or {}).get("roster", [])
                 if p["name"] == name), -1)


def select_ice(d, target):
    """冻结刷新 → 点开 Spinner → 点弹窗条目 → 解冻。

    返回 (ok, detail)；ok 表示确实点到了目标条目，detail 便于失败诊断。
    """
    cur = (d.state() or {}).get("iceMode", "relay")
    if cur == target:
        return True, "already %s" % target
    d.cmd(cmd="freeze", on=True)
    time.sleep(0.6)
    try:
        nodes = d.ui_dump_raw()
        b = next((bounds for text, bounds in nodes if text == cur), None)
        if b is None:
            texts = [t for t, _ in nodes][:20]
            return False, "spinner %r 不可见: %s" % (cur, texts)
        d.tap_bounds(b)
        time.sleep(0.6)
        nodes = d.ui_dump_raw()
        tb = next((bounds for text, bounds in nodes if text == target), None)
        if tb is None:
            texts = [t for t, _ in nodes][:30]
            d.shell("input", "keyevent", "4")   # 关掉弹窗
            return False, "弹窗里没有 %r: %s" % (target, texts)
        d.tap_bounds(tb)
        time.sleep(0.6)
        return True, "tapped %s" % target
    finally:
        d.cmd(cmd="freeze", on=False)
        time.sleep(0.4)


def idle_selection(d, label):
    open_connection_tab(d)
    for mode in ("auto", "srflx", "host", "relay"):
        ok, why = select_ice(d, mode)
        st = d.wait(lambda s, m=mode: s.get("iceMode") == m, timeout=4,
                    label="%s select %s" % (label, mode))
        check("%s 空闲选中 %s" % (label, mode),
              bool(ok and st and st.get("iceMode") == mode),
              "%s state=%s" % (why, (st or {}).get("iceMode")))
        # 跨多个 1s refresh tick 不回弹
        time.sleep(3.2)
        st = d.state() or {}
        check("%s %s 3秒不回弹" % (label, mode), st.get("iceMode") == mode,
              str(st.get("iceMode")))
        check("%s 下拉框显示 %s" % (label, mode),
              ui_has(d, mode, contains=False))


def start_call(caller, callee, callee_name):
    caller.cmd(cmd="refresh")
    time.sleep(0.8)
    pid = peer_id(caller.state() or {}, callee_name)
    if pid <= 0:
        return False
    caller.cmd(cmd="call", peer=pid)
    callee.wait(lambda s: s.get("call", {}).get("state") == "incoming",
                timeout=12, label="incoming")
    callee.cmd(cmd="answer")
    a = caller.wait(lambda s: s.get("call", {}).get("state") == "connected",
                    timeout=12, label="caller connected")
    b = callee.wait(lambda s: s.get("call", {}).get("state") == "connected",
                    timeout=12, label="callee connected")
    return bool(a and b)


def candidate_is(st, kind):
    pc = (st or {}).get("pc", {})
    return (pc.get("ice") in ("CONNECTED", "COMPLETED")
            and kind in (pc.get("localCandidateType"),
                         pc.get("remoteCandidateType")))


def switch_both(A, B, mode, label):
    open_connection_tab(A)
    open_connection_tab(B)
    ok_a, why_a = select_ice(A, mode)
    ok_b, why_b = select_ice(B, mode)
    check("%s 两端 UI 选中 %s" % (label, mode), ok_a and ok_b,
          "a=%s b=%s" % (why_a, why_b))
    sa = A.wait(lambda s: s.get("iceMode") == mode, timeout=5,
                label=label + " A mode")
    sb = B.wait(lambda s: s.get("iceMode") == mode, timeout=5,
                label=label + " B mode")
    check("%s 模式不回弹" % label,
          bool(sa and sb and sa.get("iceMode") == mode
               and sb.get("iceMode") == mode))
    sa = A.wait(lambda s: candidate_is(s, mode), timeout=25,
                label=label + " A cand")
    sb = B.wait(lambda s: candidate_is(s, mode), timeout=25,
                label=label + " B cand")
    check("%s 连通并选中 %s" % (label, mode),
          bool(sa and sb and candidate_is(sa, mode) and candidate_is(sb, mode)),
          "a=%s b=%s" % ((sa or {}).get("pc"), (sb or {}).get("pc")))
    check("%s 通话仍为 connected" % label,
          bool(sa and sb
               and sa.get("call", {}).get("state") == "connected"
               and sb.get("call", {}).get("state") == "connected"),
          "a=%s b=%s" % ((sa or {}).get("call"), (sb or {}).get("call")))
    return sa, sb


def main():
    A = Device(TABLET, "tablet")
    B = Device(PHONE, "phone")
    for d in (A, B):
        d.shell("run-as", "com.webrtc.console", "rm", "-f", "files/crash.log")

    only_switch = len(sys.argv) > 1 and sys.argv[1] == "switch"
    if only_switch:
        # 只跑通话中模式切换这一段（含最初 host→relay 的失败项）。
        sa = A.connect(NAME_A)
        sb = B.connect(NAME_B)
        check("双端注册", bool(sa and sb
                              and sa.get("signaling") == "signed_in"
                              and sb.get("signaling") == "signed_in"))
    else:
        sa = A.connect(NAME_A)
        sb = B.connect(NAME_B)
        check("双端注册", bool(sa and sb
                              and sa.get("signaling") == "signed_in"
                              and sb.get("signaling") == "signed_in"))

        log("=== 空闲 UI 选择 / 不回弹 ===")
        idle_selection(A, "tablet")
        idle_selection(B, "phone")

        log("=== 重启回 relay ===")
        A.reset()
        time.sleep(2.5)
        st = A.state() or {}
        check("重启后默认 relay", st.get("iceMode") == "relay",
              str(st.get("iceMode")))
        A.connect(NAME_A)
        B.cmd(cmd="refresh")
        time.sleep(0.8)

    log("=== 通话中立即 ICE 重建：relay -> host -> relay ===")
    if not start_call(A, B, NAME_B):
        check("建立通话", False, "呼叫失败")
        A.cmd(cmd="logout")
        B.cmd(cmd="logout")
        finish()
        return
    check("建立通话", True)
    A.cmd(cmd="video_profile", width=640, height=480, fps=30)
    B.cmd(cmd="video_profile", width=640, height=480, fps=30)
    A.cmd(cmd="video_on")
    B.cmd(cmd="video_on")
    base_a = A.wait(lambda s: frames(s, "inbound", "framesDecoded") > 10,
                    timeout=20, label="A video")
    base_b = B.wait(lambda s: frames(s, "inbound", "framesDecoded") > 10,
                    timeout=20, label="B video")
    check("建立通话后双向出画面",
          frames(base_a, "inbound", "framesDecoded") > 10
          and frames(base_b, "inbound", "framesDecoded") > 10)
    base_a = frames(base_a, "inbound", "framesDecoded")
    base_b = frames(base_b, "inbound", "framesDecoded")

    switch_both(A, B, "host", "relay→host")
    A.cmd(cmd="screen", value="video")
    B.cmd(cmd="screen", value="video")
    sa = A.wait(lambda s: frames(s, "inbound", "framesDecoded") > base_a + 5,
                timeout=25, label="A video resume")
    sb = B.wait(lambda s: frames(s, "inbound", "framesDecoded") > base_b + 5,
                timeout=25, label="B video resume")
    check("host 重建后视频恢复",
          frames(sa, "inbound", "framesDecoded") > base_a + 5
          and frames(sb, "inbound", "framesDecoded") > base_b + 5,
          "a=%s b=%s" % (frames(sa, "inbound", "framesDecoded"),
                         frames(sb, "inbound", "framesDecoded")))
    base_a = frames(sa, "inbound", "framesDecoded")
    base_b = frames(sb, "inbound", "framesDecoded")

    switch_both(A, B, "relay", "host→relay")
    A.cmd(cmd="screen", value="video")
    B.cmd(cmd="screen", value="video")
    sa = A.wait(lambda s: frames(s, "inbound", "framesDecoded") > base_a + 5,
                timeout=25, label="A video resume2")
    sb = B.wait(lambda s: frames(s, "inbound", "framesDecoded") > base_b + 5,
                timeout=25, label="B video resume2")
    check("relay 重建后视频恢复",
          frames(sa, "inbound", "framesDecoded") > base_a + 5
          and frames(sb, "inbound", "framesDecoded") > base_b + 5)

    crash_a = A.shell("run-as", "com.webrtc.console", "cat",
                      "files/crash.log").stdout
    crash_b = B.shell("run-as", "com.webrtc.console", "cat",
                      "files/crash.log").stdout
    check("无崩溃日志", not crash_a.strip() and not crash_b.strip())

    A.cmd(cmd="hangup")
    B.cmd(cmd="hangup")
    A.cmd(cmd="logout")
    B.cmd(cmd="logout")
    finish()


if __name__ == "__main__":
    main()
