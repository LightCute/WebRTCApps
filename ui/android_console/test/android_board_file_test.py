#!/usr/bin/env python3
"""Android 接收 board 本地视频：连接/呼叫/rc 视频/采样。"""
import argparse
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device, PKG  # noqa: E402


def write_debug(d, cfg):
    """写入 app files/debug.json；None 表示清除。需在 connect/reset 前调用。"""
    if cfg is None:
        d.shell("run-as", PKG, "rm", "-f", "files/debug.json")
        return
    local = "/tmp/android_debug_%s.json" % d.serial
    with open(local, "w") as f:
        json.dump(cfg, f)
    d.adb("push", local, "/data/local/tmp/wc_debug.json")
    d.shell("run-as", PKG, "mkdir", "-p", "files")
    r = d.shell("run-as", PKG, "cp", "/data/local/tmp/wc_debug.json",
                "files/debug.json")
    if r.returncode != 0:
        print("debug.json write failed:", r.stderr, flush=True)
    print("debug.json", cfg, flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--serial", default=os.environ.get("ADB_SERIAL",
                                                       "49FYD25218407327"))
    ap.add_argument("--name", default="android_rcv")
    ap.add_argument("--peer", default="elf")
    ap.add_argument("--ice", default="host")
    ap.add_argument("--seconds", type=int, default=60)
    ap.add_argument("--width", type=int, default=640)
    ap.add_argument("--height", type=int, default=480)
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--kbps", type=int, default=1500)
    ap.add_argument("--out", default="")
    ap.add_argument("--frame-trace", action="store_true",
                    help="逐帧 logcat WC_FRAME（含亮度指纹）")
    ap.add_argument("--trace-every", type=int, default=3)
    ap.add_argument("--decoder", default="auto",
                    choices=["auto", "sw", "hw"])
    ap.add_argument("--codec-pref", default="auto",
                    choices=["auto", "h264", "h265"])
    ap.add_argument("--no-luma", action="store_true")
    ap.add_argument("--sample-interval", type=float, default=1.0)
    ap.add_argument("--no-persist", action="store_true")
    ap.add_argument("--force-codec", default="",
                    help="强制 MediaCodec 名称，如 c2.android.hevc.decoder")
    args = ap.parse_args()

    d = Device(args.serial, "android")
    write_debug(d, {
        "frame_trace": args.frame_trace,
        "trace_every": args.trace_every,
        "decoder": args.decoder,
        "codec_pref": args.codec_pref,
        "persist_loop": not args.no_persist,
        "force_codec": args.force_codec,
    })
    st = d.connect(args.name)
    if not st or st.get("signaling") != "signed_in":
        print("FAIL connect", st)
        return 1
    d.cmd(cmd="ice", mode=args.ice)
    time.sleep(0.5)
    # 模式 A：Android 本地上行关闭
    d.cmd(cmd="video_off")
    d.cmd(cmd="audio_off")
    st = d.state() or {}
    peer = next((p["id"] for p in st.get("roster", [])
                 if p.get("name") == args.peer), -1)
    if peer < 0:
        print("FAIL no peer", args.peer, st.get("roster"))
        return 1
    d.cmd(cmd="call", peer=peer)
    if d.wait(lambda s: s.get("dc", {}).get("state") == "open",
              timeout=25, label="dc") is None:
        print("FAIL dc")
        return 1

    def rc(op, timeout=15, **kw):
        d.cmd(cmd="rc", op=op, **kw)
        return d.wait(lambda s: s.get("rc", {}).get("lastOp") == op
                      and s.get("rc", {}).get("done") is True,
                      timeout=timeout, label=op)

    rc("video.profile", width=args.width, height=args.height, fps=args.fps)
    rc("video.bitrate", kbps=args.kbps)
    rc("video.on")
    st = d.wait(lambda s: (s.get("inbound", {}).get("framesDecoded") or 0) > 5,
                timeout=30, label="frames")
    if not st or (st.get("inbound", {}).get("framesDecoded") or 0) <= 0:
        print("FAIL no frames", json.dumps(st, ensure_ascii=False)[:800])
        return 1
    print("video ready", json.dumps(st.get("inbound", {}), ensure_ascii=False),
          flush=True)

    samples = []
    start = time.time()
    last = None
    while time.time() - start < args.seconds:
        st = d.state() or {}
        inbound = st.get("inbound", {})
        rec = {
            "t": round(time.time() - start, 1),
            "frames": inbound.get("framesDecoded"),
            "width": inbound.get("width"),
            "height": inbound.get("height"),
            "codec": inbound.get("codec"),
            "fps": inbound.get("fps"),
            "luma": (None if args.no_luma else
                         (d.luma() if int(time.time() - start) % 5 == 0
                          else None)),
        }
        samples.append(rec)
        if rec["luma"] is not None:
            print(rec, flush=True)
        time.sleep(args.sample_interval)
    d.cmd(cmd="hangup")
    d.cmd(cmd="logout")
    if args.out:
        with open(args.out, "w") as f:
            json.dump({"args": vars(args), "samples": samples}, f,
                      ensure_ascii=False, indent=2)
    print("samples", len(samples), "last", samples[-1] if samples else None)
    return 0


if __name__ == "__main__":
    sys.exit(main())
