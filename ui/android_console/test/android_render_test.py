#!/usr/bin/env python3
"""稳态渲染测试：双向视频保持 25 秒 + 中途切档位，采样手机亮度。

断言不出现 >1.6 秒的连续黑屏窗口（偶尔单帧黑允许）。
"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
PHONE = os.environ.get("PHONE_SERIAL", "DNSYD23510501081")
SECONDS = int(os.environ.get("RENDER_SECONDS", "25"))
LOW = 16.0
MAX_LOW_RUN = 2   # 连续低亮度采样数（约 1.6 秒）


def frames(st, key, field):
    return (st or {}).get(key, {}).get(field, 0) or 0


def peer_id(state, name):
    return next((p["id"] for p in (state or {}).get("roster", [])
                 if p["name"] == name), -1)


def main():
    A = Device(TABLET, "tablet")
    B = Device(PHONE, "phone")
    A.connect("pad_render")
    B.connect("phone_render")
    B.cmd(cmd="refresh")
    time.sleep(1)
    pid = peer_id(B.state() or {}, "pad_render")
    assert pid > 0, "roster 里没有 pad_render"
    B.cmd(cmd="call", peer=pid)
    A.wait(lambda s: s.get("call", {}).get("state") == "incoming", timeout=12)
    A.cmd(cmd="answer")
    A.wait(lambda s: s.get("call", {}).get("state") == "connected", timeout=12)
    B.wait(lambda s: s.get("call", {}).get("state") == "connected", timeout=12)
    A.cmd(cmd="video_profile", width=1280, height=720, fps=30)
    A.cmd(cmd="video_on")
    B.cmd(cmd="video_profile", width=640, height=480, fps=30)
    B.cmd(cmd="video_on")
    B.wait(lambda s: frames(s, "inbound", "framesDecoded") > 10
           and frames(s, "outbound", "framesEncoded") > 10,
           timeout=20, label="B both")
    print("双向视频已建立，开始采样", flush=True)

    samples = []
    start = time.time()
    switched = False
    while time.time() - start < SECONDS:
        luma = B.luma()
        samples.append(luma if luma is not None else -1)
        elapsed = int(time.time() - start)
        print("%2ds luma=%s" % (elapsed, samples[-1]), flush=True)
        if not switched and elapsed >= SECONDS // 2:
            # 中途切档位，验证重协商不产生持续黑屏
            B.cmd(cmd="video_profile", width=1280, height=720, fps=30)
            switched = True
        time.sleep(0.2)

    run = 0
    max_run = 0
    for s in samples:
        if s is not None and s < LOW:
            run += 1
            max_run = max(max_run, run)
        else:
            run = 0
    blacks = sum(1 for s in samples if s is not None and s < LOW)
    print("\n采样 %d 次，黑帧 %d 次，最长连续黑帧 %d" %
          (len(samples), blacks, max_run))
    A.cmd(cmd="hangup")
    B.cmd(cmd="hangup")
    A.cmd(cmd="logout")
    B.cmd(cmd="logout")
    ok = max_run <= MAX_LOW_RUN
    print("RENDER", "PASS" if ok else "FAIL",
          "max_run=%d (allowed <=%d)" % (max_run, MAX_LOW_RUN))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
