#!/usr/bin/env python3
"""UI 收敛黑盒测试：首页卡片 / 自动媒体 / 悬浮球 / 网络表格 / 设置 / PiP 拖动。

用法：python3 android_ui_converge_test.py
前置：设备已装 debug APK；信令服务器上至少有一台空闲对端（板卡 elf 或 PC pc）。
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

SERIAL = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
IP_PORT = re.compile(r"^\d{1,3}(\.\d{1,3}){3}:\d+$")
results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(("PASS " if ok else "FAIL ") + name +
          ((" | " + detail) if detail else ""), flush=True)


def has(d, text, contains=True):
    return d.find(text, contains=contains) is not None


def tap_switch_right(d, label):
    b = d.find(label)
    if not b:
        return False
    d.shell("input", "tap", str(b[2] - 90), str((b[1] + b[3]) // 2))
    time.sleep(0.8)
    return True


def screen_size(d):
    out = d.shell("wm", "size").stdout or ""
    m = re.search(r"(\d+)x(\d+)", out)
    return (int(m.group(1)), int(m.group(2))) if m else (2200, 1440)


def run(d):
    d.reset()
    st = d.wait(lambda s: s.get("signaling") == "signed_in", 20, label="signin")
    if not st:
        check("启动登录", False, "未登录")
        return
    check("启动登录", True, "id=%s" % st.get("myId"))
    ui = st.get("ui", {})
    check("首页默认", ui.get("screen") == "home", str(ui.get("screen")))
    check("首页卡片", (ui.get("homeCards") or 0) >= 1,
          "cards=%s" % ui.get("homeCards"))
    check("首页标题/高级", has(d, "在线设备") and has(d, "高级"))
    check("默认 ICE=auto", st.get("iceMode") == "auto", str(st.get("iceMode")))

    idle = [p for p in st.get("roster", [])
            if p.get("id", -1) > 0 and p.get("id") != st.get("myId")
            and p.get("state") == "idle"]
    # 优先板卡（有 rc agent，能验证自动媒体）；没有板卡才退到其它对端。
    peers = [p for p in idle if p.get("name") == "elf"] or idle
    if not peers:
        check("在线对端", False, "roster 中没有空闲对端")
        return
    peer = peers[0]
    check("在线对端", True, "%s#%s" % (peer["name"], peer["id"]))

    # 点卡片呼叫
    if not d.tap_text(peer["name"], contains=False):
        d.cmd(cmd="call", peer=peer["id"])
    st = d.wait(lambda s: s.get("call", {}).get("state") == "connected",
                timeout=20, label="call")
    check("卡片呼叫进入通话页",
          bool(st and st.get("ui", {}).get("screen") == "video"),
          str((st or {}).get("ui", {}).get("screen")))

    # 自动媒体：本端前置 720p@30 + 音频；远端 480p@30 + 音频
    st = d.wait(lambda s:
                s.get("local", {}).get("video", {}).get("on") is True and
                s.get("local", {}).get("audio", {}).get("on") is True and
                s.get("rc", {}).get("video", {}).get("on") is True and
                s.get("rc", {}).get("audio", {}).get("on") is True,
                timeout=20, label="auto-media")
    st = st or {}
    lv = st.get("local", {}).get("video", {})
    rv = st.get("rc", {}).get("video", {})
    check("自动媒体已开启", lv.get("on") is True and rv.get("on") is True,
          "local=%s rc=%s" % (lv.get("on"), rv.get("on")))
    check("本端默认前置 720p@30",
          lv.get("device") == "1" and lv.get("width") == 1280 and
          lv.get("height") == 720 and lv.get("fps") == 30, str(lv))
    check("远端默认 480p@30",
          rv.get("width") == 640 and rv.get("height") == 480 and
          rv.get("fps") == 30, str(rv))
    check("自动音频两端", st.get("local", {}).get("audio", {}).get("on") is True
          and st.get("rc", {}).get("audio", {}).get("on") is True)
    check("PiP 可见", st.get("ui", {}).get("pipVisible") is True,
          str(st.get("ui", {}).get("pipVisible")))

    # 悬浮球默认右上角
    st = d.wait(lambda s: s.get("ui", {}).get("ballRect") not in
                (None, "", "0,0,0,0"), timeout=6, label="ball") or {}
    rect = [int(x) for x in (st.get("ui", {}).get("ballRect") or
                             "0,0,0,0").split(",")]
    sw, sh = screen_size(d)
    check("悬浮球在右上", len(rect) == 4 and rect[2] > 0 and
          rect[1] < sh // 3 and rect[0] > sw // 2,
          "rect=%s screen=%dx%d" % (rect, sw, sh))

    # PiP 拖动：位置变化但主画面不变（等布局完成后再取 rect）
    st = d.wait(lambda s: s.get("ui", {}).get("pipRect") not in
                (None, "", "0,0,0,0"), timeout=8, label="pip") or {}
    r = [int(x) for x in (st.get("ui", {}).get("pipRect") or "0,0,0,0").split(",")]
    main_before = st.get("ui", {}).get("mainStream")
    if len(r) == 4 and r[2] > 0:
        cx, cy = r[0] + r[2] // 2, r[1] + r[3] // 2
        d.shell("input", "swipe", str(cx), str(cy), str(260),
                str(sh // 2), "600")
        time.sleep(1.2)
        st = d.state() or {}
        after = st.get("ui", {}).get("pipRect")
        check("PiP 可拖动", after not in (None, "0,0,0,0") and
              after != "%d,%d,%d,%d" % tuple(r),
              "before=%s after=%s" % (r, after))
        check("拖动不切换主画面",
              st.get("ui", {}).get("mainStream") == main_before,
              str(st.get("ui", {}).get("mainStream")))
    else:
        check("PiP 可拖动", False, "pipRect=%s" % r)

    # 关渲染再 dump（SurfaceView 解码时 uiautomator 取不到 idle）
    d.cmd(cmd="render_remote", on=False)
    d.cmd(cmd="render_local", on=False)
    time.sleep(0.8)

    # 网络窗口表格 + 候选地址
    d.cmd(cmd="overlay", value="network")
    time.sleep(1.2)
    st = d.state() or {}
    net = st.get("net", {})
    check("网络窗口打开", st.get("ui", {}).get("overlay") == "network")
    check("网络表格表头/通道",
          all(has(d, t, contains=False) for t in
              ("网络状态", "通道", "下行", "上行", "丢包",
               "视频", "音频", "数据", "总计")))
    local_ep = "%s:%s" % (net.get("localAddress"), net.get("localPort"))
    remote_ep = "%s:%s" % (net.get("remoteAddress"), net.get("remotePort"))
    check("本端候选 ip:port", bool(IP_PORT.match(local_ep)), local_ep)
    check("对端候选 ip:port", bool(IP_PORT.match(remote_ep)), remote_ep)
    check("连接信息行", (net.get("rttMs") or -1) >= 0 and
          net.get("dtlsState") == "connected" and
          net.get("protocol") == "udp",
          "rtt=%s dtls=%s proto=%s" % (net.get("rttMs"),
                                       net.get("dtlsState"),
                                       net.get("protocol")))

    # 悬浮球展开（渲染已关可 dump）
    d.cmd(cmd="balls", on=True)
    time.sleep(0.8)
    st = d.state() or {}
    check("悬浮球展开", st.get("ui", {}).get("ballsOpen") is True)
    check("4 个功能球",
          all(has(d, t, contains=False) for t in ("网络", "设置", "调试", "挂断")))

    # 设置面板：默认前置 + 音频一开关两端 + 远端视频开关
    d.cmd(cmd="overlay", value="settings")
    time.sleep(1.0)
    check("设置面板默认前置", has(d, "前置摄像头"))
    st = d.state() or {}
    prev = st.get("local", {}).get("audio", {}).get("on") is True
    if tap_switch_right(d, "开启音频（本端 + 远端）"):
        want = not prev
        st = d.wait(lambda s:
                    s.get("local", {}).get("audio", {}).get("on") is want and
                    s.get("rc", {}).get("audio", {}).get("on") is want,
                    timeout=10, label="audio") or {}
        check("音频开关=本端+远端",
              st.get("local", {}).get("audio", {}).get("on") is want and
              st.get("rc", {}).get("audio", {}).get("on") is want,
              "prev=%s want=%s local=%s rc=%s" % (
                  prev, want,
                  st.get("local", {}).get("audio", {}).get("on"),
                  st.get("rc", {}).get("audio", {}).get("on")))
        # 恢复音频开
        if not want:
            tap_switch_right(d, "开启音频（本端 + 远端）")
            time.sleep(1.0)
    else:
        check("音频开关=本端+远端", False, "找不到开关")

    # 远端视频开关：关 → 开
    if tap_switch_right(d, "启用远端视频"):
        st = d.wait(lambda s: s.get("rc", {}).get("video", {}).get("on")
                    is False, timeout=8, label="rv-off") or {}
        ok_off = st.get("rc", {}).get("video", {}).get("on") is False
        tap_switch_right(d, "启用远端视频")
        st = d.wait(lambda s: s.get("rc", {}).get("video", {}).get("on")
                    is True, timeout=8, label="rv-on") or {}
        check("远端视频开关", ok_off and
              st.get("rc", {}).get("video", {}).get("on") is True,
              "off_ok=%s on=%s" % (ok_off,
                                   st.get("rc", {}).get("video", {}).get("on")))
    else:
        check("远端视频开关", False, "找不到开关")

    # 挂断球回首页 + 缩略图
    d.cmd(cmd="overlay", value="none")
    time.sleep(0.5)
    d.cmd(cmd="balls", on=True)
    time.sleep(0.8)
    b = d.find("挂断", contains=False)
    if b:
        d.tap_bounds(b)
    st = d.wait(lambda s: s.get("ui", {}).get("screen") == "home",
                timeout=10, label="hangup") or {}
    check("挂断回首页", st.get("ui", {}).get("screen") == "home",
          str(st.get("ui", {}).get("screen")))
    cards = st.get("home", {}).get("cards", [])
    check("首页缩略图", any(c.get("name") == peer["name"] and c.get("thumb")
                          for c in cards), str(cards))

    # 测试用指定连接模式：空闲时切 relay → 再呼叫，验证中继候选与服务器地址
    d.cmd(cmd="ice", mode="relay")
    time.sleep(0.8)
    d.cmd(cmd="call", peer=peer["id"])
    st = d.wait(lambda s: s.get("call", {}).get("state") == "connected"
                and s.get("net", {}).get("localCand") == "relay"
                and (s.get("net", {}).get("localAddress") or "") != "",
                timeout=25, label="relay-call") or {}
    net = st.get("net", {})
    check("relay 模式候选中继", net.get("localCand") == "relay",
          "%s %s" % (net.get("localCand"), net.get("remoteCand")))
    check("relay 显示服务器地址",
          (net.get("localAddress") or "").startswith("120.79.210.6") or
          (net.get("remoteAddress") or "").startswith("120.79.210.6"),
          "local=%s remote=%s" % (net.get("localAddress"),
                                  net.get("remoteAddress")))
    d.cmd(cmd="hangup")
    d.wait(lambda s: s.get("ui", {}).get("screen") == "home",
           timeout=10, label="relay-hangup")
    d.cmd(cmd="ice", mode="auto")
    time.sleep(0.5)

    # 高级入口 → 旧 Tab；再回首页
    d.tap_text("高级")
    time.sleep(0.8)
    st = d.state() or {}
    check("高级页 Tab", st.get("ui", {}).get("screen") == "config" and
          has(d, "连接") and has(d, "诊断"))
    d.cmd(cmd="screen", value="home")
    time.sleep(1.5)
    st = d.state() or {}
    check("回首页", st.get("ui", {}).get("screen") == "home")


def main():
    d = Device(SERIAL, "tablet")
    run(d)
    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    for name, ok in results:
        if not ok:
            print("FAILED:", name)
    sys.exit(0 if passed == len(results) else 1)


if __name__ == "__main__":
    main()
