#!/usr/bin/env python3
"""按进程名采样 CPU 核数 / PSS / SHM 占用（板卡或 PC 本地运行）。

用法：
  python3 perf_pipeline_cpu.py --seconds 5 \
      --procs webrtc_engine_main,mjpeg_gst_helper,qt_console

输出每进程核数（utime+stime 增量 / HZ / 采样秒数）。--pss 额外输出 PSS，
--shm 额外输出 /dev/shm 下各段大小。
"""

import argparse
import os
import time

HZ = os.sysconf("SC_CLK_TCK")


def find_pids(name):
    pids = []
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            comm = open(f"/proc/{entry}/comm").read().strip()
        except OSError:
            continue
        # 板卡上 comm 会被截断到 15 字符，用前缀/包含匹配。
        if comm.startswith(name[:15]) or name in comm:
            pids.append(int(entry))
    return pids


def cpu_ticks(pid):
    try:
        fields = open(f"/proc/{pid}/stat").read().split()
    except OSError:
        return None
    return int(fields[13]) + int(fields[14])


def read_pss_kb(pid):
    try:
        total = 0
        with open(f"/proc/{pid}/smaps_rollup") as f:
            for line in f:
                if line.startswith("Pss:"):
                    total = int(line.split()[1])
                    break
        return total
    except OSError:
        return -1


def shm_usage():
    out = []
    try:
        for name in os.listdir("/dev/shm"):
            path = os.path.join("/dev/shm", name)
            try:
                out.append((name, os.path.getsize(path)))
            except OSError:
                pass
    except OSError:
        pass
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--procs", default="webrtc_engine_main,mjpeg_gst_helper,qt_console")
    ap.add_argument("--seconds", type=float, default=5.0)
    ap.add_argument("--pss", action="store_true")
    ap.add_argument("--shm", action="store_true")
    args = ap.parse_args()

    names = [n.strip() for n in args.procs.split(",") if n.strip()]
    pids = {n: find_pids(n) for n in names}
    for n, ps in pids.items():
        if not ps:
            print(f"{n}: (not running)")

    start = {n: {p: cpu_ticks(p) for p in ps} for n, ps in pids.items()}
    t0 = time.time()
    time.sleep(args.seconds)
    dt = time.time() - t0

    for n, ps in pids.items():
        if not ps:
            continue
        cores = []
        for p in ps:
            now = cpu_ticks(p)
            if now is None or start[n].get(p) is None:
                continue
            cores.append((now - start[n][p]) / HZ / dt)
        line = f"{n}: " + ", ".join(f"{c:.2f}" for c in cores) + " core"
        if args.pss:
            line += " | pss " + ", ".join(
                f"{read_pss_kb(p)}KB" for p in ps if os.path.exists(f"/proc/{p}"))
        print(line)

    if args.shm:
        total = 0
        for name, size in sorted(shm_usage(), key=lambda x: -x[1]):
            if size <= 0:
                continue
            total += size
            print(f"shm {name}: {size / 1024 / 1024:.1f} MB")
        print(f"shm total: {total / 1024 / 1024:.1f} MB")


if __name__ == "__main__":
    main()
