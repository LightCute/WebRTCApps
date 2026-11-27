#!/usr/bin/env python3
"""平板↔手机 720p + 音频 2 分钟稳定性：帧数持续增长、PSS 记录。"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
PHONE = os.environ.get("PHONE_SERIAL", "DNSYD23510501081")
DURATION = int(os.environ.get("SOAK_SECONDS", "120"))


def frames(st, kind, field):
    return (st or {}).get(kind, {}).get(field, 0) or 0


def main():
    a = Device(TABLET, "tablet")
    b = Device(PHONE, "phone")
    sa = a.connect("pad_soak")
    sb = b.connect("phone_soak")
    if not sa or not sb:
        print("FAIL 注册")
        return 1
    b.cmd(cmd="refresh")
    time.sleep(1)
    sb = b.state() or {}
    name_a = next((p["name"] for p in sb.get("roster", [])
                   if p["name"].startswith("pad_soak")), None)
    pid_a = next((p["id"] for p in sb.get("roster", [])
                  if p["name"] == name_a), -1)
    if pid_a <= 0:
        print("FAIL 名单：%s" % sb.get("roster"))
        return 1
    b.cmd(cmd="call", peer=pid_a)
    a.wait(lambda s: s.get("call", {}).get("state") == "incoming",
           timeout=20, label="incoming")
    a.cmd(cmd="answer")
    a.wait(lambda s: s.get("call", {}).get("state") == "connected", timeout=20)
    b.wait(lambda s: s.get("call", {}).get("state") == "connected", timeout=20)
    a.cmd(cmd="video_profile", width=1280, height=720, fps=30)
    a.cmd(cmd="video_on")
    b.cmd(cmd="video_profile", width=640, height=480, fps=30)
    b.cmd(cmd="video_on")
    a.cmd(cmd="audio_on")
    b.cmd(cmd="audio_on")

    ok = True
    prev = {"a_in": 0, "a_out": 0, "b_in": 0, "b_out": 0}
    pss = []
    start = time.time()
    while time.time() - start < DURATION:
        time.sleep(15)
        sa = a.state() or {}
        sb = b.state() or {}
        cur = {
            "a_in": frames(sa, "inbound", "framesDecoded"),
            "a_out": frames(sa, "outbound", "framesEncoded"),
            "b_in": frames(sb, "inbound", "framesDecoded"),
            "b_out": frames(sb, "outbound", "framesEncoded"),
        }
        pa, pb = a.pss_kb(), b.pss_kb()
        pss.append((pa, pb))
        print("%3ds a_in=%d a_out=%d b_in=%d b_out=%d pss=%d/%d" % (
            int(time.time() - start), cur["a_in"], cur["a_out"],
            cur["b_in"], cur["b_out"], pa, pb), flush=True)
        for k in cur:
            if cur[k] <= prev[k]:
                ok = False
                print("FAIL 帧数未增长:", k, prev[k], "->", cur[k])
        prev = cur
    a.cmd(cmd="hangup")
    b.cmd(cmd="hangup")
    print("\nSOAK", "PASS" if ok else "FAIL", prev,
          "pss_kb first=%s last=%s" % (pss[0] if pss else None,
                                       pss[-1] if pss else None))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
