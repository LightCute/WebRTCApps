#!/usr/bin/env python3
"""信令断开收尾测试：通话中断网 → 自动退出通话并回首页；恢复后手动重连。

用法：python3 android_signal_loss_test.py
注意：会临时关闭/恢复平板 WiFi（约 10 秒）。
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device, SERVER  # noqa: E402

SERIAL = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(("PASS " if ok else "FAIL ") + name +
          ((" | " + detail) if detail else ""), flush=True)


def main():
    d = Device(SERIAL, "tablet")
    d.reset()
    st = d.wait(lambda s: s.get("signaling") == "signed_in", 20, label="signin")
    if not st:
        check("启动登录", False)
        return
    idle = [p for p in st.get("roster", [])
            if p.get("id", -1) > 0 and p.get("id") != st.get("myId")
            and p.get("state") == "idle"]
    peers = [p for p in idle if p.get("name") == "elf"] or idle
    if not peers:
        check("在线对端", False, "roster 无空闲对端")
        return
    peer = peers[0]
    d.cmd(cmd="call", peer=peer["id"])
    st = d.wait(lambda s: s.get("call", {}).get("state") == "connected",
                timeout=20, label="call")
    check("建立通话", bool(st and st.get("call", {}).get("state") == "connected"))
    # 等自动媒体起来，确保断开时有东西要收尾
    st = d.wait(lambda s: s.get("local", {}).get("video", {}).get("on")
                and s.get("local", {}).get("audio", {}).get("on"),
                timeout=15, label="auto-media")
    check("自动媒体已开启", bool(st and st.get("local", {}).get("video", {}).get("on")))

    try:
        d.shell("svc", "wifi", "disable")
        st = d.wait(lambda s: s.get("ui", {}).get("screen") == "home", timeout=12,
                    label="signal-loss")
        st = st or {}
        check("断网后回首页", st.get("ui", {}).get("screen") == "home",
              str(st.get("ui", {}).get("screen")))
        check("断网后通话结束", st.get("call", {}).get("state") in ("ended", "idle"),
              str(st.get("call")))
        check("断网后媒体关闭",
              st.get("local", {}).get("video", {}).get("on") is False and
              st.get("local", {}).get("audio", {}).get("on") is False,
              "video=%s audio=%s" % (
                  st.get("local", {}).get("video", {}).get("on"),
                  st.get("local", {}).get("audio", {}).get("on")))
        check("断网后 DC 关闭", st.get("dc", {}).get("state") == "closed",
              str(st.get("dc", {}).get("state")))
        check("断网后未自动重连", st.get("signaling") != "signed_in",
              str(st.get("signaling")))
    finally:
        d.shell("svc", "wifi", "enable")
        time.sleep(10)

    # 恢复后手动重连（首页状态点击 / 等价 connect intent）
    d.cmd(cmd="connect", server=SERVER, name="android_loss")
    st = d.wait(lambda s: s.get("signaling") == "signed_in", timeout=20,
                label="relogin")
    check("恢复后手动重连", bool(st and st.get("signaling") == "signed_in"),
          str((st or {}).get("signaling")))

    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    sys.exit(0 if passed == len(results) else 1)


if __name__ == "__main__":
    main()
