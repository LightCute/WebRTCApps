#!/usr/bin/env python3
"""视频预览页摇杆：显示开关、真实触摸轴值、松手归零、开关持久化。

仅 controller 角色有机器人能力；平板为 controller。
"""

import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
NAME = "pad_stick"
CHECKBOX = "在视频预览页显示摇杆"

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


def open_robot_tab(d):
    d.cmd(cmd="screen", value="config")
    time.sleep(0.6)
    d.tap_text("机器人", contains=False)
    time.sleep(0.8)


def rect_of(st):
    try:
        return [int(v) for v in (st["ui"]["videoStickRect"]).split(",")]
    except Exception:
        return [0, 0, 0, 0]


def screen_size(d):
    out = d.shell("wm", "size").stdout
    for line in out.splitlines():
        if ":" in line:
            wh = line.split(":")[1].strip().split("x")
            if len(wh) == 2:
                return int(wh[0]), int(wh[1])
    return 0, 0


def hold_diagonal(d, rect, ms=2500):
    """按住摇杆向右上拖：期望 x>0（上）、z<0（右），返回按住期间采样到的峰谷值。"""
    x0 = rect[0] + rect[2] // 2
    y0 = rect[1] + rect[3] // 2
    x1 = x0 + int(rect[2] * 0.32)
    y1 = y0 - int(rect[3] * 0.32)
    swipe = threading.Thread(
        target=lambda: d.shell("input", "swipe", str(x0), str(y0),
                               str(x1), str(y1), str(ms)))
    swipe.start()
    peak_x, low_z = 0, 0
    deadline = time.time() + ms / 1000.0 + 1.5
    while time.time() < deadline:
        robot = (d.state() or {}).get("robot", {})
        peak_x = max(peak_x, robot.get("x", 0))
        low_z = min(low_z, robot.get("z", 0))
        if peak_x > 0 and low_z < 0:
            break
        time.sleep(0.2)
    swipe.join()
    return peak_x, low_z


def main():
    A = Device(TABLET, "tablet")
    A.connect(NAME)
    st = A.state() or {}
    check("角色为 controller", st.get("ui", {}).get("role") == "controller",
          str(st.get("ui", {}).get("role")))

    open_robot_tab(A)
    check("机器人 Tab 有「%s」" % CHECKBOX, ui_has(A, CHECKBOX, contains=False))
    if not (A.state() or {}).get("ui", {}).get("videoJoystick"):
        A.tap_text(CHECKBOX, contains=False)
    st = A.wait(lambda s: s.get("ui", {}).get("videoJoystick") is True,
                timeout=6, label="show on")
    check("勾选后开关=on", bool(st and st["ui"].get("videoJoystick") is True))

    A.cmd(cmd="screen", value="video")
    st = A.wait(lambda s: s.get("ui", {}).get("videoStickVisible") is True
                and rect_of(s)[2] > 0, timeout=6, label="stick visible")
    st = st or {}
    rect = rect_of(st)
    check("视频页摇杆可见",
          st.get("ui", {}).get("videoStickVisible") is True and rect[2] > 0,
          "rect=%s" % rect)
    sw, sh = screen_size(A)
    in_left_bottom = (rect[2] > 0 and rect[0] + rect[2] // 2 < sw // 2
                      and rect[1] + rect[3] // 2 > sh // 2)
    check("摇杆在左下角", in_left_bottom,
          "rect=%s screen=%dx%d" % (rect, sw, sh))

    peak_x, low_z = hold_diagonal(A, rect)
    check("推摇杆产生轴值（上/右）", peak_x > 100 and low_z < -100,
          "peak_x=%d low_z=%d" % (peak_x, low_z))
    st = A.wait(lambda s: (s.get("robot", {}).get("x") == 0
                           and s.get("robot", {}).get("z") == 0),
                timeout=5, label="release zero")
    check("松手轴值归零",
          bool(st and st["robot"]["x"] == 0 and st["robot"]["z"] == 0),
          str((st or {}).get("robot")))

    # 关闭开关后视频页不再显示摇杆（状态 rect 归零）
    open_robot_tab(A)
    A.tap_text(CHECKBOX, contains=False)
    st = A.wait(lambda s: s.get("ui", {}).get("videoJoystick") is False,
                timeout=6, label="show off")
    A.cmd(cmd="screen", value="video")
    time.sleep(1.2)
    st = A.state() or {}
    check("取消勾选后摇杆隐藏",
          st.get("ui", {}).get("videoStickVisible") is False
          and rect_of(st) == [0, 0, 0, 0],
          "visible=%s rect=%s" % (st.get("ui", {}).get("videoStickVisible"),
                                  rect_of(st)))

    # 持久化：重启后仍保持隐藏（默认值是显示，所以能区分）
    A.reset()
    time.sleep(2.5)
    st = A.state() or {}
    check("开关重启后保持", st.get("ui", {}).get("videoJoystick") is False,
          str(st.get("ui", {}).get("videoJoystick")))

    # 恢复默认显示，避免影响后续用例
    A.cmd(cmd="video_stick", on=True)
    st = A.wait(lambda s: s.get("ui", {}).get("videoJoystick") is True,
                timeout=6, label="restore")
    check("恢复显示开关", bool(st and st["ui"].get("videoJoystick") is True))
    A.cmd(cmd="logout")
    finish()


if __name__ == "__main__":
    main()
