#!/usr/bin/env python3
"""把 perf_cross_params.py 的 JSON 转成 Markdown 报告。"""

import argparse
import json
import os
import sys


def proc(sample, side, name):
    return (sample.get(side, {}).get("procs", {}).get(name, {}) or {})


def fmt_cpu(d):
    return "%.1f%%" % d.get("cpu_percent", 0.0)


def fmt_mb(d):
    return "%.1f" % (d.get("pss_kb_median", 0) / 1024.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    with open(args.input) as f:
        data = json.load(f)
    out = args.out or os.path.splitext(args.input)[0] + "_report.md"
    lines = ["# PC ↔ RK3588 跨机参数/性能报告", ""]
    cfg = data.get("config", {})
    lines += [
        "- transport: `%s`" % cfg.get("transport"),
        "- direction: `%s`" % cfg.get("direction"),
        "- profiles: `%s`" % cfg.get("profiles"),
        "- bitrates: `%s` kbps" % cfg.get("bitrates"),
        "",
        "| profile | bitrate | PC CPU | board CPU | PC PSS | board PSS | "
        "PC thr | board thr | PC render | board render |",
        "|---|---:|---:|---:|---:|---:|---:|---:|---|---|",
    ]
    for r in data.get("results", []):
        if r.get("audio"):
            continue
        pc = proc(r.get("sample", {}), "pc", "pc-daemon")
        bd = proc(r.get("sample", {}), "board", "board-daemon")
        pr = r.get("pc_render", {})
        br = r.get("board_render", {})
        lines.append(
            "| %s | %s | %s | %s | %s MB | %s MB | %s | %s | %sx%s | %sx%s |" % (
                r.get("profile"), r.get("bitrate_kbps"),
                fmt_cpu(pc), fmt_cpu(bd), fmt_mb(pc), fmt_mb(bd),
                pc.get("threads_median", 0), bd.get("threads_median", 0),
                pr.get("width"), pr.get("height"),
                br.get("width"), br.get("height")))

    audio = [r for r in data.get("results", []) if r.get("audio")]
    if audio:
        lines += ["", "## 纯音频", "",
                  "| side | CPU | PSS | recv pkts | send pkts | playout |",
                  "|---|---:|---:|---:|---:|---|"]
        for r in audio:
            pc = proc(r.get("sample", {}), "pc", "pc-daemon")
            bd = proc(r.get("sample", {}), "board", "board-daemon")
            pa = r.get("pc_audio", {})
            ba = r.get("board_audio", {})
            for name, cpu, stats in (("PC", pc, pa), ("board", bd, ba)):
                recv = stats.get("recv", {})
                send = stats.get("send", {})
                pl = stats.get("playout", {})
                lines.append(
                    "| %s | %s | %.1f MB | %s | %s | playing=%s delay=%sms |" % (
                        name, fmt_cpu(cpu),
                        cpu.get("pss_kb_median", 0) / 1024.0,
                        recv.get("packets_received"),
                        send.get("packets_sent"),
                        pl.get("playing"), pl.get("delay_ms")))

    lines += ["", "## 说明", "",
              "- 两端均为当前软件 VP8 编解码；板卡为 release 构建，PC 端为 debug 构建。",
              "- host 模式：同 LAN 直连；RTT 只作为参考。",
              "- 参数生效通过 `capture_*` 回显 + 对端 SHM `video_render` 实际分辨率校验。"]
    with open(out, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(out)


if __name__ == "__main__":
    main()
