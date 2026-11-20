#!/usr/bin/env python3
"""把 perf_matrix.py 的 JSON 汇总成 Markdown 报告。"""
import argparse
import json
import statistics


def median(values):
    values = [v for v in values if v is not None]
    return statistics.median(values) if values else 0


def aggregate(stage):
    windows = [w for w in stage.get("windows", []) if w]
    if not windows:
        return None
    processes = {}
    names = set()
    for window in windows:
        names |= set(window.get("procs", {}))
    for name in sorted(names):
        entries = [w["procs"][name] for w in windows if name in w.get("procs", {})]
        if not entries:
            continue
        threads = {}
        for entry in entries:
            for comm, value in entry.get("threads", {}).items():
                threads.setdefault(comm, []).append(value)
        processes[name] = {
            "cpu": median([e["cpu_percent"] for e in entries]),
            "pss_mb": median([e["pss_kb_median"] / 1024.0 for e in entries]),
            "uss_mb": median([e["uss_kb_median"] / 1024.0 for e in entries]),
            "rss_mb": median([e["rss_kb_median"] / 1024.0 for e in entries]),
            "threads": median([e["threads_median"] for e in entries]),
            "thread_cpu": {k: median(v) for k, v in sorted(
                threads.items(), key=lambda kv: -median(kv[1]))[:5]},
        }
    system = median([w.get("system", {}).get("busy_percent", 0)
                     for w in windows])
    return {"processes": processes, "system_busy": system}


def render(report):
    lines = ["# WebRTC 性能基线", ""]
    env = report.get("env", {})
    config = report.get("config", {})
    lines.append("- CPU：%s（%s 核）" %
                 (env.get("cpu_model", "?"), env.get("cpu_count")))
    lines.append("- 内核：%s · 架构：%s" %
                 (env.get("kernel"), env.get("machine")))
    lines.append("- 采样：预热 %ss + %ss × %s 次，间隔 %ss" %
                 (config.get("warmup"), config.get("window"),
                  config.get("repeat"), config.get("interval")))
    lines.append("")
    lines.append("| 阶段 | 说明 | 进程 | CPU% | PSS MB | USS MB | RSS MB | 线程 |")
    lines.append("|---|---|---|---:|---:|---:|---:|---:|")
    for stage in report.get("stages", []):
        if "error" in stage:
            lines.append("| %s | %s | - | - | - | - | - | - |" %
                         (stage.get("key"), "ERROR: " + stage["error"]))
            continue
        agg = aggregate(stage)
        if agg is None:
            continue
        for name, proc in agg["processes"].items():
            lines.append(
                "| %s | %s | %s | %.1f | %.1f | %.1f | %.1f | %.0f |" % (
                    stage["key"], stage["desc"], name, proc["cpu"],
                    proc["pss_mb"], proc["uss_mb"], proc["rss_mb"],
                    proc["threads"]))
        lines.append("| %s | %s | **system** | %.1f | - | - | - | - |" % (
            stage["key"], stage["desc"], agg["system_busy"]))
    lines.append("")
    lines.append("## 按线程 CPU（每阶段前 5）")
    for stage in report.get("stages", []):
        if "error" in stage:
            continue
        agg = aggregate(stage)
        if agg is None:
            continue
        lines.append("")
        lines.append("### %s %s" % (stage["key"], stage["desc"]))
        for name, proc in agg["processes"].items():
            threads = ", ".join("%s %.1f%%" % (k, v)
                                for k, v in proc["thread_cpu"].items())
            if threads:
                lines.append("- %s: %s" % (name, threads))
        render_info = stage.get("ui_render", {})
        if render_info:
            lines.append("- render: remote %s fps / local %s fps / main %s" % (
                render_info.get("remoteFps"), render_info.get("localFps"),
                render_info.get("mainChannel")))
    lines.append("")
    shm = []
    for stage in report.get("stages", []):
        info = stage.get("shm") or {}
        segments = info.get("segments", {})
        if segments:
            shm.append("%s: %d 段 %.1f MB" %
                       (stage["key"], len(segments),
                        info.get("total_bytes", 0) / 1048576.0))
    if shm:
        lines.append("## /dev/shm")
        lines.append("")
        for line in shm:
            lines.append("- " + line)
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("json_path")
    parser.add_argument("--out", default="")
    args = parser.parse_args()
    with open(args.json_path) as f:
        report = json.load(f)
    text = render(report)
    print(text)
    if args.out:
        with open(args.out, "w") as f:
            f.write(text)
        print("报告已写入: " + args.out)


if __name__ == "__main__":
    main()
