"""进程/系统性能采样器（/proc 读取，无第三方依赖）。

指标：
- CPU：/proc/<pid>/stat 的 utime+stime，按线程（task/*/stat）汇总 comm；
- 内存：RSS（status）、PSS / USS（smaps_rollup）；
- 线程数、上下文切换、进程 IO；
- 系统 CPU（/proc/stat）与 /dev/shm 占用。
"""
import glob
import os
import threading
import time

CLK_TCK = os.sysconf("SC_CLK_TCK")


def _stat_ticks_and_comm(path):
    with open(path) as f:
        line = f.readline()
    close = line.rfind(")")
    if close < 0:
        return None, 0
    comm = line[line.find("(") + 1:close]
    rest = line[close + 2:].split()
    if len(rest) < 13:
        return comm, 0
    return comm, int(rest[11]) + int(rest[12])


def _read_status(pid):
    values = {}
    try:
        with open("/proc/%d/status" % pid) as f:
            for line in f:
                if ":" not in line:
                    continue
                key, value = line.split(":", 1)
                values[key.strip()] = value.strip()
    except OSError:
        return {}
    result = {}
    rss = values.get("VmRSS", "").split()
    if rss and rss[0].isdigit():
        result["rss_kb"] = int(rss[0])
    threads = values.get("Threads", "").strip()
    if threads.isdigit():
        result["thread_count"] = int(threads)
    for key in ("voluntary_ctxt_switches", "nonvoluntary_ctxt_switches"):
        value = values.get(key, "").strip()
        if value.isdigit():
            result[key] = int(value)
    return result


def _read_smaps(pid):
    pss = uss = 0
    try:
        with open("/proc/%d/smaps_rollup" % pid) as f:
            for line in f:
                if line.startswith("Pss:"):
                    pss = int(line.split()[1])
                elif line.startswith("Private_Clean:"):
                    uss += int(line.split()[1])
                elif line.startswith("Private_Dirty:"):
                    uss += int(line.split()[1])
    except OSError:
        return {}
    return {"pss_kb": pss, "uss_kb": uss}


def _read_io(pid):
    values = {}
    try:
        with open("/proc/%d/io" % pid) as f:
            for line in f:
                key, value = line.split(":", 1)
                if key in ("read_bytes", "write_bytes"):
                    values[key] = int(value.strip())
    except OSError:
        return {}
    return values


def sample_process(pid):
    """一次采样；进程退出返回 None。"""
    try:
        _, ticks = _stat_ticks_and_comm("/proc/%d/stat" % pid)
    except OSError:
        return None
    threads = {}
    thread_count = 0
    try:
        for task in os.listdir("/proc/%d/task" % pid):
            path = "/proc/%d/task/%s/stat" % (pid, task)
            try:
                comm, tticks = _stat_ticks_and_comm(path)
            except OSError:
                continue
            if comm is None:
                continue
            threads[comm] = threads.get(comm, 0) + tticks
            thread_count += 1
    except OSError:
        pass
    sample = {"ticks": ticks, "threads": threads,
              "thread_count": thread_count}
    sample.update(_read_status(pid))
    sample.update(_read_smaps(pid))
    sample.update(_read_io(pid))
    return sample


def _read_cpu_line(fields):
    values = [int(x) for x in fields]
    total = sum(values)
    idle = values[3] + (values[4] if len(values) > 4 else 0)
    return {"total": total, "idle": idle}


def sample_system():
    """一次系统 CPU 采样：总 CPU + 每核。"""
    result = {"total": 0, "idle": 0, "cores": []}
    try:
        with open("/proc/stat") as f:
            for line in f:
                if not line.startswith("cpu"):
                    continue
                parts = line.split()
                if parts[0] == "cpu":
                    result.update(_read_cpu_line(parts[1:]))
                else:
                    result["cores"].append(_read_cpu_line(parts[1:]))
    except OSError:
        pass
    return result


def shm_usage(prefix=None):
    """列出 /dev/shm 下的 SHM 文件与大小（默认只统计视频段）。"""
    entries = {}
    for path in glob.glob("/dev/shm/*"):
        name = os.path.basename(path)
        if prefix is not None and not name.startswith(prefix):
            continue
        try:
            entries[name] = os.path.getsize(path)
        except OSError:
            continue
    return entries


class PerfSampler:
    """后台线程定时采样多个进程与系统。"""

    def __init__(self, processes, interval=0.5):
        self.processes = dict(processes)  # name -> pid
        self.interval = interval
        self.samples = []
        self._stop = threading.Event()
        self._thread = None

    def start(self):
        self.samples = []
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=5)
            self._thread = None

    def _run(self):
        while not self._stop.is_set():
            sample = {"t": time.monotonic(), "procs": {},
                      "system": sample_system()}
            for name, pid in self.processes.items():
                proc = sample_process(pid)
                if proc is not None:
                    sample["procs"][name] = proc
            self.samples.append(sample)
            self._stop.wait(self.interval)


def summarize(samples, start, end):
    """统计窗口 [start, end] 内每进程/系统的指标。"""
    window = [s for s in samples if start <= s["t"] <= end]
    if len(window) < 2:
        return {}
    first, last = window[0], window[-1]
    duration = last["t"] - first["t"]
    if duration <= 0:
        return {}

    result = {"duration_s": duration, "procs": {}, "system": {}}
    for name in sorted(set(first["procs"]) & set(last["procs"])):
        p0, p1 = first["procs"][name], last["procs"][name]
        cpu = (p1["ticks"] - p0["ticks"]) / CLK_TCK / duration * 100.0
        thread_cpu = {}
        for comm in set(p0.get("threads", {})) | set(p1.get("threads", {})):
            delta = (p1.get("threads", {}).get(comm, 0) -
                     p0.get("threads", {}).get(comm, 0))
            thread_cpu[comm] = max(0.0, delta) / CLK_TCK / duration * 100.0
        pss = [s["procs"][name].get("pss_kb", 0) for s in window]
        uss = [s["procs"][name].get("uss_kb", 0) for s in window]
        rss = [s["procs"][name].get("rss_kb", 0) for s in window]
        threads = [s["procs"][name].get("thread_count", 0) for s in window]
        pss.sort()
        uss.sort()
        rss.sort()
        threads.sort()
        median = lambda values: values[len(values) // 2] if values else 0
        result["procs"][name] = {
            "cpu_percent": cpu,
            "threads": {k: v for k, v in sorted(
                thread_cpu.items(), key=lambda kv: -kv[1]) if v > 0.05},
            "pss_kb_median": median(pss),
            "pss_kb_max": max(pss) if pss else 0,
            "uss_kb_median": median(uss),
            "rss_kb_median": median(rss),
            "threads_median": median(threads),
            "threads_max": max(threads) if threads else 0,
            "voluntary_ctxt": p1.get("voluntary_ctxt_switches", 0) -
                              p0.get("voluntary_ctxt_switches", 0),
            "nonvoluntary_ctxt": p1.get("nonvoluntary_ctxt_switches", 0) -
                                 p0.get("nonvoluntary_ctxt_switches", 0),
            "read_bytes": p1.get("read_bytes", 0) - p0.get("read_bytes", 0),
            "write_bytes": p1.get("write_bytes", 0) - p0.get("write_bytes", 0),
        }

    sys0, sys1 = first["system"], last["system"]
    total = sys1.get("total", 0) - sys0.get("total", 0)
    idle = sys1.get("idle", 0) - sys0.get("idle", 0)
    if total > 0:
        result["system"]["busy_percent"] = (total - idle) / total * 100.0
    cores = []
    for core0, core1 in zip(sys0.get("cores", []), sys1.get("cores", [])):
        core_total = core1["total"] - core0["total"]
        core_idle = core1["idle"] - core0["idle"]
        if core_total > 0:
            cores.append((core_total - core_idle) / core_total * 100.0)
    result["system"]["core_busy_percent"] = cores
    return result
