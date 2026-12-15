#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""语音对话长稳 + /proc 性能采样（虚拟声卡，本地/云端后端均可）。

用法：
  python3 tests/test_voice_chat_soak.py --minutes 1     # 冒烟
  python3 tests/test_voice_chat_soak.py --minutes 30    # 长稳
结果写 --result-json；采样 CSV 写 --csv；每个 5s 一行。
"""

import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import threading
import time

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
sys.path.insert(0, ROOT)

SINK = "soak_null"
SOURCE = "soak_mic"
CLK_TCK = os.sysconf("SC_CLK_TCK")

QUESTIONS = [
    "今天天气怎么样？",
    "你好，请简单介绍一下你自己。",
    "给我讲一个好听的小故事吧。",
    "现在几点了？",
    "你喜欢的颜色是什么？",
]


def sh(cmd, **kw):
    return subprocess.run(cmd, check=False, capture_output=True, text=True,
                          **kw)


def pulse_setup(env):
    sh(["pactl", "load-module", "module-null-sink", "sink_name=" + SINK],
       env=env)
    sh(["pactl", "load-module", "module-remap-source",
        "master=%s.monitor" % SINK, "source_name=" + SOURCE], env=env)
    sh(["pactl", "set-sink-volume", SINK, "150%"], env=env)


def pulse_cleanup(env):
    out = sh(["pactl", "list", "short", "modules"], env=env).stdout
    lines = out.splitlines()
    for line in lines:
        if "remap-source" in line:
            sh(["pactl", "unload-module", line.split()[0]], env=env)
    for line in lines:
        if "null-sink" in line:
            sh(["pactl", "unload-module", line.split()[0]], env=env)


def make_wavs():
    import json as _json
    from tts.tts_engine import create_tts
    from tts.tts_play import save_wav
    cfg = _json.load(open(os.path.join(ROOT, "config.json")))
    tts = create_tts(cfg)
    paths = []
    for i, q in enumerate(QUESTIONS):
        samples, sr = tts.synthesize(q, voice=0, speed=1.0)
        p = "/tmp/soak_q%d.wav" % i
        save_wav(p, samples, sr)
        paths.append(p)
    samples, sr = tts.synthesize("你好小伴", voice=0, speed=1.0)
    wake = "/tmp/soak_wake.wav"
    save_wav(wake, samples, sr)
    tts.close()
    return wake, paths


def read_state(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except Exception:  # noqa: BLE001
        return None


def wait_state(path, pred, timeout):
    end = time.time() + timeout
    last = None
    while time.time() < end:
        last = read_state(path)
        if last and pred(last):
            return last
        time.sleep(0.2)
    return last


def inject(env, sink, wav):
    sh(["paplay", "--device=" + sink, wav], env=env)


def proc_stats(pid):
    """返回 (rss_kb, cpu_ticks)。"""
    try:
        with open("/proc/%d/status" % pid) as f:
            rss = 0
            for line in f:
                if line.startswith("VmRSS:"):
                    rss = int(line.split()[1])
                    break
        with open("/proc/%d/stat" % pid) as f:
            fields = f.read().split()
        ticks = int(fields[13]) + int(fields[14])
        return rss, ticks
    except Exception:  # noqa: BLE001
        return 0, 0


def helper_pids(parent):
    """按 cmdline + PPid 找 rkllm_stream 子进程（children 文件在某些内核为空）。"""
    out = []
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        pid = int(name)
        try:
            with open("/proc/%d/cmdline" % pid, "rb") as f:
                cmd = f.read().replace(b"\0", b" ").decode("utf-8", "replace")
            if "rkllm_stream" not in cmd:
                continue
            ppid = -1
            with open("/proc/%d/status" % pid) as f:
                for line in f:
                    if line.startswith("PPid:"):
                        ppid = int(line.split()[1])
                        break
            if ppid == parent:
                out.append(pid)
        except Exception:  # noqa: BLE001
            pass
    return out


def mem_available_kb():
    with open("/proc/meminfo") as f:
        for line in f:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1])
    return 0


def load1():
    with open("/proc/loadavg") as f:
        return float(f.read().split()[0])


def sampler(stop, state_path, pid, csv_path, interval, samples):
    hdr = ("ts,state,turn_count,wake_count,ttft_s,tok_s,tts_first_s,"
           "vc_rss_kb,helper_rss_kb,total_rss_kb,vc_cpu_pct,helper_cpu_pct,"
           "mem_avail_kb,load1,compacted_at,last_error")
    with open(csv_path, "w") as f:
        f.write(hdr + "\n")
        f.flush()
        prev = {}
        while not stop.is_set():
            t = time.time()
            st = read_state(state_path) or {}
            vc_rss, vc_ticks = proc_stats(pid)
            helper_rss = helper_ticks = 0
            for ch in helper_pids(pid):
                r, tk = proc_stats(ch)
                helper_rss += r
                helper_ticks += tk
            prev_vc = prev.get("vc", vc_ticks)
            prev_h = prev.get("h", helper_ticks)
            prev_t = prev.get("t", t)
            dt = max(0.5, t - prev_t)
            vc_cpu = (vc_ticks - prev_vc) / CLK_TCK / dt * 100.0
            h_cpu = (helper_ticks - prev_h) / CLK_TCK / dt * 100.0
            prev = {"vc": vc_ticks, "h": helper_ticks, "t": t}
            row = {
                "vc_rss_kb": vc_rss,
                "helper_rss_kb": helper_rss,
                "total_rss_kb": vc_rss + helper_rss,
                "vc_cpu_pct": round(vc_cpu, 1),
                "helper_cpu_pct": round(h_cpu, 1),
                "mem_avail_kb": mem_available_kb(),
                "load1": load1(),
            }
            samples.append({
                "t": t,
                "state": st.get("state"),
                "turn": st.get("turn_count", 0),
                **row,
                "ttft_s": st.get("ttft_s", -1),
                "tok_s": st.get("tok_s", -1),
                "tts_first_s": st.get("tts_first_s", -1),
                "compacted_at": st.get("compacted_at", 0),
                "error": st.get("last_error", ""),
            })
            f.write("%.3f,%s,%d,%d,%s,%s,%s,%d,%d,%d,%s,%s,%d,%.2f,%s,%s\n" % (
                t, st.get("state"), st.get("turn_count", 0),
                st.get("wake_count", 0), st.get("ttft_s", -1),
                st.get("tok_s", -1), st.get("tts_first_s", -1),
                vc_rss, helper_rss, vc_rss + helper_rss,
                row["vc_cpu_pct"], row["helper_cpu_pct"],
                row["mem_avail_kb"], row["load1"],
                st.get("compacted_at", 0),
                (st.get("last_error") or "").replace(",", ";")))
            f.flush()
            stop.wait(interval)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=30)
    ap.add_argument("--backend", default="local",
                    choices=["local", "cloud", "auto"])
    ap.add_argument("--state-file", default="/tmp/vc_soak_state.json")
    ap.add_argument("--session-dir", default="/tmp/vc_soak_sessions")
    ap.add_argument("--csv", default="/tmp/vc_soak.csv")
    ap.add_argument("--log", default="/tmp/vc_soak_chat.log")
    ap.add_argument("--result-json", default="/tmp/vc_soak_result.json")
    ap.add_argument("--interval", type=float, default=5.0)
    ap.add_argument("--turn-gap", type=float, default=2.0)
    ap.add_argument("--idle-seconds", type=float, default=60.0)
    args = ap.parse_args()

    env = os.environ.copy()
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")
    pulse_setup(env)
    wake_wav, questions = make_wavs()
    shutil.rmtree(args.session_dir, ignore_errors=True)
    for p in (args.state_file, args.csv):
        try:
            os.unlink(p)
        except OSError:
            pass

    chat_args = [sys.executable, os.path.join(ROOT, "voice_chat.py"),
                 "--backend", args.backend,
                 "--idle-seconds", str(args.idle_seconds),
                 "--state-file", args.state_file,
                 "--session-dir", args.session_dir,
                 "--source", SOURCE]
    log = open(args.log, "w")
    proc = subprocess.Popen(chat_args, stdout=log, stderr=subprocess.STDOUT,
                            text=True, env=env)
    samples = []
    stop = threading.Event()
    th = threading.Thread(target=sampler,
                          args=(stop, args.state_file, proc.pid, args.csv,
                                args.interval, samples), daemon=True)
    result = {"ok": False, "turns": 0, "errors": 0, "duration_s": 0,
              "reason": ""}
    try:
        st = wait_state(args.state_file,
                        lambda s: s.get("state") == "STANDBY", 90)
        if not st:
            result["reason"] = "startup timeout"
            return finish(proc, stop, th, samples, args, result, env, log)
        th.start()
        t_start = time.time()
        deadline = t_start + args.minutes * 60
        q_idx = 0
        errors = 0
        while time.time() < deadline:
            st = read_state(args.state_file) or {}
            if st.get("state") != "ACTIVE":
                for _ in range(3):
                    inject(env, SINK, wake_wav)
                    st = wait_state(args.state_file,
                                    lambda s: s.get("state") == "ACTIVE", 10)
                    if st and st.get("state") == "ACTIVE":
                        break
                if not st or st.get("state") != "ACTIVE":
                    continue
            before = st.get("turn_count", 0)
            q = questions[q_idx % len(questions)]
            q_idx += 1
            inject(env, SINK, q)
            st2 = wait_state(
                args.state_file,
                lambda s: s.get("turn_count", 0) > before or
                bool(s.get("last_error")), 90)
            if not st2:
                errors += 1
                result["reason"] = "turn timeout"
                continue
            if bool(st2.get("last_error")) and \
                    st2.get("turn_count", 0) <= before:
                errors += 1
            time.sleep(args.turn_gap)
            if proc.poll() is not None:
                result["reason"] = "voice_chat exited"
                break
        result["ok"] = True
    except Exception as e:  # noqa: BLE001
        result["reason"] = "exception: %s" % e
    return finish(proc, stop, th, samples, args, result, env, log)


def finish(proc, stop, th, samples, args, result, env, log):
    stop.set()
    try:
        th.join(timeout=3)
    except Exception:  # noqa: BLE001
        pass
    proc.terminate()
    try:
        proc.wait(timeout=8)
    except Exception:  # noqa: BLE001
        proc.kill()
    log.close()
    pulse_cleanup(env)

    st = read_state(args.state_file) or {}
    rss = [s["total_rss_kb"] for s in samples] or [0]
    vc_cpu = [s["vc_cpu_pct"] for s in samples] or [0]
    h_cpu = [s["helper_cpu_pct"] for s in samples] or [0]
    mem = [s["mem_avail_kb"] for s in samples] or [0]
    ttfts = [s["ttft_s"] for s in samples if (s.get("ttft_s") or -1) >= 0]
    toks = [s["tok_s"] for s in samples if (s.get("tok_s") or -1) >= 0]
    errs = [s for s in samples if s.get("error")]
    result.update({
        "turns": st.get("turn_count", 0),
        "wake_count": st.get("wake_count", 0),
        "errors": len(errs),
        "last_error": st.get("last_error", ""),
        "compacted_at": st.get("compacted_at", 0),
        "llm_backend": st.get("llm_backend"),
        "backend_used": st.get("backend_used"),
        "duration_s": round(samples[-1]["t"] - samples[0]["t"], 1)
        if samples else 0,
        "samples": len(samples),
        "peak_total_rss_kb": max(rss),
        "min_mem_avail_kb": min(mem),
        "vc_cpu_avg": round(sum(vc_cpu) / len(vc_cpu), 1),
        "vc_cpu_max": max(vc_cpu),
        "helper_cpu_avg": round(sum(h_cpu) / len(h_cpu), 1),
        "helper_cpu_max": max(h_cpu),
        "ttft_avg": round(sum(ttfts) / len(ttfts), 3) if ttfts else -1,
        "ttft_max": max(ttfts) if ttfts else -1,
        "tok_s_avg": round(sum(toks) / len(toks), 1) if toks else -1,
        "tok_s_min": min(toks) if toks else -1,
    })
    with open(args.result_json, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=1)
    print(json.dumps(result, ensure_ascii=False, indent=1), flush=True)
    return 0 if result.get("ok") and result.get("turns", 0) > 0 else 1


if __name__ == "__main__":
    sys.exit(main())
