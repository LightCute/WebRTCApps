#!/usr/bin/env python3
"""RK3588 板内 H.265 编解码验证（两个 board daemon，MPP H265）。

PC 目前没有 H.265 解码器，先用同板两个 daemon：
  A 用 USB 摄像头，B 用 synthetic；两端 WEBRTC_PREFER_CODEC=h265。
验证 SDP/统计 codec=H265、双向帧、实际分辨率，并采 5s CPU。
"""

import argparse
import json
import os
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from perf.common.remote import RemoteDaemon, RemoteProbe, Ssh  # noqa: E402

SERVER = "120.79.210.6"
PORT = 8888


def env_text():
    return (
        "WEBRTC_SERVER=%s\nWEBRTC_SERVER_PORT=%d\n"
        "WEBRTC_STUN=stun:stun.l.google.com:19302\n"
        "ICE_TRANSPORTS=host\n" % (SERVER, PORT))


def wait(client, event, pred=None, timeout=20):
    return client.wait(event, pred, timeout)


def devices(client):
    client.drain()
    client.send("get_video_devices")
    ev = wait(client, "video_devices", timeout=10)
    return (ev or {}).get("devices", [])


def stats(client):
    client.drain()
    client.send("get_stats")
    return wait(client, "stats", timeout=10) or {}


def codecs(st):
    out = []
    for key in ("inbound_rtp", "outbound_rtp"):
        for s in st.get(key, []):
            if s.get("kind") == "video":
                out.append((s.get("codec") or "").lower())
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--profile", default="640x480@30")
    args = ap.parse_args()
    wh, pfps = args.profile.split("@")
    pw, ph = [int(x) for x in wh.split("x")]
    pfps = int(pfps)
    ssh = Ssh()
    env_path = "/tmp/wc_h265_board.env"
    with open(env_path, "w") as f:
        f.write(env_text())
    ssh.put(env_path, env_path)
    ssh.check("chmod 644 %s" % env_path)

    a = RemoteDaemon("h265a", "/tmp/wc_h265_a.sock", env_path,
                     log_dir="/tmp/wc_h265_a_logs", ssh=ssh,
                     extra_env={"WEBRTC_PREFER_CODEC": "h265"})
    b = RemoteDaemon("h265b", "/tmp/wc_h265_b.sock", env_path,
                     log_dir="/tmp/wc_h265_b_logs", ssh=ssh,
                     extra_env={"WEBRTC_PREFER_CODEC": "h265"})
    probe = RemoteProbe(ssh)
    result = {}
    try:
        a.start()
        b.start()
        a.send("register h265_a %s %d" % (SERVER, PORT))
        if wait(a, "signal_client.signed_in") is None:
            raise RuntimeError("A signed_in 失败")
        b.send("register h265_b %s %d" % (SERVER, PORT))
        ev = wait(b, "signal_client.signed_in")
        if ev is None:
            raise RuntimeError("B signed_in 失败")
        bid = ev.get("id", 0)
        aid = 0
        for _ in range(10):
            a.drain()
            a.send("get_roster")
            roster = wait(a, "signal_client.roster", timeout=5) or {}
            aid = next((p["id"] for p in roster.get("peers", [])
                        if p.get("name") == "h265_b"), 0)
            if aid:
                break
            time.sleep(0.5)
        if not aid:
            raise RuntimeError("roster 无 h265_b")

        devs_a = devices(a)
        devs_b = devices(b)
        if pw > 640:
            usb = next((d for d in devs_a
                        if d.get("id") == "synthetic_hd"), None)
            synth = next((d for d in devs_b
                          if d.get("id") == "synthetic_hd"), None)
        else:
            usb = next((d for d in devs_a if not d.get("synthetic")
                        and "USB" in (d.get("name") or "")), None)
            synth = next((d for d in devs_b if d.get("synthetic")), None)
        if not usb or not synth:
            raise RuntimeError("缺少设备: usb=%s synth=%s" % (usb, synth))
        a.send("set_video_device " + usb["id"])
        if wait(a, "video_device", lambda e: e.get("result") == "success",
                15) is None:
            raise RuntimeError("A set_video_device 失败")
        b.send("set_video_device " + synth["id"])
        if wait(b, "video_device", lambda e: e.get("result") == "success",
                15) is None:
            raise RuntimeError("B set_video_device 失败")
        for c in (a, b):
            c.send("set_video_profile %d %d %d" % (pw, ph, pfps))
            if wait(c, "video_profile",
                    lambda e: e.get("result") == "success", 20) is None:
                raise RuntimeError("%s set_video_profile 失败" % c.name)

        a.send("call %d" % aid)
        if wait(a, "peer_connection.state",
                lambda e: e.get("state") == "connected", 25) is None:
            raise RuntimeError("A 未 connected")
        if wait(b, "peer_connection.state",
                lambda e: e.get("state") == "connected", 25) is None:
            raise RuntimeError("B 未 connected")

        a.drain(); b.drain()
        a.send("video_on")
        if wait(b, "remote_video.started", timeout=25) is None:
            raise RuntimeError("B 未收到 A 视频")
        b.send("video_on")
        if wait(a, "remote_video.started", timeout=25) is None:
            raise RuntimeError("A 未收到 B 视频")
        time.sleep(2)

        sa = stats(a)
        sb = stats(b)
        ca = codecs(sa)
        cb = codecs(sb)
        if not any("h265" in c for c in ca) or not any("h265" in c for c in cb):
            raise RuntimeError("codec 不是 H265: A=%s B=%s" % (ca, cb))

        a.send("get_video_render remote")
        ra = wait(a, "video_render", timeout=10) or {}
        b.send("get_video_render remote")
        rb = wait(b, "video_render", timeout=10) or {}
        if (ra.get("width"), ra.get("height")) != (pw, ph):
            raise RuntimeError("A 远端分辨率错误: %s" % ra)
        if (rb.get("width"), rb.get("height")) != (pw, ph):
            raise RuntimeError("B 远端分辨率错误: %s" % rb)

        samples = probe.sample({"h265-a": a.pid, "h265-b": b.pid}, 5, 0.5)
        result = {"codec_a": ca, "codec_b": cb, "render_a": ra,
                  "render_b": rb, "samples": samples}
        print("H265 board-to-board ok: codecs=%s/%s render=%dx%d" % (ca, cb, pw, ph))
    finally:
        for d in (a, b):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        for d in (a, b):
            try:
                d.stop()
            except Exception:
                pass
    out = os.path.join(_TEST_ROOT, "perf", "results",
                       time.strftime("%Y-%m-%d"),
                       "h265_board_%s.json" % time.strftime("%H%M%S"))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w") as f:
        json.dump(result, f, indent=1)
    print("结果: " + out)


if __name__ == "__main__":
    main()
