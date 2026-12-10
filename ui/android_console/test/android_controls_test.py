#!/usr/bin/env python3
"""按角色/布局对控件做 UI 黑盒 + intent 参数测试。

用法：python3 android_controls_test.py [tablet|phone|both]
"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
PHONE = os.environ.get("PHONE_SERIAL", "DNSYD23510501081")

results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""),
          flush=True)


def ui_has(d, text, contains=True):
    return d.find(text, contains=contains) is not None


def open_tab(d, role, title):
    idx = {"连接": 0, "视频": 1, "音频": 2,
           "远端": 3 if role == "controller" else -1,
           "机器人": 4 if role == "controller" else -1,
           "诊断": 5 if role == "controller" else 3}[title]
    if idx < 0:
        return False
    d.cmd(cmd="tab", index=idx)
    time.sleep(0.6)
    return True


def ensure_config(d):
    d.cmd(cmd="screen", value="config")
    time.sleep(0.8)


def run_device(d, label):
    print("\n=== %s (%s) ===" % (label, d.serial), flush=True)
    d.reset()
    role = (d.state() or {}).get("ui", {}).get("role", "?")
    layout = (d.state() or {}).get("ui", {}).get("layout", "?")
    check("%s 角色/布局" % label, role in ("controller", "call") and
          layout in ("tablet", "phone"), "%s/%s" % (role, layout))
    ensure_config(d)
    check("%s Tab 数量" % label,
          all(ui_has(d, t) for t in (["连接", "视频", "音频", "诊断"]
                                     + (["远端", "机器人"] if role == "controller"
                                        else []))),
          str([t for t in d.ui_dump() if len(t[0]) <= 4][:12]))

    # ---- 连接页
    d.tap_text("注册", contains=False)
    st = d.wait(lambda s: s.get("signaling") == "signed_in", timeout=15,
                label="注册")
    check("%s 注册" % label, bool(st and st.get("signaling") == "signed_in"),
          str(st and st.get("signaling")))
    st = d.state() or {}
    check("%s 状态栏信令 chip" % label,
          st.get("ui", {}).get("status", {}).get("signaling", "").startswith("信令 #"),
          str(st.get("ui", {}).get("status")))

    d.tap_text("刷新名单", contains=False)
    time.sleep(1.2)
    check("%s 刷新名单无异常" % label, d.state() is not None)

    # ICE 模式应用（relay）
    d.cmd(cmd="ice", mode="relay")
    time.sleep(0.5)
    st = d.state() or {}
    check("%s ICE 模式" % label, st.get("ui", {}).get("role") and
          st.get("iceMode") == "relay", str(st.get("iceMode")))

    # DC 文本（未在通话中，应失败但不崩）
    err_before = (d.state() or {}).get("logs", {}).get("error", 0)
    d.cmd(cmd="dc_text", text="hello")
    time.sleep(0.6)
    check("%s DC 未开发送负例" % label,
          (d.state() or {}).get("logs", {}).get("error", 0) >= err_before)

    # ---- 状态栏 chip 跳 Tab
    ensure_config(d)
    st = d.state() or {}
    chip = st.get("ui", {}).get("status", {}).get("video", "视频 off")
    d.tap_text(chip, contains=False)
    time.sleep(0.8)
    st = d.state() or {}
    check("%s chip 跳视频页" % label, st.get("ui", {}).get("tab") == "视频",
          "%s tab=%s" % (chip, st.get("ui", {}).get("tab")))

    # ---- 视频页
    open_tab(d, role, "视频")
    d.tap_text("开启视频", contains=False)
    st = d.wait(lambda s: s.get("local", {}).get("video", {}).get("on") is True,
                timeout=15, label="video on")
    check("%s 开启本端视频" % label,
          bool(st and st.get("local", {}).get("video", {}).get("on")),
          str(st and st.get("local", {}).get("video", {}).get("on")))
    check("%s 视频 chip" % label,
          (st or {}).get("ui", {}).get("status", {}).get("video") == "视频 on",
          str((st or {}).get("ui", {}).get("status")))

    # 档位：用 intent 验证参数链路
    d.cmd(cmd="video_profile", width=640, height=480, fps=30)
    st = d.wait(lambda s: s.get("local", {}).get("video", {}).get("width") == 640,
                timeout=10, label="profile")
    check("%s 档位参数" % label,
          (st or {}).get("local", {}).get("video", {}).get("width") == 640,
          str((st or {}).get("local", {}).get("video", {}).get("width")))
    d.cmd(cmd="bitrate", kbps=1500)
    d.cmd(cmd="framerate", fps=25)
    d.cmd(cmd="degradation", mode="maintain_resolution")
    st = d.wait(lambda s: (s.get("local", {}).get("video", {}).get("bitrateKbps") == 1500
                           and s.get("local", {}).get("video", {}).get("encodeFps") == 25
                           and s.get("local", {}).get("video", {}).get("degradation")
                           == "maintain_resolution"),
                timeout=10, label="params")
    v = (st or {}).get("local", {}).get("video", {})
    check("%s 码率/帧率/降级" % label,
          v.get("bitrateKbps") == 1500 and v.get("encodeFps") == 25
          and v.get("degradation") == "maintain_resolution", str(v))

    # 渲染勾选
    if ui_has(d, "本端预览"):
        d.tap_text("本端预览", contains=False)
        time.sleep(0.5)
        st = d.state() or {}
        check("%s 本端预览勾选" % label,
              st.get("local", {}).get("video", {}).get("localRender") is False,
              str(st.get("local", {}).get("video", {}).get("localRender")))
        d.tap_text("本端预览", contains=False)
    d.tap_text("关闭视频", contains=False)
    time.sleep(0.6)
    st = d.state() or {}
    check("%s 关闭本端视频" % label,
          st.get("local", {}).get("video", {}).get("on") is False,
          str(st.get("local", {}).get("video", {}).get("on")))

    # ---- 音频页
    ensure_config(d)
    open_tab(d, role, "音频")
    d.tap_text("开启音频", contains=False)
    st = d.wait(lambda s: s.get("local", {}).get("audio", {}).get("on") is True,
                timeout=10, label="audio on")
    check("%s 开启本端音频" % label,
          bool(st and st.get("local", {}).get("audio", {}).get("on")),
          str(st and st.get("local", {}).get("audio", {}).get("on")))
    d.tap_text("麦克风静音", contains=False)
    time.sleep(0.5)
    check("%s 麦克风静音" % label,
          (d.state() or {}).get("local", {}).get("audio", {}).get("micMuted") is True)
    d.tap_text("麦克风静音", contains=False)
    d.tap_text("扬声器静音", contains=False)
    time.sleep(0.5)
    st = d.state() or {}
    check("%s 扬声器静音" % label,
          st.get("local", {}).get("audio", {}).get("speakerMuted") is True,
          str(st.get("local", {}).get("audio", {}).get("speakerMuted")))
    check("%s 扬声 chip" % label,
          st.get("ui", {}).get("status", {}).get("speaker") == "扬声 静音",
          str(st.get("ui", {}).get("status")))
    d.tap_text("扬声器静音", contains=False)
    d.cmd(cmd="volume", percent=40)
    st = d.wait(lambda s: s.get("local", {}).get("audio", {}).get("volume") == 40,
                timeout=8, label="volume")
    check("%s 音量" % label,
          (st or {}).get("local", {}).get("audio", {}).get("volume") == 40,
          str((st or {}).get("local", {}).get("audio", {}).get("volume")))
    d.tap_text("关闭音频", contains=False)
    time.sleep(0.5)

    # ---- 诊断页
    ensure_config(d)
    open_tab(d, role, "诊断")
    d.scroll_to("转储")
    check("%s 诊断页" % label, ui_has(d, "转储"))
    d.tap_text("转储")
    time.sleep(0.5)
    check("%s 转储" % label, d.state() is not None)

    # ---- 壳：日志与视频/配置切换（两端统一）
    d.cmd(cmd="screen", value="config")
    time.sleep(0.6)
    before = (d.state() or {}).get("ui", {}).get("logPane")
    d.tap_text("日志", contains=False)
    time.sleep(0.5)
    after = (d.state() or {}).get("ui", {}).get("logPane")
    check("%s 日志展开/收起" % label, before != after, "%s->%s" % (before, after))
    d.tap_text("日志", contains=False)
    # 会话栏的「视频」按钮（避开 Tab 条里同名的视频 Tab）
    d.tap_text_where("视频", lambda b: b[1] < 300 and b[2] > b[0],
                     contains=False)
    st = d.wait(lambda s: s.get("ui", {}).get("screen") == "video",
                timeout=5, label="video-screen") or {}
    check("%s 视频全屏" % label,
          st.get("ui", {}).get("screen") == "video")
    # UI 收敛后通话页不再有「配置」角标按钮，改用等价入口回配置页。
    d.cmd(cmd="screen", value="config")
    st = d.wait(lambda s: s.get("ui", {}).get("screen") == "config",
                timeout=5, label="config-screen") or {}
    check("%s 返回配置界面" % label,
          st.get("ui", {}).get("screen") == "config")

    # ---- controller 专属：远端/机器人 Tab 可见
    if role == "controller":
        ensure_config(d)
        check("%s 远端 Tab" % label, ui_has(d, "远端"))
        check("%s 机器人 Tab" % label, ui_has(d, "机器人"))
        open_tab(d, role, "机器人")
        check("%s 视频页摇杆开关" % label,
              ui_has(d, "在视频预览页显示摇杆", contains=False))
        if ui_has(d, "允许机器人控制"):
            # 修复后：无通话（DC 未打开）时拒绝启用，并记一条错误日志。
            err_before = (d.state() or {}).get("logs", {}).get("error", 0)
            d.tap_text("允许机器人控制", contains=False)
            time.sleep(1.2)
            st = d.state() or {}
            check("%s 无通话拒绝机器人控制" % label,
                  st.get("robot", {}).get("enabled") is False,
                  str(st.get("robot", {}).get("enabled")))
            check("%s 拒绝有错误日志" % label,
                  st.get("logs", {}).get("error", 0) > err_before,
                  "%s->%s" % (err_before, st.get("logs", {}).get("error")))
    else:
        # call 角色：没有远端/机器人页，视频页也没有摇杆
        ensure_config(d)
        check("%s 无远端/机器人 Tab" % label,
              d.find("远端", contains=False) is None
              and d.find("机器人", contains=False) is None)
        d.cmd(cmd="screen", value="video")
        time.sleep(1.0)
        st = d.state() or {}
        check("%s 视频页无摇杆" % label,
              st.get("ui", {}).get("videoStickVisible") is False
              and st.get("ui", {}).get("videoStickRect") == "0,0,0,0",
              "visible=%s" % st.get("ui", {}).get("videoStickVisible"))

    # ---- 注销
    d.cmd(cmd="logout")
    st = d.wait(lambda s: s.get("signaling") in ("idle", "error"),
                timeout=6, label="logout")
    st = st or {}
    check("%s 注销" % label, st.get("signaling") in ("idle", "error"),
          str(st.get("signaling")))


def main():
    which = sys.argv[1] if len(sys.argv) > 1 else "both"
    if which in ("tablet", "both"):
        run_device(Device(TABLET, "tablet"), "tablet")
    if which in ("phone", "both"):
        run_device(Device(PHONE, "phone"), "phone")
    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    for name, ok in results:
        if not ok:
            print("FAILED:", name)
    sys.exit(0 if passed == len(results) else 1)


if __name__ == "__main__":
    main()
